package io.github.ccjake.morekeyboard

import android.os.ParcelFileDescriptor
import android.system.Os
import android.system.OsConstants
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.StandardSocketOptions
import java.nio.ByteBuffer
import java.nio.channels.SelectionKey
import java.nio.channels.Selector
import java.nio.channels.ServerSocketChannel
import java.nio.channels.SocketChannel
import java.util.concurrent.ConcurrentLinkedQueue
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong

/** Connections to other devices in the local network. One thread of its own. */
class SyncNode(private val store: DeviceStore, private val callbacks: SyncCallbacks) {
    private val life = Any()
    private val commands = ConcurrentLinkedQueue<Command>()
    private val pairingBusy = AtomicBoolean(false)
    private val nextPairingId = AtomicLong(1)
    private val stopRequested = AtomicBoolean(false)
    private val running = AtomicBoolean(false)
    private val boundPort = AtomicInteger(0)
    private val connectedLock = Any()
    private val queueLock = Any()
    private var connectedIds: Set<String> = emptySet()

    @Volatile private var worker: Thread? = null
    @Volatile private var selector: Selector? = null

    fun start(address: String, port: Int): Boolean = synchronized(life) {
        val previous = worker
        if (previous != null) {
            if (running.get() && !stopRequested.get()) return false
            if (previous !== Thread.currentThread()) {
                try {
                    previous.join()
                } catch (_: InterruptedException) {
                    Thread.currentThread().interrupt()
                    return false
                }
            } else {
                return false
            }
        }
        if (running.get()) return false
        if (!store.ok || store.self.id.length != 32) return false
        if (port !in 0..65535) return false
        val bindAddress = try {
            InetAddress.getByName(address)
        } catch (_: Exception) {
            return false
        }
        val sel = try {
            Selector.open()
        } catch (_: Exception) {
            return false
        }
        val server = try {
            ServerSocketChannel.open()
        } catch (_: Exception) {
            closeQuietly(sel)
            return false
        }
        try {
            server.configureBlocking(false)
            server.setOption(StandardSocketOptions.SO_REUSEADDR, false)
            server.bind(InetSocketAddress(bindAddress, port))
            server.register(sel, SelectionKey.OP_ACCEPT)
        } catch (_: Exception) {
            closeQuietly(server)
            closeQuietly(sel)
            return false
        }
        val local = try {
            (server.localAddress as InetSocketAddress).port
        } catch (_: Exception) {
            closeQuietly(server)
            closeQuietly(sel)
            return false
        }
        if (local == 0) {
            closeQuietly(server)
            closeQuietly(sel)
            return false
        }
        commands.clear()
        stopRequested.set(false)
        pairingBusy.set(false)
        boundPort.set(local)
        selector = sel
        running.set(true)
        val thread = Thread({
            loop(sel, server)
        }, "sync-node")
        thread.isDaemon = true
        worker = thread
        thread.start()
        true
    }

    fun stop() {
        stopRequested.set(true)
        selector?.wakeup()
        val thread = worker ?: return
        if (thread === Thread.currentThread()) return
        synchronized(life) {
            val current = worker ?: return
            if (current === Thread.currentThread()) return
            try {
                current.join()
            } catch (_: InterruptedException) {
                Thread.currentThread().interrupt()
            }
        }
    }

    val port: Int
        get() = boundPort.get()

    fun allowPairing(allow: Boolean) {
        post(Command.Allow(allow))
    }

    fun pair(address: String, port: Int): Long {
        if (!running.get() || stopRequested.get()) return 0
        if (!pairingBusy.compareAndSet(false, true)) return 0
        val id = nextPairingId.getAndIncrement()
        if (!post(Command.Pair(id, address, port))) {
            pairingBusy.set(false)
            return 0
        }
        return id
    }

    fun answer(pairing: Long, sameCode: Boolean) {
        if (pairing == 0L) return
        post(Command.Answer(pairing, sameCode))
    }

    fun deviceFound(found: FoundDevice) {
        post(Command.Found(found.device.id, found.address, found.port))
    }

    fun unpair(id: String) {
        post(Command.Unpair(id))
    }

    fun localText(text: String, sensitive: Boolean) {
        post(Command.Local(text, sensitive))
    }

    fun connected(): Set<String> = synchronized(connectedLock) { connectedIds }

    private fun post(command: Command): Boolean {
        synchronized(queueLock) {
            if (!running.get() || stopRequested.get()) return false
            commands.add(command)
        }
        selector?.wakeup()
        return true
    }

