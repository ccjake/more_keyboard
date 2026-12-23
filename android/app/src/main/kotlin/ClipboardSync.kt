package io.github.ccjake.morekeyboard

import android.content.ClipData
import android.content.ClipDescription
import android.content.ClipboardManager
import android.content.ContentResolver
import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.Uri
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.provider.Settings
import java.io.File
import java.util.concurrent.Executors

/** Process-wide clipboard sync. Main thread only. */
object ClipboardSync {
    fun interface Observer {
        fun onSyncChanged()
    }

    data class Pairing(
        val id: Long,
        val code: String,
        val peer: SyncDevice,
        val answered: Boolean,
    )

    data class PairedState(val device: SyncDevice, val connected: Boolean)

    private const val PREFS = "sync"
    private const val KEY_ENABLED = "enabled"
    private const val KEY_SYNC_WORDS = "sync_words"
    private const val MAX_CLIP_ITEMS = 10
    private const val KEY_SYNC_IMAGES = "sync_images"
    private const val MAX_TEXT = 256 * 1024
    private const val FORGET_MS = 5 * 60 * 1000L
    private const val REFRESH_MS = 60_000L
    private const val NET_GAP_MS = 5_000L
    private const val MAX_FOUND = 64
    private const val SENSITIVE_EXTRA = "android.content.extra.IS_SENSITIVE"

    private val main = Handler(Looper.getMainLooper())
    private val observers = ArrayList<Observer>()
    private val found = LinkedHashMap<String, Pair<FoundDevice, Long>>()

    private var app: Context? = null
    private var store: DeviceStore? = null
    private var node: SyncNode? = null
    private var discovery: Discovery? = null
    private var clipboard: ClipboardManager? = null
    private var connectivity: ConnectivityManager? = null
    private var watching = false
    private var lastRefresh = 0L
    private var lastClip: String? = null
    private var lastImage: String? = null  // the same for an image: its address and time
    private var copies = 0L  // counts what was copied here or arrived
    private val imageWork by lazy {
        Executors.newSingleThreadExecutor { Thread(it, "clip-images").apply { isDaemon = true } }
    }
    private var pairing: Pairing? = null
    private var lastResult: Boolean? = null
    private var started = false

    private val clipListener = ClipboardManager.OnPrimaryClipChangedListener { onClipChanged() }

    private val networkCallback = object : ConnectivityManager.NetworkCallback() {
        override fun onAvailable(network: Network) {
            main.post {
                node?.networkChanged()
                requestRefresh(false)
            }
        }

        override fun onLost(network: Network) {
            main.post { requestRefresh(false) }
        }

        override fun onLinkPropertiesChanged(network: Network, linkProperties: android.net.LinkProperties) {
            main.post { requestRefresh(false) }
        }
    }

    private val refreshTick = object : Runnable {
        override fun run() {
            requestRefresh(false)
            forgetOld()
            notifyObservers()
            if (started) main.postDelayed(this, REFRESH_MS)
        }
    }

    private val netRefresh = Runnable { requestRefresh(false) }

