package io.github.ccjake.morekeyboard

import android.os.ParcelFileDescriptor
import android.os.SystemClock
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
class SyncNode(
    private val store: DeviceStore,
    private val callbacks: SyncCallbacks,
    private val words: UserWordStore? = null,
) {
    private val life = Any()
    private val commands = ConcurrentLinkedQueue<Command>()
    private val imagesOn = AtomicBoolean(true)  // not in the queue: off counts at once, also for what is arriving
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
        if (store.identity.size != 65 || store.identity[0] != 4.toByte()) return false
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

    /** Another network, or the same one again: attempts from before lead nowhere. */
    fun networkChanged() {
        post(Command.Network)
    }

    fun remove(id: String) {
        post(Command.Remove(id))
    }

    fun leave() {
        post(Command.Leave)
    }

    fun localText(text: String, sensitive: Boolean) {
        post(Command.Local(text, sensitive))
    }

    /** A PNG or JPEG that was copied here. */
    fun localImage(image: ByteArray) {
        post(Command.LocalImage(image))
    }

    fun wordsChanged() {
        post(Command.WordsChanged)
    }

    fun syncWords(enabled: Boolean) {
        post(Command.SyncWords(enabled))
    }

    /** On at first. Off: no image goes out and none is taken. */
    fun syncImages(enabled: Boolean) {
        imagesOn.set(enabled)
        if (!enabled) post(Command.ImagesOff)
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
        val state = State(store, callbacks, pairingBusy, nextPairingId, words, imagesOn)
        state.selector = sel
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
        class Remove(val id: String) : Command()
        object Leave : Command()
        object Network : Command()
        class Local(val text: String, val sensitive: Boolean) : Command()
        class LocalImage(val image: ByteArray) : Command()
        object ImagesOff : Command()
        object WordsChanged : Command()
        class SyncWords(val enabled: Boolean) : Command()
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
        var protocol: Int,
    ) {
        var started = false
        var ready = false
        var closed = false
        var pairedSaved = false
        var deadline = 0L
        var textAt = 0L  // when the last clipboard text or part of an image was sent
        var pending: ByteBuffer? = null
    }

    private class State(
        val store: DeviceStore,
        val callbacks: SyncCallbacks,
        val pairingBusy: AtomicBoolean,
        val nextPairingId: AtomicLong,
        val words: UserWordStore?,
        val imagesOn: AtomicBoolean,
    ) {
        val self = store.self
        val selfId = utf8(self.id)
        val selfName = utf8(self.name)
        val selfIdentity = store.identity.copyOf()
        val lookup = NativeSync.KeyLookup { deviceId, kind ->
            store.key(String(deviceId, Charsets.UTF_8), kind)
        }
        var gate = NativeSync.createGate()
        var selector: Selector? = null
        val conns = ArrayList<Conn>()
        val peers = ArrayList<Peer>()
        val strangers = ArrayList<String>()
        var allowPairing = false
        var allowPairingUntil = 0L
        var livePairing = 0L
        var livePairingEnded = false
        var syncWords = true
        var pairingAddress = ""
        var pairingPort = 0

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

        fun isMember(id: String): Boolean = store.isMember(id)

        fun hasReady(id: String): Boolean =
            conns.any { !it.closed && it.ready && it.peerId == id }

        fun away(): ByteArray = utf8(store.members().filter { !hasReady(it.id) }.joinToString("") { it.id })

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
            if (id.isEmpty() || !isMember(id) || hasReady(id) || hasOutgoingAttempt(id)) return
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
            val unsure = conn.textAt != 0L && now() - conn.textAt < UNSURE_MS
            if (unsure && gate != 0L && isMember(conn.peerId)) NativeSync.lost(gate, utf8(conn.peerId))
            val wasReady = conn.ready
            val peerId = conn.peerId
            val pairingId = conn.pairingId
            val saved = conn.pairedSaved
            val silent = conn.native != 0L && NativeSync.silent(conn.native)
            // Without a connection the silence says nothing about the other side.
            val outgoing = !conn.incoming && conn.started
            val pairing = conn.pairing
            val protocol = conn.protocol
            conn.closed = true
            conn.ready = false
            closeSocket(conn)
            // An older device closes at once. Silence until the end of the time says nothing about it.
            if (lost && outgoing && silent && protocol > PROTOCOL_OLD && now() < conn.deadline) {
                if (pairing && pairingId != 0L && pairingPort != 0) {
                    val sel = selector
                    if (sel != null &&
                        beginConnect(sel, pairingAddress, pairingPort, true, "", pairingId, protocol - 1)
                    ) {
                        return
                    }
                    finishPairing(pairingId, false)
                    return
                }
                if (!pairing && peerId.isNotEmpty()) oldProtocol[peerId] = Older(protocol - 1, SystemClock.elapsedRealtime())
            }
            if (pairingId != 0L) finishPairing(pairingId, saved)
            if (wasReady) notifyDevices()
            if (lost && peerId.isNotEmpty() && isMember(peerId) && !hasReady(peerId)) scheduleRetry(peerId)
        }

        fun closeGracefully(conn: Conn) {
            if (conn.closed) return
            flushSend(conn)
            try {
                conn.channel.shutdownOutput()
            } catch (_: Exception) {
            }
            dropConn(conn, false)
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

        fun sendList(conn: Conn, list: ByteArray) {
            if (conn.closed || !conn.ready || conn.native == 0L || list.isEmpty()) return
            handleOutput(conn, NativeSync.sendGroup(conn.native, list))
        }

        fun sendListToReady(except: Conn?) {
            val list = store.list() ?: return
            if (list.isEmpty()) {
                wipe(list)
                return
            }
            for (conn in conns) {
                if (conn === except || conn.closed || !conn.ready || conn.native == 0L) continue
                sendList(conn, list)
            }
            wipe(list)
        }

        fun sendPending(conn: Conn) {
            // It speaks a newer protocol after all (a drop was a network hiccup, or it was updated).
            val older = oldProtocol[conn.peerId]
            if (older != null && conn.native != 0L && NativeSync.protocol(conn.native) > older.protocol) {
                oldProtocol.remove(conn.peerId)
            }
            val storeWords = words ?: return
            if (!syncWords || conn.closed || !conn.ready || conn.native == 0L || conn.peerId.isEmpty()) return
            if (!NativeSync.words(conn.native)) return
            val message = storeWords.pending(conn.peerId) ?: return
            handleOutput(conn, NativeSync.sendWords(conn.native, message))
            wipe(message)
        }

        /** What the user copied here while this device was away. */
        fun sendCatchUp(conn: Conn) {
            if (gate == 0L || conn.closed || !conn.ready || conn.native == 0L || conn.peerId.isEmpty()) return
            val text = NativeSync.catchUp(gate, utf8(conn.peerId))
            if (text.isNotEmpty()) {
                sendClip(conn, text)
                wipe(text)
                return
            }
            if (imagesOn.get() && NativeSync.protocol(conn.native) >= PROTOCOL_IMAGES &&
                NativeSync.catchUpImage(gate, utf8(conn.peerId))
            ) {
                sendImage(conn)
            }
        }

        /** The image in the gate. */
        fun sendImage(conn: Conn) {
            if (conn.closed || !conn.ready || conn.native == 0L || !NativeSync.startImage(conn.native, gate)) return
            pumpImage(conn)
        }

        /** As much as the socket takes; the rest when it is writable again. In between texts go out. */
        fun pumpImage(conn: Conn) {
            while (!conn.closed && conn.ready && (conn.pending?.remaining() ?: 0) < IMAGE_AHEAD &&
                NativeSync.imagePending(conn.native)
            ) {
                conn.textAt = now()
                handleOutput(conn, NativeSync.sendImagePart(conn.native))
            }
        }

        /** Something newer was copied. */
        fun dropImages() {
            for (conn in conns) {
                if (!conn.closed && conn.native != 0L) NativeSync.dropImages(conn.native)
            }
        }

        fun sendClip(conn: Conn, text: ByteArray) {
            conn.textAt = now()
            handleOutput(conn, NativeSync.sendText(conn.native, text))
        }

        fun sendPendingToReady(except: Conn?) {
            if (!syncWords || words == null) return
            for (conn in conns) {
                if (conn === except || conn.closed || !conn.ready) continue
                sendPending(conn)
            }
        }

        fun dropGoneMembers() {
            for (conn in conns) {
                if (conn.closed || conn.peerId.isEmpty()) continue
                if (!isMember(conn.peerId) && (conn.ready || !conn.pairing)) closeGracefully(conn)
            }
            for (peer in peers) {
                if (!isMember(peer.id)) {
                    words?.forget(peer.id)
                    peer.retryAt = 0
                    peer.delayConnect = false
                    peer.backoff = 0
                }
            }
        }

        fun connectNewMembers() {
            val sel = selector ?: return
            for (device in store.members()) {
                strangers.remove(device.id)
                val peer = findPeer(device.id) ?: continue
                if (!hasReady(device.id)) tryConnectPeer(sel, peer, true)
            }
        }

        fun rememberStranger(id: String) {
            if (isMember(id) || id == self.id) {
                strangers.remove(id)
                return
            }
            if (strangers.contains(id)) return
            if (strangers.size >= MAX_STRANGERS) {
                val oldest = strangers.removeAt(0)
                if (!isMember(oldest) && !hasReady(oldest) && !hasOutgoingAttempt(oldest)) {
                    peers.removeAll { it.id == oldest }
                }
            }
            strangers.add(id)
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
                if (conn.closed) {
                    wipe(event.data)
                    continue
                }
                when (event.kind) {
                    0 -> {
                        conn.peerId = event.peerId
                        conn.pairing = true
                        conn.deadline = now() + CODE_WAIT_MS
                        if (conn.pairingId == 0L) {
                            if (!pairingBusy.compareAndSet(false, true)) {
                                wipe(event.data)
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
                        wipe(event.data)
                    }
                    1 -> {
                        conn.peerId = event.peerId
                        conn.pairedSaved = store.joined(SyncDevice(event.peerId, event.peerName), event.data)
                        wipe(event.data)
                        val peer = ensurePeer(conn.peerId)
                        if (conn.address.isNotEmpty()) peer.address = conn.address
                        if (conn.port != 0) peer.port = conn.port
                        if (!conn.pairedSaved) {
                            dropConn(conn, false)
                            return
                        }
                        strangers.remove(conn.peerId)
                        sendListToReady(conn)
                        notifyDevices()
                    }
                    2 -> {
                        if (event.peerId.isNotEmpty()) conn.peerId = event.peerId
                        val learned = store.seen(SyncDevice(event.peerId, event.peerName), event.data)
                        wipe(event.data)
                        if (!isMember(conn.peerId)) {  // removed during the handshake
                            dropConn(conn, false)
                            return
                        }
                        if (learned) sendListToReady(conn)
                        conn.ready = true
                        val peer = ensurePeer(conn.peerId)
                        peer.backoff = 0
                        peer.retryAt = 0
                        peer.delayConnect = false
                        if (conn.address.isNotEmpty()) peer.address = conn.address
                        if (!conn.incoming && conn.port != 0) peer.port = conn.port
                        replaceOlderReady(conn)
                        val list = store.list()
                        if (list != null) {
                            sendList(conn, list)
                            wipe(list)
                        }
                        if (conn.closed) return
                        if (conn.pairingId != 0L) finishPairing(conn.pairingId, conn.pairedSaved)
                        sendPending(conn)
                        sendCatchUp(conn)
                        notifyDevices()
                    }
                    3 -> {
                        val bytes = utf8(event.text)
                        if (gate != 0L && NativeSync.onRemote(gate, bytes)) {
                            dropImages()
                            try {
                                callbacks.onText(event.text)
                            } catch (_: Exception) {
                            }
                        }
                        wipe(bytes)
                        wipe(event.data)
                    }
                    4 -> {
                        val flags = store.merge(conn.peerId, event.data)
                        wipe(event.data)
                        if (flags < 0) {
                            dropConn(conn, true)
                            return
                        }
                        if (flags and 2 != 0) {
                            words?.forget(conn.peerId)
                            val copy = conns.toList()
                            for (other in copy) {
                                if (!other.closed) closeGracefully(other)
                            }
                            notifyDevices()
                            return
                        }
                        if (flags and 1 != 0) {
                            sendListToReady(conn)
                            notifyDevices()
                            dropGoneMembers()
                            connectNewMembers()
                        }
                    }
                    5 -> {
                        val storeWords = words
                        if (!syncWords || storeWords == null) {
                            wipe(event.data)
                        } else {
                            val received = storeWords.receive(conn.peerId, event.data)
                            wipe(event.data)
                            if (!received.valid) {
                                dropConn(conn, true)
                                return
                            }
                            val reply = received.reply
                            if (reply != null && reply.isNotEmpty()) {
                                handleOutput(conn, NativeSync.sendWords(conn.native, reply))
                                wipe(reply)
                                if (conn.closed) return
                            }
                            val acknowledgement = reply == null || reply.isEmpty()
                            if (acknowledgement || received.changed) sendPending(conn)
                            if (received.changed) sendPendingToReady(conn)
                        }
                    }
                    7 -> {  // 6 is a failure
                        if (imagesOn.get() && gate != 0L && NativeSync.onRemoteImage(gate, event.data)) {
                            dropImages()
                            try {
                                callbacks.onImage(event.data)
                            } catch (_: Exception) {
                            }
                        }
                    }
                    else -> {
                        wipe(event.data)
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
                    Os.setsockoptInt(it.fileDescriptor, OsConstants.IPPROTO_TCP, 18, UNANSWERED_MS)  // TCP_USER_TIMEOUT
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
            protocol: Int = PROTOCOL_IMAGES,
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
                    NativeSync.pair(selfId, selfName, selfIdentity, protocol)
                } else {
                    NativeSync.connect(
                        selfId,
                        selfName,
                        selfIdentity,
                        utf8(peerId),
                        store.keyKind(peerId),
                        lookup,
                        protocol,
                    )
                }
                if (native == 0L) {
                    closeQuietly(channel)
                    return false
                }
                val ops = if (connected) SelectionKey.OP_READ else SelectionKey.OP_CONNECT
                val key = channel.register(sel, ops)
                val conn = Conn(
                    channel, key, native, false, !connected, pairing, pairingId, peerId, address, port, protocol,
                )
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
                    val native = NativeSync.accept(selfId, selfName, selfIdentity, lookup, allow)
                    if (native == 0L) {
                        closeQuietly(channel)
                        continue
                    }
                    val remote = channel.remoteAddress as? InetSocketAddress
                    val address = remote?.address?.hostAddress ?: ""
                    val key = channel.register(sel, SelectionKey.OP_READ)
                    val conn = Conn(channel, key, native, true, false, false, 0, "", address, 0, PROTOCOL_IMAGES)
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
            if (flushSend(conn)) pumpImage(conn) else dropConn(conn, true)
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
            if (!isMember(peer.id) || hasReady(peer.id) || hasOutgoingAttempt(peer.id)) return
            if (fromDiscovery && self.id > peer.id) {
                peer.delayConnect = true
                peer.delayAt = now() + LARGER_ID_WAIT_MS
                peer.retryAt = 0
                return
            }
            peer.delayConnect = false
            peer.retryAt = 0
            var older = oldProtocol[peer.id]
            if (older != null && SystemClock.elapsedRealtime() - older.at >= OLD_PROTOCOL_MS) {
                oldProtocol.remove(peer.id)  // try the newest again
                older = null
            }
            val protocol = older?.protocol ?: PROTOCOL_IMAGES
            if (!beginConnect(sel, peer.address, peer.port, false, peer.id, 0, protocol)) scheduleRetry(peer.id)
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
                    pairingAddress = command.address
                    pairingPort = command.port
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
                    if (command.id == self.id) return
                    val peer = ensurePeer(command.id)
                    if (peer.address != command.address || peer.port != command.port) peer.backoff = 0
                    peer.address = command.address
                    peer.port = command.port
                    peer.retryAt = 0
                    if (isMember(command.id)) {
                        if (!hasReady(command.id)) tryConnectPeer(sel, peer, true)
                    } else {
                        rememberStranger(command.id)
                    }
                }
                Command.Network -> {
                    for (conn in conns.toList()) {
                        if (!conn.closed && !conn.incoming && !conn.ready && !conn.pairing) dropConn(conn, false)
                    }
                    for (peer in peers) {
                        peer.backoff = 0
                        tryConnectPeer(sel, peer, true)
                    }
                }
                is Command.Remove -> {
                    if (!store.remove(command.id)) return
                    words?.forget(command.id)
                    sendListToReady(null)
                    for (conn in conns) {
                        if (!conn.closed && conn.peerId == command.id) closeGracefully(conn)
                    }
                    findPeer(command.id)?.let {
                        it.retryAt = 0
                        it.delayConnect = false
                        it.backoff = 0
                    }
                    strangers.remove(command.id)
                    notifyDevices()
                }
                is Command.Leave -> {
                    for (member in store.members()) words?.forget(member.id)
                    val list = store.leave() ?: return
                    if (list.isNotEmpty()) {
                        for (conn in conns) {
                            if (conn.closed || !conn.ready || conn.native == 0L) continue
                            sendList(conn, list)
                        }
                    }
                    wipe(list)
                    val copy = conns.toList()
                    for (conn in copy) {
                        if (!conn.closed) closeGracefully(conn)
                    }
                    for (peer in peers) {
                        peer.retryAt = 0
                        peer.delayConnect = false
                        peer.backoff = 0
                    }
                    notifyDevices()
                }
                is Command.Local -> {
                    val bytes = utf8(command.text)
                    if (gate != 0L && NativeSync.onLocal(gate, bytes, command.sensitive, away())) {
                        dropImages()
                        for (conn in conns) {
                            if (conn.closed || !conn.ready || conn.native == 0L) continue
                            sendClip(conn, bytes)
                        }
                    }
                    wipe(bytes)
                }
                is Command.LocalImage -> {
                    if (imagesOn.get() && gate != 0L && NativeSync.onLocalImage(gate, command.image, away())) {
                        dropImages()
                        for (conn in conns) sendImage(conn)
                    }
                }
                Command.ImagesOff -> dropImages()
                Command.WordsChanged -> sendPendingToReady(null)
                is Command.SyncWords -> {
                    syncWords = command.enabled
                    if (syncWords) sendPendingToReady(null)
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
            strangers.clear()
            allowPairing = false
            allowPairingUntil = 0
            livePairing = 0
            livePairingEnded = false
            pairingBusy.set(false)
            wipe(selfIdentity)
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
        val data: ByteArray,
    )

    private class Output(val send: ByteArray, val events: List<Event>)

    private class Older(val protocol: Int, val at: Long)

    companion object {
        private const val PROTOCOL_IMAGES = 4
        private const val PROTOCOL_OLD = 2
        /**
         * Members that dropped a connection silently: the protocol before that one, with the time.
         * The newest is tried again later.
         */
        private val oldProtocol = java.util.concurrent.ConcurrentHashMap<String, Older>()
        private const val OLD_PROTOCOL_MS = 10 * 60 * 1000L
        private const val MAX_INCOMING = 16
        private const val MAX_INCOMING_NOT_READY = 4
        private const val MAX_PENDING = 2 * 1024 * 1024
        /** Of an image, queued before the socket takes more. */
        private const val IMAGE_AHEAD = 256 * 1024
        private const val MAX_STRANGERS = 64
        private const val CONNECT_HANDSHAKE_MS = 10000L
        private const val PAIR_HANDSHAKE_MS = 10000L
        private const val CODE_WAIT_MS = 120000L
        private const val ALLOW_PAIRING_MS = 120000L
        /**
         * An unanswered text ends the connection after [UNANSWERED_MS]. One sent within
         * [UNSURE_MS] of the end may not have arrived and is sent again. A proper
         * close proves nothing either: it can come from something in between.
         */
        private const val UNANSWERED_MS = 30000
        private const val UNSURE_MS = 60000L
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
                val payload = blob() ?: return null
                events.add(
                    Event(
                        kind,
                        String(text, Charsets.UTF_8),
                        String(peerId, Charsets.UTF_8),
                        String(peerName, Charsets.UTF_8),
                        payload,
                    ),
                )
            }
            return Output(send, events)
        }
    }
}