    private fun loop(sel: Selector, server: ServerSocketChannel) {
        val state = State(store, callbacks, pairingBusy, nextPairingId)
        try {
            while (!stopRequested.get()) {
                drain(state, sel)
                if (stopRequested.get()) break
                state.checkTimers()
                state.checkPeerTimers(sel)
                state.compact()
                publish(state)
                val timeout = state.waitTimeout()
                try {
                    sel.select(timeout)
                } catch (_: Exception) {
                    continue
                }
                if (stopRequested.get()) break
                val keys = sel.selectedKeys().iterator()
                while (keys.hasNext()) {
                    val key = keys.next()
                    keys.remove()
                    if (!key.isValid) continue
                    try {
                        if (key.isAcceptable) {
                            state.acceptPending(server, sel)
                        } else {
                            val conn = key.attachment() as? Conn ?: continue
                            if (conn.closed) continue
                            if (key.isConnectable) state.onConnectable(conn)
                            if (!conn.closed && key.isReadable) state.onReadable(conn)
                            if (!conn.closed && key.isWritable) state.onWritable(conn)
                        }
                    } catch (_: Exception) {
                        val conn = key.attachment() as? Conn
                        if (conn != null) state.dropConn(conn, true)
                    }
                }
                drain(state, sel)
                publish(state)
            }
        } catch (_: Exception) {
        }
        synchronized(queueLock) { stopRequested.set(true) }  // nothing is queued from here on
        try {
            state.closeAll()
            failQueued(state)
        } catch (_: Exception) {
        }
        closeQuietly(server)
        closeQuietly(sel)
        selector = null
        boundPort.set(0)
        synchronized(connectedLock) { connectedIds = emptySet() }
        running.set(false)
        worker = null
    }

    private fun drain(state: State, sel: Selector) {
        while (!stopRequested.get()) {
            val command = commands.poll() ?: break
            state.process(command, sel)
        }
        publish(state)
    }

    private fun failQueued(state: State) {
        while (true) {
            val command = commands.poll() ?: break
            if (command is Command.Pair) {
                state.beginPairing(command.id)
                state.finishPairing(command.id, false)
            }
        }
    }

    private fun publish(state: State) {
        synchronized(connectedLock) { connectedIds = state.connectedIds() }
    }

    private sealed class Command {
        class Allow(val allow: Boolean) : Command()
        class Pair(val id: Long, val address: String, val port: Int) : Command()
        class Answer(val id: Long, val same: Boolean) : Command()
        class Found(val id: String, val address: String, val port: Int) : Command()
        class Unpair(val id: String) : Command()
        class Local(val text: String, val sensitive: Boolean) : Command()
    }

    private class Peer(
        val id: String,
        var address: String = "",
        var port: Int = 0,
        var backoff: Int = 0,
        var retryAt: Long = 0,
        var delayConnect: Boolean = false,
        var delayAt: Long = 0,
    )

    private class Conn(
        val channel: SocketChannel,
        val key: SelectionKey,
        var native: Long,
        val incoming: Boolean,
        var connecting: Boolean,
        var pairing: Boolean,
        var pairingId: Long,
        var peerId: String,
        var address: String,
        var port: Int,
    ) {
        var started = false
        var ready = false
        var closed = false
        var pairedSaved = false
        var deadline = 0L
        var pending: ByteBuffer? = null
    }