    var enabled: Boolean
        get() {
            val context = app ?: return false
            return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY_ENABLED, false)
        }
        set(value) {
            val context = app ?: return
            context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(KEY_ENABLED, value).apply()
            if (value) startSync() else stopSync()
            notifyObservers()
        }

    val running: Boolean
        get() = started

    var syncWords: Boolean
        get() {
            val context = app ?: return true
            return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY_SYNC_WORDS, true)
        }
        set(value) {
            val context = app ?: return
            context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(KEY_SYNC_WORDS, value).apply()
            node?.syncWords(value)
        }

    var syncImages: Boolean
        get() {
            val context = app ?: return true
            return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY_SYNC_IMAGES, true)
        }
        set(value) {
            val context = app ?: return
            context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(KEY_SYNC_IMAGES, value).apply()
            node?.syncImages(value)
        }

    val selfName: String
        get() = store?.self?.name ?: ""

    val storeOk: Boolean
        get() = store?.ok != false

    val pairingState: Pairing?
        get() = pairing

    val pairingResult: Boolean?
        get() = lastResult

    fun start(context: Context) {
        if (app == null) app = context.applicationContext
        if (enabled) startSync()
    }

    /** For the settings: the own name and the members, also while sync is off. */
    fun open(context: Context) {
        start(context)
        ensureStore()
    }

    fun observe(observer: Observer) {
        if (!observers.contains(observer)) observers.add(observer)
    }

    fun forget(observer: Observer) {
        observers.remove(observer)
    }

    fun foundDevices(): List<FoundDevice> {
        forgetOld()
        val members = store?.members()?.map { it.id }?.toSet() ?: emptySet()
        val selfId = store?.self?.id
        return found.values.map { it.first }.filter { it.device.id !in members && it.device.id != selfId }
    }

    fun members(): List<PairedState> {
        val current = store ?: return emptyList()
        if (!current.ok) return emptyList()
        val connected = node?.connected() ?: emptySet()
        return current.members().map { PairedState(it, it.id in connected) }
    }

    fun allowPairing(allow: Boolean) {
        node?.allowPairing(allow)
    }

    fun pair(device: FoundDevice): Long {
        val current = node ?: return 0
        return current.pair(device.address, device.port)
    }

    fun answer(same: Boolean) {
        val current = pairing ?: return
        if (current.answered) return
        pairing = current.copy(answered = true)
        node?.answer(current.id, same)
        notifyObservers()
    }

    fun remove(id: String) {
        val current = node
        if (current != null) {
            current.remove(id)
        } else {
            store?.remove(id)
            notifyObservers()
        }
    }

    fun leave(): Boolean {
        if (!started) return false
        node?.leave()
        return true
    }

    fun clearResult() {
        lastResult = null
    }

    private fun ensureStore() {
        val context = app ?: return
        if (store != null) return
        store = DeviceStore(File(context.noBackupFilesDir, "devices"), deviceName(context))
    }

    private fun startSync() {
        val context = app ?: return
        if (started) return
        stopSync()
        ensureStore()
        val devices = store ?: return
        if (!devices.ok) {
            notifyObservers()
            return
        }
        lateinit var syncNode: SyncNode
        // Nothing of a node that was stopped meanwhile arrives.
        fun later(action: () -> Unit) {
            main.post { if (node === syncNode) action() }
        }
        val callbacks = object : SyncCallbacks {
            override fun onText(text: String) {
                later { writeClip(text) }
            }

            override fun onImage(image: ByteArray) {
                later { writeImage(image) }
            }

            override fun onCode(pairing: Long, code: String, peer: SyncDevice) {
                later { pairingCode(pairing, code, peer) }
            }

            override fun onPairingEnded(pairing: Long, success: Boolean) {
                later { pairingEnded(pairing, success) }
            }

            override fun onDevicesChanged() {
                later { notifyObservers() }
            }
        }
        val wordStore = Words.get(context)
        syncNode = SyncNode(devices, callbacks, wordStore)
        if (!syncNode.start("0.0.0.0", 0) || syncNode.port == 0) {
            syncNode.stop()
            notifyObservers()
            return
        }
        syncNode.syncWords(syncWords)
        syncNode.syncImages(syncImages)
        val disc = Discovery(context) { device ->
            onFound(device)
        }
        if (!disc.start(devices.self, syncNode.port)) {
            disc.stop()
            syncNode.stop()
            notifyObservers()
            return
        }
        wordStore.setListener { syncNode.wordsChanged() }
        node = syncNode
        discovery = disc
        startClipboard(context)
        startNetwork(context)
        started = true
        lastRefresh = SystemClock.uptimeMillis()
        main.removeCallbacks(refreshTick)
        main.postDelayed(refreshTick, REFRESH_MS)
        notifyObservers()
    }

    private fun stopSync() {
        started = false
        main.removeCallbacks(refreshTick)
        main.removeCallbacks(netRefresh)
        stopNetwork()
        stopClipboard()
        discovery?.stop()
        discovery = null
        app?.let { Words.get(it).setListener(null) }
        node?.stop()
        node = null
        found.clear()
        pairing = null
        notifyObservers()
    }

    private fun startClipboard(context: Context) {
        val manager = context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        clipboard = manager
        try {
            manager.addPrimaryClipChangedListener(clipListener)
            watching = true
        } catch (_: Exception) {
            watching = false
        }
    }

    private fun stopClipboard() {
        if (watching) {
            try {
                clipboard?.removePrimaryClipChangedListener(clipListener)
            } catch (_: Exception) {
            }
        }
        watching = false
        clipboard = null
        lastClip = null
        lastImage = null
        copies++
    }

    private fun startNetwork(context: Context) {
        val manager = context.getSystemService(Context.CONNECTIVITY_SERVICE) as ConnectivityManager
        connectivity = manager
        try {
            manager.registerDefaultNetworkCallback(networkCallback)
        } catch (_: Exception) {
        }
    }

    private fun stopNetwork() {
        try {
            connectivity?.unregisterNetworkCallback(networkCallback)
        } catch (_: Exception) {
        }
        connectivity = null
    }

    private fun onClipChanged() {
        if (!started) return
        val manager = clipboard ?: return
        val clip = try {
            manager.primaryClip
        } catch (_: Exception) {
            return
        } ?: return
        val desc = try {
            clip.description
        } catch (_: Exception) {
            return
        } ?: return
        val plain = desc.hasMimeType(ClipDescription.MIMETYPE_TEXT_PLAIN)
        val html = desc.hasMimeType(ClipDescription.MIMETYPE_TEXT_HTML)
        val sensitive = isSensitive(desc)
        if (!plain && !html) {
            if (desc.hasMimeType("image/*")) onImageCopied(clip, desc, sensitive)
            return
        }
        val text = if (sensitive) {
            ""
        } else {
            clipText(clip) ?: return
        }
        if (!sensitive) {
            val bytes = text.toByteArray(Charsets.UTF_8)
            if (bytes.size > MAX_TEXT) return
        }
        // The system may report a clip twice. The second report must not send the old
        // text again while a newer one from another device is on its way to the clipboard.
        if (!sensitive && text == lastClip) return
        // A messenger puts a description next to the image: the image is meant.
        if (!sensitive && syncImages) {
            val image = imageUris(clip)
            if (image.isNotEmpty()) {
                sendImage(image, desc, text)
                return
            }
        }
        lastClip = if (sensitive) null else text
        lastImage = null
        copies++
        node?.localText(text, sensitive)
    }

    private fun onImageCopied(clip: ClipData, desc: ClipDescription, sensitive: Boolean) {
        val context = app ?: return
        if (sensitive) {
            lastClip = null
            lastImage = null
            copies++
            node?.localText("", true)
            return
        }
        if (!syncImages) return
        val uris = imageUris(clip)
        if (uris.isNotEmpty()) sendImage(uris, desc, null)
    }

    /** What may be an image, without those that this app put there. */
    private fun imageUris(clip: ClipData): List<Uri> {
        val context = app ?: return emptyList()
        return (0 until minOf(clip.itemCount, MAX_CLIP_ITEMS)).mapNotNull { clip.getItemAt(it)?.uri }
            .filter { it.scheme == ContentResolver.SCHEME_CONTENT && !ClipImages.isOwn(context, it) }
    }

    /** Sends the first of [uris] that is an image, or [text] if there is none. */
    private fun sendImage(uris: List<Uri>, desc: ClipDescription, text: String?) {
        val context = app ?: return
        val seen = "${uris[0]} ${desc.timestamp}"
        if (seen == lastImage) return
        lastImage = seen
        lastClip = text
        val copy = ++copies
        val from = node
        imageWork.execute {
            val image = uris.firstNotNullOfOrNull { uri ->
                if (text == null || ClipImages.isImage(context.contentResolver, uri)) {
                    ClipImages.read(context.contentResolver, uri)
                } else {
                    null
                }
            }
            main.post {
                if (copy != copies || node !== from) return@post
                if (image != null) from?.localImage(image) else if (text != null) from?.localText(text, false)
            }
        }
    }

    private fun writeImage(image: ByteArray) {
        if (!started) return
        val context = app ?: return
        val copy = ++copies
        imageWork.execute {
            val clip = ClipImages.store(context, image) ?: return@execute
            main.post {
                if (copy != copies || !started) return@post  // something newer was copied meanwhile
                lastClip = null
                lastImage = null
                try {
                    clipboard?.setPrimaryClip(clip)
                } catch (_: Exception) {
                }
            }
        }
    }

    private fun clipText(clip: ClipData): String? {
        if (clip.itemCount <= 0) return null
        return clip.getItemAt(0)?.text?.toString()
    }

    private fun isSensitive(desc: ClipDescription): Boolean {
        val extras = desc.extras ?: return false
        if (Build.VERSION.SDK_INT >= 33 && extras.getBoolean(ClipDescription.EXTRA_IS_SENSITIVE, false)) {
            return true
        }
        return extras.getBoolean(SENSITIVE_EXTRA, false)
    }

    private fun writeClip(text: String) {
        if (!started) return
        val manager = clipboard ?: return
        lastClip = text
        lastImage = null
        copies++
        try {
            manager.setPrimaryClip(ClipData.newPlainText("more_keyboard", text))
        } catch (_: Exception) {
        }
    }

    private fun onFound(device: FoundDevice) {
        if (!started) return
        node?.deviceFound(device)
        forgetOld()
        if (found.size < MAX_FOUND || found.containsKey(device.device.id)) {
            found[device.device.id] = device to SystemClock.uptimeMillis()
        }
        notifyObservers()
    }

    private fun pairingCode(id: Long, code: String, peer: SyncDevice) {
        pairing = Pairing(id, code, peer, false)
        lastResult = null
        notifyObservers()
    }

    private fun pairingEnded(id: Long, success: Boolean) {
        val current = pairing
        if (current != null && current.id != id) return
        pairing = null
        lastResult = success
        notifyObservers()
    }

    private fun requestRefresh(force: Boolean) {
        if (!started) return
        val disc = discovery ?: return
        val now = SystemClock.uptimeMillis()
        if (!force && lastRefresh != 0L && now - lastRefresh < NET_GAP_MS) {
            val wait = NET_GAP_MS - (now - lastRefresh)
            main.removeCallbacks(netRefresh)
            main.postDelayed(netRefresh, if (wait <= 0L) 1L else wait)
            return
        }
        lastRefresh = now
        main.removeCallbacks(netRefresh)
        disc.refresh()
    }

    private fun forgetOld() {
        val now = SystemClock.uptimeMillis()
        val stale = found.entries.filter { now - it.value.second > FORGET_MS }.map { it.key }
        for (id in stale) found.remove(id)
    }

    private fun notifyObservers() {
        val copy = observers.toList()
        for (observer in copy) {
            try {
                observer.onSyncChanged()
            } catch (_: Exception) {
            }
        }
    }

    private fun deviceName(context: Context): String {
        val named = try {
            Settings.Global.getString(context.contentResolver, Settings.Global.DEVICE_NAME)
        } catch (_: Exception) {
            null
        }
        if (!named.isNullOrBlank()) return named
        val model = Build.MODEL
        return if (model.isNullOrBlank()) "Android" else model
    }
}
