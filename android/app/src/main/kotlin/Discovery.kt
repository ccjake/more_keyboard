package io.github.ccjake.morekeyboard

import android.content.Context
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.net.wifi.WifiManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import java.net.Inet4Address
import java.net.InetAddress
import java.util.ArrayDeque
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/** Finds devices in the local network with DNS-SD. */
class Discovery(context: Context, private val found: (FoundDevice) -> Unit) {
    private val app = context.applicationContext
    private val nsd = app.getSystemService(Context.NSD_SERVICE) as NsdManager
    private val main = Handler(Looper.getMainLooper())
    private val lock = Any()
    private val callLock = Any()

    private var active = false
    private var ownId = ""
    private var port = 0
    private var multicast: WifiManager.MulticastLock? = null
    private var registration: NsdManager.RegistrationListener? = null
    private var discovery: NsdManager.DiscoveryListener? = null
    private var resolving = false
    private var resolves = 0
    private val pending = ArrayDeque<NsdServiceInfo>()

    fun start(self: SyncDevice, port: Int): Boolean {
        stop()
        if (!validId(self.id) || port !in 1..65535) return false
        val info = NsdServiceInfo()
        info.serviceName = self.id
        info.serviceType = SERVICE_TYPE
        info.port = port
        info.setAttribute("id", self.id)
        info.setAttribute("name", self.name)
        val registered = object : NsdManager.RegistrationListener {
            override fun onServiceRegistered(serviceInfo: NsdServiceInfo) = Unit
            override fun onRegistrationFailed(serviceInfo: NsdServiceInfo, errorCode: Int) = Unit
            override fun onServiceUnregistered(serviceInfo: NsdServiceInfo) = Unit
            override fun onUnregistrationFailed(serviceInfo: NsdServiceInfo, errorCode: Int) = Unit
        }
        synchronized(lock) {
            ownId = self.id
            this.port = port
            registration = registered
            active = true
        }
        acquireMulticast()
        return try {
            nsd.registerService(info, NsdManager.PROTOCOL_DNS_SD, registered)
            if (!beginBrowse()) {
                stop()
                return false
            }
            true
        } catch (_: Exception) {
            stop()
            false
        }
    }

    fun stop() {
        val listener: NsdManager.DiscoveryListener?
        val registered: NsdManager.RegistrationListener?
        synchronized(lock) {
            if (!active && registration == null && discovery == null) {
                releaseMulticast()
                return
            }
            active = false
            listener = discovery
            registered = registration
            discovery = null
            registration = null
            pending.clear()
            resolving = false
            resolves = 0
        }
        if (listener != null) {
            try {
                nsd.stopServiceDiscovery(listener)
            } catch (_: Exception) {
            }
        }
        if (registered != null) {
            try {
                nsd.unregisterService(registered)
            } catch (_: Exception) {
            }
        }
        releaseMulticast()
        if (Looper.myLooper() != Looper.getMainLooper()) {
            val done = CountDownLatch(1)
            main.post { done.countDown() }
            try {
                done.await(3, TimeUnit.SECONDS)
            } catch (_: InterruptedException) {
                Thread.currentThread().interrupt()
            }
        }
        synchronized(callLock) { }
    }

    fun refresh() {
        val listener: NsdManager.DiscoveryListener?
        synchronized(lock) {
            if (!active) return
            listener = discovery
            discovery = null
            // Before API 34 a resolve may never end.
            pending.clear()
            resolving = false
            resolves = 0
        }
        if (listener != null) {
            try {
                nsd.stopServiceDiscovery(listener)
            } catch (_: Exception) {
            }
        }
        beginBrowse()
    }

    private fun beginBrowse(): Boolean {
        val listener = object : NsdManager.DiscoveryListener {
            override fun onDiscoveryStarted(serviceType: String) = Unit
            override fun onDiscoveryStopped(serviceType: String) = Unit
            override fun onStartDiscoveryFailed(serviceType: String, errorCode: Int) = Unit
            override fun onStopDiscoveryFailed(serviceType: String, errorCode: Int) = Unit

            override fun onServiceFound(serviceInfo: NsdServiceInfo) {
                enqueueResolve(serviceInfo)
            }

            override fun onServiceLost(serviceInfo: NsdServiceInfo) = Unit
        }
        synchronized(lock) {
            if (!active) return false
            discovery = listener
        }
        return try {
            nsd.discoverServices(SERVICE_TYPE, NsdManager.PROTOCOL_DNS_SD, listener)
            true
        } catch (_: Exception) {
            synchronized(lock) {
                if (discovery === listener) discovery = null
            }
            false
        }
    }

    private fun enqueueResolve(serviceInfo: NsdServiceInfo) {
        val start: NsdServiceInfo?
        synchronized(lock) {
            if (!active) return
            if (Build.VERSION.SDK_INT < 34) {
                pending.addLast(serviceInfo)
                start = takeResolveLocked()
            } else {
                if (resolves >= MAX_RESOLVES) return
                resolves++
                start = serviceInfo
            }
        }
        if (start != null) startResolve(start)
    }

    private fun takeResolveLocked(): NsdServiceInfo? {
        if (!active || resolving || pending.isEmpty()) return null
        if (resolves >= MAX_RESOLVES) return null
        resolving = true
        resolves++
        return pending.removeFirst()
    }