    private class State(
        val store: DeviceStore,
        val callbacks: SyncCallbacks,
        val pairingBusy: AtomicBoolean,
        val nextPairingId: AtomicLong,
    ) {
        val self = store.self
        val selfId = utf8(self.id)
        val selfName = utf8(self.name)
        val lookup = NativeSync.KeyLookup { deviceId ->
            store.key(String(deviceId, Charsets.UTF_8))
        }
        var gate = NativeSync.createGate()
        val conns = ArrayList<Conn>()
        val peers = ArrayList<Peer>()
        var allowPairing = false
        var allowPairingUntil = 0L
        var livePairing = 0L
        var livePairingEnded = false

        fun connectedIds(): Set<String> {
            val ids = LinkedHashSet<String>()
            for (conn in conns) {
                if (!conn.closed && conn.ready && conn.peerId.isNotEmpty()) ids.add(conn.peerId)
            }
            return ids
        }

        fun notifyDevices() {
            try {
                callbacks.onDevicesChanged()
            } catch (_: Exception) {
            }
        }

        fun beginPairing(id: Long) {
            livePairing = id
            livePairingEnded = false
        }

        fun finishPairing(id: Long, success: Boolean) {
            if (id == 0L || livePairingEnded) return
            if (livePairing != 0L && livePairing != id) return
            livePairingEnded = true
            livePairing = 0
            pairingBusy.set(false)
            allowPairing = false
            allowPairingUntil = 0
            try {
                callbacks.onPairingEnded(id, success)
            } catch (_: Exception) {
            }
        }

        fun findPeer(id: String): Peer? = peers.firstOrNull { it.id == id }

        fun ensurePeer(id: String): Peer {
            findPeer(id)?.let { return it }
            val peer = Peer(id)
            peers.add(peer)
            return peer
        }

        fun isPaired(id: String): Boolean = store.key(id) != null

        fun hasReady(id: String): Boolean =
            conns.any { !it.closed && it.ready && it.peerId == id }

        fun hasOutgoingAttempt(id: String): Boolean =
            conns.any { !it.closed && !it.incoming && it.peerId == id }

        fun incomingCount(): Int = conns.count { !it.closed && it.incoming }

        fun incomingNotReady(): Int = conns.count { !it.closed && it.incoming && !it.ready }

        fun closeSocket(conn: Conn) {
            try {
                conn.key.cancel()
            } catch (_: Exception) {
            }
            closeQuietly(conn.channel)
            conn.pending = null
            if (conn.native != 0L) {
                NativeSync.destroy(conn.native)
                conn.native = 0
            }
        }

        fun scheduleRetry(id: String) {
            if (id.isEmpty() || !isPaired(id) || hasReady(id) || hasOutgoingAttempt(id)) return
            val peer = findPeer(id) ?: return
            if (peer.address.isEmpty() || peer.port == 0) return
            if (peer.retryAt != 0L || peer.delayConnect) return
            val idx = if (peer.backoff < 4) peer.backoff else 3
            val wait = BACKOFF[idx]
            if (peer.backoff < 4) peer.backoff++
            peer.retryAt = now() + wait * 1000L
        }

        fun dropConn(conn: Conn, lost: Boolean) {
            if (conn.closed) return
            val wasReady = conn.ready
            val peerId = conn.peerId
            val pairingId = conn.pairingId
            val saved = conn.pairedSaved
            conn.closed = true
            conn.ready = false
            closeSocket(conn)
            if (pairingId != 0L) finishPairing(pairingId, saved)
            if (wasReady) notifyDevices()
            if (lost && peerId.isNotEmpty() && isPaired(peerId) && !hasReady(peerId)) scheduleRetry(peerId)
        }

        fun queueSend(conn: Conn, data: ByteArray): Boolean {
            if (data.isEmpty()) return true
            val existing = conn.pending
            val already = if (existing != null) existing.remaining() else 0
            if (already + data.size > MAX_PENDING) return false
            val merged = ByteArray(already + data.size)
            if (existing != null && already > 0) existing.get(merged, 0, already)
            data.copyInto(merged, already)
            conn.pending = ByteBuffer.wrap(merged)
            return flushSend(conn)
        }

        fun flushSend(conn: Conn): Boolean {
            val buffer = conn.pending ?: return true
            try {
                while (buffer.hasRemaining()) {
                    val n = conn.channel.write(buffer)
                    if (n == 0) {
                        conn.key.interestOps(SelectionKey.OP_READ or SelectionKey.OP_WRITE)
                        return true
                    }
                }
            } catch (_: Exception) {
                return false
            }
            conn.pending = null
            if (conn.key.isValid) {
                conn.key.interestOps(SelectionKey.OP_READ)
            }
            return true
        }

        fun replaceOlderReady(winner: Conn) {
            for (conn in conns) {
                if (conn === winner || conn.closed || !conn.ready) continue
                if (conn.peerId == winner.peerId) dropConn(conn, false)
            }
        }

        fun handleOutput(conn: Conn, encoded: ByteArray) {
            val output = decode(encoded).also { wipe(encoded) } ?: run {
                dropConn(conn, true)
                return
            }
            if (!queueSend(conn, output.send)) {
                dropConn(conn, true)
                return
            }
            for (event in output.events) {
                if (conn.closed) continue
                when (event.kind) {
                    0 -> {
                        conn.peerId = event.peerId
                        conn.pairing = true
                        conn.deadline = now() + CODE_WAIT_MS
                        if (conn.pairingId == 0L) {
                            if (!pairingBusy.compareAndSet(false, true)) {
                                dropConn(conn, false)
                                break
                            }
                            // pairing id assigned by the node for incoming codes
                            conn.pairingId = nextPairingId.getAndIncrement()
                            beginPairing(conn.pairingId)
                        }
                        try {
                            callbacks.onCode(conn.pairingId, event.text, SyncDevice(event.peerId, event.peerName))
                        } catch (_: Exception) {
                        }
                    }
                    1 -> {
                        conn.peerId = event.peerId
                        conn.pairedSaved = store.add(SyncDevice(event.peerId, event.peerName), event.key)
                        wipe(event.key)
                        val peer = ensurePeer(conn.peerId)
                        if (conn.address.isNotEmpty()) peer.address = conn.address
                        if (conn.port != 0) peer.port = conn.port
                        if (conn.pairedSaved) notifyDevices()
                    }
                    2 -> {
                        if (event.peerId.isNotEmpty()) conn.peerId = event.peerId
                        conn.ready = true
                        val peer = ensurePeer(conn.peerId)
                        peer.backoff = 0
                        peer.retryAt = 0
                        peer.delayConnect = false
                        if (conn.address.isNotEmpty()) peer.address = conn.address
                        if (!conn.incoming && conn.port != 0) peer.port = conn.port
                        replaceOlderReady(conn)
                        if (conn.pairingId != 0L) finishPairing(conn.pairingId, conn.pairedSaved)
                        notifyDevices()
                    }
                    3 -> {
                        val bytes = utf8(event.text)
                        if (gate != 0L && NativeSync.onRemote(gate, bytes)) {
                            try {
                                callbacks.onText(event.text)
                            } catch (_: Exception) {
                            }
                        }
                        wipe(bytes)
                    }
                    else -> {
                        dropConn(conn, true)
                        return
                    }
                }
            }
        }

        fun startChannel(conn: Conn): Boolean {
            if (conn.native == 0L) return false
            conn.started = true
            conn.deadline = now() + if (conn.pairing) PAIR_HANDSHAKE_MS else CONNECT_HANDSHAKE_MS
            handleOutput(conn, NativeSync.start(conn.native))
            return !conn.closed
        }

        fun configure(channel: SocketChannel) {
            channel.configureBlocking(false)
            channel.setOption(StandardSocketOptions.TCP_NODELAY, true)
            channel.setOption(StandardSocketOptions.SO_KEEPALIVE, true)
            // The default is two hours. The numbers are those of linux/tcp.h.
            try {
                ParcelFileDescriptor.fromSocket(channel.socket()).use {
                    Os.setsockoptInt(it.fileDescriptor, OsConstants.IPPROTO_TCP, 4, 120)  // TCP_KEEPIDLE
                    Os.setsockoptInt(it.fileDescriptor, OsConstants.IPPROTO_TCP, 5, 10)  // TCP_KEEPINTVL
                    Os.setsockoptInt(it.fileDescriptor, OsConstants.IPPROTO_TCP, 6, 3)  // TCP_KEEPCNT
                }
            } catch (_: Exception) {
            }
        }

        fun beginConnect(
            sel: Selector,
            address: String,
            port: Int,
            pairing: Boolean,
            peerId: String,
            pairingId: Long,
        ): Boolean {
            if (port !in 1..65535) return false
            val inet = try {
                InetAddress.getByName(address)
            } catch (_: Exception) {
                return false
            }
            val channel = try {
                SocketChannel.open()
            } catch (_: Exception) {
                return false
            }
            try {
                configure(channel)
                val connected = channel.connect(InetSocketAddress(inet, port))
                val native = if (pairing) {
                    NativeSync.pair(selfId, selfName)
                } else {
                    NativeSync.connect(selfId, selfName, utf8(peerId), lookup)
                }
                if (native == 0L) {
                    closeQuietly(channel)
                    return false
                }
                val ops = if (connected) SelectionKey.OP_READ else SelectionKey.OP_CONNECT
                val key = channel.register(sel, ops)
                val conn = Conn(channel, key, native, false, !connected, pairing, pairingId, peerId, address, port)
                conn.deadline = now() + if (pairing) PAIR_HANDSHAKE_MS else CONNECT_HANDSHAKE_MS
                key.attach(conn)
                conns.add(conn)
                if (connected) startChannel(conn)
                return true
            } catch (_: Exception) {
                closeQuietly(channel)
                return false
            }
        }

        fun acceptPending(server: ServerSocketChannel, sel: Selector) {
            while (true) {
                val channel = try {
                    server.accept()
                } catch (_: Exception) {
                    return
                } ?: return
                if (incomingCount() >= MAX_INCOMING || incomingNotReady() >= MAX_INCOMING_NOT_READY) {
                    closeQuietly(channel)
                    continue
                }
                try {
                    configure(channel)
                    val allow = allowPairing && !pairingBusy.get()
                    val native = NativeSync.accept(selfId, selfName, lookup, allow)
                    if (native == 0L) {
                        closeQuietly(channel)
                        continue
                    }
                    val remote = channel.remoteAddress as? InetSocketAddress
                    val address = remote?.address?.hostAddress ?: ""
                    val key = channel.register(sel, SelectionKey.OP_READ)
                    val conn = Conn(channel, key, native, true, false, false, 0, "", address, 0)
                    key.attach(conn)
                    conns.add(conn)
                    startChannel(conn)
                } catch (_: Exception) {
                    closeQuietly(channel)
                }
            }
        }

        fun onConnectable(conn: Conn) {
            try {
                if (!conn.channel.finishConnect()) return
            } catch (_: Exception) {
                dropConn(conn, true)
                return
            }
            conn.connecting = false
            if (conn.key.isValid) conn.key.interestOps(SelectionKey.OP_READ)
            startChannel(conn)
        }

        fun onReadable(conn: Conn) {
            val buffer = ByteBuffer.allocate(64 * 1024)
            try {
                while (true) {
                    buffer.clear()
                    val n = conn.channel.read(buffer)
                    if (n > 0) {
                        if (!conn.started || conn.native == 0L) {
                            dropConn(conn, true)
                            return
                        }
                        val data = ByteArray(n)
                        buffer.flip()
                        buffer.get(data)
                        handleOutput(conn, NativeSync.receive(conn.native, data, n))
                        wipe(data)
                        if (conn.closed) return
                        continue
                    }
                    if (n == 0) return
                    dropConn(conn, true)
                    return
                }
            } catch (_: Exception) {
                if (!conn.closed) dropConn(conn, true)
            } finally {
                wipe(buffer.array())
            }
        }

        fun onWritable(conn: Conn) {
            if (!flushSend(conn)) dropConn(conn, true)
        }

        fun compact() {
            val keep = ArrayList<Conn>(conns.size)
            for (conn in conns) {
                if (conn.closed) {
                    closeSocket(conn)
                } else {
                    keep.add(conn)
                }
            }
            conns.clear()
            conns.addAll(keep)
        }

        fun tryConnectPeer(sel: Selector, peer: Peer, fromDiscovery: Boolean) {
            if (peer.address.isEmpty() || peer.port == 0) return
            if (!isPaired(peer.id) || hasReady(peer.id) || hasOutgoingAttempt(peer.id)) return
            if (fromDiscovery && self.id > peer.id) {
                peer.delayConnect = true
                peer.delayAt = now() + LARGER_ID_WAIT_MS
                peer.retryAt = 0
                return
            }
            peer.delayConnect = false
            peer.retryAt = 0
            if (!beginConnect(sel, peer.address, peer.port, false, peer.id, 0)) scheduleRetry(peer.id)
        }

        fun process(command: Command, sel: Selector) {
            when (command) {
                is Command.Allow -> {
                    allowPairing = command.allow
                    allowPairingUntil = if (command.allow) now() + ALLOW_PAIRING_MS else 0
                }
                is Command.Pair -> {
                    beginPairing(command.id)
                    pairingBusy.set(true)
                    if (!beginConnect(sel, command.address, command.port, true, "", command.id)) {
                        finishPairing(command.id, false)
                    }
                }
                is Command.Answer -> {
                    for (conn in conns) {
                        if (conn.closed || conn.pairingId != command.id || conn.native == 0L) continue
                        handleOutput(conn, NativeSync.confirm(conn.native, command.same))
                        break
                    }
                }
                is Command.Found -> {
                    if (!isPaired(command.id) || command.id == self.id) return
                    val peer = ensurePeer(command.id)
                    if (peer.address != command.address || peer.port != command.port) peer.backoff = 0
                    peer.address = command.address
                    peer.port = command.port
                    peer.retryAt = 0
                    if (!hasReady(command.id)) tryConnectPeer(sel, peer, true)
                }
                is Command.Unpair -> {
                    store.remove(command.id)
                    for (conn in conns) {
                        if (!conn.closed && conn.peerId == command.id) dropConn(conn, false)
                    }
                    peers.removeAll { it.id == command.id }
                    notifyDevices()
                }
                is Command.Local -> {
                    val bytes = utf8(command.text)
                    if (gate != 0L && NativeSync.onLocal(gate, bytes, command.sensitive)) {
                        for (conn in conns) {
                            if (conn.closed || !conn.ready || conn.native == 0L) continue
                            handleOutput(conn, NativeSync.sendText(conn.native, bytes))
                        }
                    }
                    wipe(bytes)
                }
            }
        }

        fun checkTimers() {
            val t = now()
            if (allowPairing && allowPairingUntil != 0L && t >= allowPairingUntil) {
                allowPairing = false
                allowPairingUntil = 0
            }
            for (conn in conns) {
                if (conn.closed || conn.ready) continue
                if (conn.deadline != 0L && t >= conn.deadline) dropConn(conn, true)
            }
        }

        fun checkPeerTimers(sel: Selector) {
            val t = now()
            for (peer in peers) {
                if (peer.delayConnect && t >= peer.delayAt) {
                    peer.delayConnect = false
                    tryConnectPeer(sel, peer, false)
                }
                if (peer.retryAt != 0L && t >= peer.retryAt) {
                    peer.retryAt = 0
                    tryConnectPeer(sel, peer, false)
                }
            }
        }

        /** 0: until something happens. */
        fun waitTimeout(): Long {
            var next = Long.MAX_VALUE
            fun consider(at: Long) {
                if (at != 0L && at < next) next = at
            }
            if (allowPairing) consider(allowPairingUntil)
            for (conn in conns) {
                if (!conn.closed && !conn.ready) consider(conn.deadline)
            }
            for (peer in peers) {
                if (peer.delayConnect) consider(peer.delayAt)
                consider(peer.retryAt)
            }
            return if (next == Long.MAX_VALUE) 0 else (next - now()).coerceAtLeast(1)
        }

        fun closeAll() {
            for (conn in conns) dropConn(conn, false)
            compact()
            peers.clear()
            allowPairing = false
            allowPairingUntil = 0
            livePairing = 0
            livePairingEnded = false
            pairingBusy.set(false)
            if (gate != 0L) {
                NativeSync.destroyGate(gate)
                gate = 0
            }
        }
    }

    private class Event(
        val kind: Int,
        val text: String,
        val peerId: String,
        val peerName: String,
        val key: ByteArray,
    )

    private class Output(val send: ByteArray, val events: List<Event>)

    companion object {
        private const val MAX_INCOMING = 16
        private const val MAX_INCOMING_NOT_READY = 4
        private const val MAX_PENDING = 2 * 1024 * 1024
        private const val CONNECT_HANDSHAKE_MS = 10000L
        private const val PAIR_HANDSHAKE_MS = 10000L
        private const val CODE_WAIT_MS = 120000L
        private const val ALLOW_PAIRING_MS = 120000L
        private const val LARGER_ID_WAIT_MS = 3000L
        private val BACKOFF = intArrayOf(2, 5, 15, 60)

        private fun now(): Long = System.nanoTime() / 1_000_000L

        private fun utf8(text: String): ByteArray = text.toByteArray(Charsets.UTF_8)

        private fun wipe(data: ByteArray) {
            data.fill(0)
        }

        private fun closeQuietly(closeable: AutoCloseable) {
            try {
                closeable.close()
            } catch (_: Exception) {
            }
        }

        private fun decode(data: ByteArray): Output? {
            if (data.isEmpty()) return null
            var at = 0
            fun u32(): Int? {
                if (at + 4 > data.size) return null
                val v = ((data[at].toInt() and 0xFF) shl 24) or
                    ((data[at + 1].toInt() and 0xFF) shl 16) or
                    ((data[at + 2].toInt() and 0xFF) shl 8) or
                    (data[at + 3].toInt() and 0xFF)
                at += 4
                return v
            }
            fun blob(): ByteArray? {
                val n = u32() ?: return null
                if (n < 0 || at + n > data.size) return null
                val out = data.copyOfRange(at, at + n)
                at += n
                return out
            }
            val send = blob() ?: return null
            val events = ArrayList<Event>()
            while (at < data.size) {
                val kind = data[at].toInt() and 0xFF
                at += 1
                val text = blob() ?: return null
                val peerId = blob() ?: return null
                val peerName = blob() ?: return null
                val key = blob() ?: return null
                events.add(
                    Event(
                        kind,
                        String(text, Charsets.UTF_8),
                        String(peerId, Charsets.UTF_8),
                        String(peerName, Charsets.UTF_8),
                        key,
                    ),
                )
            }
            return Output(send, events)
        }
    }
}