    @Suppress("DEPRECATION")  // the replacement needs API 34
    private fun startResolve(serviceInfo: NsdServiceInfo) {
        val listener = object : NsdManager.ResolveListener {
            override fun onResolveFailed(failed: NsdServiceInfo, errorCode: Int) {
                resolveDone()
            }

            override fun onServiceResolved(resolved: NsdServiceInfo) {
                try {
                    handleResolved(resolved)
                } catch (_: Exception) {
                }
                resolveDone()
            }
        }
        try {
            nsd.resolveService(serviceInfo, listener)
        } catch (_: Exception) {
            resolveDone()
        }
    }

    private fun resolveDone() {
        val next: NsdServiceInfo?
        synchronized(lock) {
            if (resolves > 0) resolves--
            resolving = false
            next = takeResolveLocked()
        }
        if (next != null) startResolve(next)
    }

    private fun handleResolved(info: NsdServiceInfo) {
        val idTxt = txt(info, "id")
        val nameTxt = txt(info, "name")
        val id = if (!idTxt.isNullOrEmpty()) idTxt else info.serviceName ?: return
        val name = nameTxt ?: ""
        val addresses = addressesOf(info)
        var chosen: String? = null
        for (address in addresses) {
            val v4 = ipv4Bytes(address) ?: continue
            if (privateOrLinkLocal(v4)) {
                chosen = ipv4Text(v4)
                break
            }
        }
        val host = chosen ?: return
        val device = parse(id, name, host, info.port) ?: return
        deliver(device)
    }

    private fun deliver(device: FoundDevice) {
        main.post {
            synchronized(callLock) {
                val currentId: String
                val still: Boolean
                synchronized(lock) {
                    still = active
                    currentId = ownId
                }
                if (!still || device.device.id == currentId) return@post
                try {
                    found(device)
                } catch (_: Exception) {
                }
            }
        }
    }

    private fun acquireMulticast() {
        if (Build.VERSION.SDK_INT >= 34) return  // the system does it, and only while it is needed
        try {
            val wifi = app.getSystemService(WifiManager::class.java) ?: return
            val held = wifi.createMulticastLock("more_keyboard")
            held.setReferenceCounted(false)
            held.acquire()
            multicast = held
        } catch (_: Exception) {
        }
    }

    private fun releaseMulticast() {
        val held = multicast
        multicast = null
        if (held != null && held.isHeld) {
            try {
                held.release()
            } catch (_: Exception) {
            }
        }
    }

    companion object {
        private const val SERVICE_TYPE = "_more-keyboard._tcp."
        private const val MAX_RESOLVES = 32
        private const val MAX_NAME = 64

        fun parse(id: String, name: String, address: String, port: Int): FoundDevice? {
            if (!validId(id) || port !in 1..65535) return null
            val bytes = parseIpv4(address) ?: return null
            if (!privateOrLinkLocal(bytes)) return null
            val cleaned = cutUtf8(stripControls(name), MAX_NAME)
            return FoundDevice(SyncDevice(id, cleaned), ipv4Text(bytes), port)
        }

        private fun validId(id: String): Boolean {
            if (id.length != 32) return false
            for (c in id) {
                if (c !in '0'..'9' && c !in 'a'..'f') return false
            }
            return true
        }

        private fun txt(info: NsdServiceInfo, key: String): String? {
            val value = info.attributes[key] ?: return null
            return try {
                String(value, Charsets.UTF_8)
            } catch (_: Exception) {
                null
            }
        }

        private fun addressesOf(info: NsdServiceInfo): List<InetAddress> {
            if (Build.VERSION.SDK_INT >= 34) {
                return info.hostAddresses ?: emptyList()
            }
            @Suppress("DEPRECATION")
            val host = info.host
            return if (host != null) listOf(host) else emptyList()
        }

        private fun ipv4Bytes(address: InetAddress): ByteArray? {
            if (address is Inet4Address) return address.address
            val mapped = address.address
            if (mapped.size == 16 && mapped[10] == 0xFF.toByte() && mapped[11] == 0xFF.toByte()) {
                return mapped.copyOfRange(12, 16)
            }
            return null
        }

        private fun parseIpv4(address: String): ByteArray? {
            val parts = address.split('.')
            if (parts.size != 4) return null
            val out = ByteArray(4)
            for (i in 0..3) {
                val n = parts[i].toIntOrNull() ?: return null
                if (n !in 0..255) return null
                out[i] = n.toByte()
            }
            return out
        }

        private fun privateOrLinkLocal(ip: ByteArray): Boolean {
            val a = ip[0].toInt() and 0xFF
            val b = ip[1].toInt() and 0xFF
            if (a == 10) return true
            if (a == 172 && b in 16..31) return true
            if (a == 192 && b == 168) return true
            if (a == 169 && b == 254) return true
            return false
        }

        private fun ipv4Text(ip: ByteArray): String {
            return "${ip[0].toInt() and 0xFF}.${ip[1].toInt() and 0xFF}." +
                "${ip[2].toInt() and 0xFF}.${ip[3].toInt() and 0xFF}"
        }

        private fun stripControls(text: String): String {
            val out = StringBuilder(text.length)
            var i = 0
            while (i < text.length) {
                val cp = text.codePointAt(i)
                val n = Character.charCount(cp)
                if (cp >= 0x20 && cp != 0x7F && (cp < 0x80 || cp > 0x9F)) {
                    if (!(cp in 0xD800..0xDFFF)) out.appendCodePoint(cp)
                }
                i += n
            }
            return out.toString()
        }

        private fun cutUtf8(text: String, maxBytes: Int): String {
            val bytes = text.toByteArray(Charsets.UTF_8)
            if (bytes.size <= maxBytes) return text
            var n = maxBytes
            while (n > 0 && (bytes[n].toInt() and 0xC0) == 0x80) n--
            return String(bytes, 0, n, Charsets.UTF_8)
        }
    }
}
