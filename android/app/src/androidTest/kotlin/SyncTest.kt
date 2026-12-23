package io.github.ccjake.morekeyboard

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Intent
import android.graphics.Bitmap
import android.net.ConnectivityManager
import android.net.Network
import android.net.Uri
import android.os.ParcelFileDescriptor
import android.os.PersistableBundle
import android.os.SystemClock
import android.view.accessibility.AccessibilityNodeInfo
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.concurrent.thread
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith

/** Crypto, stored devices, connections, discovery and the sync screen. */
@RunWith(AndroidJUnit4::class)
class SyncTest {
    private val folder = File(InstrumentationRegistry.getInstrumentation().targetContext.cacheDir, "sync_test")
        .apply { deleteRecursively(); mkdirs() }
    private val sides = mutableListOf<Side>()

    private companion object {
        const val IDENTITY = 2  // mk::sync::KeyKind
    }

    @After
    fun clean() {
        sides.forEach { it.node.stop() }
        folder.deleteRecursively()
    }

    private fun hex(text: String) = text.chunked(2).map { it.toInt(16).toByte() }.toByteArray()

    private fun waitFor(what: String, ms: Long = 8000, done: () -> Boolean) {
        val end = SystemClock.uptimeMillis() + ms
        while (!done()) {
            assertTrue("timeout: $what", SystemClock.uptimeMillis() < end)
            SystemClock.sleep(5)
        }
    }

    private inner class Side(name: String) : SyncCallbacks {
        val store = DeviceStore(File(folder, name), "Gerät $name")
        val texts = CopyOnWriteArrayList<String>()
        val images = CopyOnWriteArrayList<ByteArray>()
        val codes = ConcurrentHashMap<Long, String>()
        val ended = CopyOnWriteArrayList<Pair<Long, Boolean>>()
        var stopOnText = false
        val words = UserWordStore(File(folder, "$name.words"), store.self.id)
        val node = SyncNode(store, this, words)
        val id get() = store.self.id

        init { sides += this }

        override fun onText(text: String) {
            texts += text
            if (stopOnText) node.stop() else node.localText(text, false)  // as the clipboard listener does
        }
        override fun onImage(image: ByteArray) { images += image }
        override fun onCode(pairing: Long, code: String, peer: SyncDevice) { codes[pairing] = code }
        override fun onPairingEnded(pairing: Long, success: Boolean) { ended += pairing to success }
        override fun onDevicesChanged() = Unit

        fun start() = apply { assertTrue(node.start("127.0.0.1", 0)) }
        fun found() = FoundDevice(store.self, "127.0.0.1", node.port)
        fun results(pairing: Long) = ended.filter { it.first == pairing }.map { it.second }
    }

    private fun pair(a: Side, b: Side, answerA: Boolean = true, answerB: Boolean = true) {
        a.codes.clear(); b.codes.clear()
        b.node.allowPairing(true)
        val pairing = a.node.pair("127.0.0.1", b.node.port)
        assertNotEquals(0L, pairing)
        assertEquals("one at a time", 0L, a.node.pair("127.0.0.1", b.node.port))
        waitFor("codes") { a.codes.isNotEmpty() && b.codes.isNotEmpty() }
        val other = b.codes.keys.first()
        assertEquals(a.codes[pairing], b.codes[other])
        assertTrue(a.codes[pairing]!!.matches(Regex("[0-9]{6}")))
        a.node.answer(pairing, answerA)
        b.node.answer(other, answerB)
        waitFor("end") { a.results(pairing).isNotEmpty() && b.results(other).isNotEmpty() }
        SystemClock.sleep(50)
        assertEquals(listOf(answerA && answerB), a.results(pairing))
        assertEquals(listOf(answerA && answerB), b.results(other))
    }

    private fun waitConnected(a: Side, b: Side) =
        waitFor("connection") { b.id in a.node.connected() && a.id in b.node.connected() }

    @Test
    fun crypto() {
        assertArrayEquals(
            hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"),
            SyncCrypto.sha256("abc".toByteArray()),
        )
        assertArrayEquals(  // RFC 4231, case 2
            hex("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"),
            SyncCrypto.hmacSha256("Jefe".toByteArray(), "what do ya want for nothing?".toByteArray()),
        )
        assertArrayEquals(
            hex("b613679a0814d9ec772f95d778c35fc5ff1697c493715653c6c712144292c5ad"),
            SyncCrypto.hmacSha256(ByteArray(0), ByteArray(0)),
        )
        val key = ByteArray(32)
        val nonce = ByteArray(12)
        // GCM specification, test cases 13 and 14
        assertArrayEquals(hex("530f8afbc74536b9a963b4f1c4cb738b"), SyncCrypto.seal(key, nonce, ByteArray(0), ByteArray(0)))
        val sealed = SyncCrypto.seal(key, nonce, ByteArray(0), ByteArray(16))!!
        assertArrayEquals(hex("cea7403d4d606b6e074ec5d3baf39d18d0d1c8a799996bf0265b98b5d48ab919"), sealed)
        assertArrayEquals(ByteArray(16), SyncCrypto.open(key, nonce, ByteArray(0), sealed))
        assertNull(SyncCrypto.open(key, nonce, ByteArray(1), sealed))
        assertNull(SyncCrypto.open(key, nonce, ByteArray(0), sealed.also { it[3]++ }))
        assertNull(SyncCrypto.open(key, nonce, ByteArray(0), ByteArray(5)))

        val (privateA, publicA) = SyncCrypto.generateKeyPair()!!
        val (privateB, publicB) = SyncCrypto.generateKeyPair()!!
        assertEquals(65, publicA.size)
        assertNotNull(SyncCrypto.agree(privateA, publicB))
        assertArrayEquals(SyncCrypto.agree(privateA, publicB), SyncCrypto.agree(privateB, publicA))
        assertNull(SyncCrypto.agree(privateA, publicB.copyOf().also { it[64] = (it[64] + 1).toByte() }))
        assertNull(SyncCrypto.agree(privateA, byteArrayOf(4) + ByteArray(64)))
        assertNull(SyncCrypto.agree(privateA, ByteArray(0)))
    }

    @Test
    fun store() {
        val file = File(folder, "store")
        val peerStore = DeviceStore(File(folder, "peer"), "Händy")
        val peer = peerStore.self
        val store = DeviceStore(file, "手".repeat(40))
        assertTrue(store.ok)
        assertTrue(store.self.id.matches(Regex("[0-9a-f]{32}")))
        assertEquals("手".repeat(21), store.self.name)  // 64 bytes at most
        assertEquals(65, store.identity.size)
        assertTrue(store.members().isEmpty())
        assertNull(store.key(peer.id, IDENTITY))
        assertFalse(store.joined(SyncDevice("x", "x"), peerStore.identity))
        assertFalse(store.joined(peer, ByteArray(64)))
        assertFalse(store.joined(store.self, store.identity))
        assertTrue(store.joined(peer, peerStore.identity))
        assertTrue(peerStore.joined(store.self, store.identity))
        val key = store.key(peer.id, IDENTITY)!!
        assertEquals(32, key.size)
        assertArrayEquals(key, peerStore.key(store.self.id, IDENTITY))
        assertEquals(IDENTITY, store.keyKind(peer.id))
        assertNull(store.key(peer.id, 0))

        val again = DeviceStore(file, "other")
        assertEquals(store.self, again.self)
        assertArrayEquals(store.identity, again.identity)
        assertEquals(listOf(peer), again.members())
        assertTrue(again.isMember(peer.id))
        assertArrayEquals(key, again.key(peer.id, IDENTITY))
        assertFalse(String(file.readBytes(), Charsets.ISO_8859_1).contains(peer.id))

        val third = DeviceStore(File(folder, "third"), "Drittes")
        assertTrue(peerStore.joined(third.self, third.identity))
        assertEquals(1, again.merge(peer.id, peerStore.list()!!))
        assertEquals(0, again.merge(peer.id, peerStore.list()!!))
        assertEquals(-1, again.merge(peer.id, ByteArray(3)))
        assertEquals(-1, again.merge("f".repeat(32), peerStore.list()!!))
        assertEquals(setOf(peer, third.self), again.members().toSet())
        assertArrayEquals(peerStore.list(), again.list())
        assertTrue(again.remove(third.self.id))
        assertFalse(again.remove(third.self.id))
        assertEquals(1, peerStore.merge(again.self.id, again.list()!!))
        assertFalse(peerStore.isMember(third.self.id))
        val farewell = again.leave()!!
        assertTrue(DeviceStore(file, "other").members().isEmpty())
        assertEquals(1, peerStore.merge(again.self.id, farewell))
        assertTrue(peerStore.members().isEmpty())

        for (bad in listOf(file.readBytes().also { it[it.size / 2]++ }, file.readBytes().copyOf(20), ByteArray(0))) {
            file.writeBytes(bad)
            val damaged = DeviceStore(file, "new")
            assertFalse(damaged.ok)
            assertFalse(damaged.joined(peer, peerStore.identity))
            assertArrayEquals(bad, file.readBytes())
        }
    }

    /** A state from before there were groups. The same data as in the C++ tests. */
    @Test
    fun olderState() {
        fun name(text: String) = text.toByteArray().let { byteArrayOf(it.size.toByte(), 0) + it }
        val key = ByteArray(32) { 12 }
        val old = byteArrayOf(32) + "a".repeat(32).toByteArray() + name("Alt") + byteArrayOf(1, 32) +
            "b".repeat(32).toByteArray() + name("Händy") + byteArrayOf(32) + key
        val state = NativeGroup.load(old)!!
        val id = "b".repeat(32).toByteArray()
        assertEquals(0, NativeGroup.keyKind(state, id))
        assertArrayEquals(key, NativeGroup.key(state, id, 0))
        assertNull(NativeGroup.key(state, id, IDENTITY))
        assertArrayEquals(state, NativeGroup.load(state))
        assertNull(NativeGroup.load(old.copyOf(old.size - 1)))
        assertNull(NativeGroup.load(ByteArray(0)))
    }

    /** Two devices paired before there were groups find each other after the update. */
    @Test
    fun update() {
        DeviceStore(File(folder, "x"), "creates the key of the store")
        val secret = java.security.KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
            .getKey("mk-device-store", null)
        fun old(name: String, self: Char, peer: Char) {
            fun device(id: Char) = byteArrayOf(32) + "$id".repeat(32).toByteArray() + byteArrayOf(3, 0) + "Alt".toByteArray()
            val plain = device(self) + byteArrayOf(1) + device(peer) + byteArrayOf(32) + ByteArray(32) { 7 }
            val cipher = javax.crypto.Cipher.getInstance("AES/GCM/NoPadding")
            cipher.init(javax.crypto.Cipher.ENCRYPT_MODE, secret)
            val blob = cipher.iv + cipher.doFinal(plain)
            File(folder, name).writeBytes("MKDS".toByteArray() + byteArrayOf(1, 0, 0, 0, blob.size.toByte(), 0, 0, 0) + blob)
        }
        old("a", 'a', 'b')
        old("b", 'b', 'a')
        val a = Side("a").start()
        val b = Side("b").start()
        assertEquals("a".repeat(32), a.id)
        assertEquals(listOf(b.store.self), a.store.members())
        assertEquals(0, a.store.keyKind(b.id))
        a.node.deviceFound(b.found())
        waitConnected(a, b)
        waitFor("same list") { a.store.list().contentEquals(b.store.list()) }
        waitFor("old keys are given up") { a.store.key(b.id, 0) == null && b.store.key(a.id, 0) == null }
        assertEquals(IDENTITY, a.store.keyKind(b.id))
        a.node.localText("nach dem Update", false)
        waitFor("text") { b.texts.toList() == listOf("nach dem Update") }
        assertArrayEquals(a.store.list(), DeviceStore(File(folder, "a"), "x").list())
    }

    @Test
    fun pairingAndTexts() {
        val a = Side("a").start()
        val b = Side("b").start()
        val refused = a.node.pair("127.0.0.1", b.node.port)
        waitFor("refusal") { a.results(refused) == listOf(false) }
        assertTrue("pairing is off by default", b.codes.isEmpty())
        pair(a, b, answerB = false)
        assertTrue(a.node.connected().isEmpty() && b.node.connected().isEmpty())
        pair(a, b)
        waitConnected(a, b)
        a.node.localText("Grüße 你好 😀", false)
        waitFor("text") { b.texts == listOf("Grüße 你好 😀") }
        b.node.localText("zurück", false)
        waitFor("text back") { a.texts == listOf("zurück") }
        val big = "x".repeat(256 * 1024)
        a.node.localText(big, false)
        waitFor("largest text") { b.texts.lastOrNull() == big }
        a.node.localText("geheim", true)
        a.node.localText(big + "x", false)
        SystemClock.sleep(300)
        assertEquals("no echo, nothing sensitive, nothing too long", 2, b.texts.size)
        assertEquals(1, a.texts.size)

        // A third device joins at b only.
        val d = Side("d").start()
        a.node.deviceFound(d.found())
        d.node.deviceFound(a.found())
        pair(d, b)
        waitConnected(d, b)
        waitConnected(a, d)
        assertArrayEquals(a.store.list(), d.store.list())
        assertArrayEquals(a.store.list(), b.store.list())
        val all = listOf(a, b, d)
        for (from in all) {
            all.forEach { it.texts.clear() }
            val text = "von ${from.id}"
            from.node.localText(text, false)
            waitFor("one copy reaches all") { all.all { it === from || it.texts.toList() == listOf(text) } }
            SystemClock.sleep(150)
            assertEquals("and only once", 2, all.sumOf { it.texts.size })
        }

        b.node.remove(a.id)
        waitFor("removed") { a.store.members().isEmpty() && !d.store.isMember(a.id) && !b.store.isMember(a.id) }
        waitFor("closed") { a.node.connected().isEmpty() && b.node.connected() == setOf(d.id) }
        a.node.deviceFound(b.found())
        SystemClock.sleep(600)
        assertTrue(a.node.connected().isEmpty())
        pair(a, d)
        waitConnected(a, b)
        d.node.leave()
        waitFor("left") { d.store.members().isEmpty() && !a.store.isMember(d.id) && !b.store.isMember(d.id) }
        waitFor("the others stay") { a.node.connected() == setOf(b.id) && d.node.connected().isEmpty() }
    }

    @Test
    fun learnedWords() {
        val a = Side("a").start()
        val b = Side("b").start()
        pair(a, b)
        waitConnected(a, b)
        val tangping = WordKey(WordKey.CHINESE, "tang ping", "躺平")
        assertTrue(a.words.learn(listOf(tangping)))
        a.node.wordsChanged()
        waitFor("word reaches b") { "躺平" in b.words.liveTexts() }
        assertTrue(b.words.remove(tangping))
        b.node.wordsChanged()
        waitFor("removal reaches a") { "躺平" !in a.words.liveTexts() && a.words.removed(tangping) }

        // Kept in the file, and a third device gets everything from b when it joins.
        val again = UserWordStore(File(folder, "a.words"), a.store.self.id)
        assertTrue(again.removed(tangping))
        a.words.learn(listOf(WordKey(WordKey.GERMAN, "kaffeeklatsch", "Kaffeeklatsch")))
        a.node.wordsChanged()
        waitFor("second word") { "Kaffeeklatsch" in b.words.liveTexts() }
        val d = Side("d").start()
        pair(d, b)
        waitConnected(d, b)
        waitFor("new member gets the words") { "Kaffeeklatsch" in d.words.liveTexts() && d.words.removed(tangping) }

        // Switched off: nothing goes out, and nothing comes in.
        a.node.syncWords(false)
        a.words.learn(listOf(WordKey(WordKey.GERMAN, "privatwort", "Privatwort")))
        a.node.wordsChanged()
        b.words.learn(listOf(WordKey(WordKey.GERMAN, "vonb", "VonB")))
        b.node.wordsChanged()
        SystemClock.sleep(800)
        assertTrue("Privatwort" !in b.words.liveTexts() && "VonB" !in a.words.liveTexts())
        a.node.syncWords(true)
        waitFor("on again") { "Privatwort" in b.words.liveTexts() && "VonB" in a.words.liveTexts() }
    }

    /** Not a real one: only the first bytes count on the way. */
    private fun picture(size: Int, seed: Int) = java.util.Random(seed.toLong()).let { random ->
        ByteArray(size).also {
            random.nextBytes(it)
            hex("89504e470d0a1a0a").copyInto(it)
        }
    }

    @Test
    fun images() {
        val a = Side("a").start()
        val b = Side("b").start()
        pair(a, b)
        waitConnected(a, b)
        val big = picture(ClipImages.MAX_BYTES, 1)
        val begin = SystemClock.elapsedRealtime()
        a.node.localImage(big)
        waitFor("largest image", 30000) { b.images.size == 1 }
        android.util.Log.i("SyncTest", "10 MB in ${SystemClock.elapsedRealtime() - begin} ms")
        assertArrayEquals(big, b.images[0])
        b.node.localImage(picture(500, 2))
        waitFor("image back") { a.images.size == 1 }
        a.node.localImage(picture(500, 2))  // as if the clipboard reported it
        a.node.localImage(ByteArray(100))
        a.node.localImage(picture(ClipImages.MAX_BYTES + 1, 3))
        SystemClock.sleep(300)
        assertEquals("no echo, nothing unusable", 1, b.images.size)
        a.node.localImage(big)
        a.node.localText("neuer", false)
        waitFor("a text right after an image") { b.texts.lastOrNull() == "neuer" }
        a.node.localText("zuletzt", false)
        waitFor("and one more") { b.texts.lastOrNull() == "zuletzt" }

        a.node.syncImages(false)
        val before = b.images.size
        a.node.localImage(picture(600, 4))
        b.node.localImage(picture(600, 5))
        SystemClock.sleep(300)
        assertEquals("switched off", listOf(1, before), listOf(a.images.size, b.images.size))
        a.node.syncImages(true)

        b.node.stop()
        waitFor("loss") { a.node.connected().isEmpty() }
        a.node.localImage(picture(700_000, 6))
        b.start()
        a.node.deviceFound(b.found())
        b.node.deviceFound(a.found())
        waitFor("a missed image arrives later") { b.images.lastOrNull().contentEquals(picture(700_000, 6)) }
    }

    @Test
    fun wordStore() {
        val file = File(folder, "w")
        val id = "e".repeat(32)
        val w = UserWordStore(file, id)
        assertTrue(w.liveTexts().isEmpty())
        val key = WordKey(WordKey.CHINESE, "tang ping", "躺平")
        assertTrue(w.learn(listOf(key, key)))
        assertFalse("raw is refused", w.learn(listOf(WordKey(3, "x", "x"))))
        assertEquals(listOf("躺平"), UserWordStore(file, id).liveTexts())
        assertTrue(w.remove(key))
        assertFalse(w.remove(key))
        assertTrue(UserWordStore(file, id).removed(key))
        file.writeBytes(byteArrayOf(1, 2, 3))
        val damaged = UserWordStore(file, id)
        assertTrue("a damaged file starts empty", damaged.liveTexts().isEmpty())
        assertTrue("and is kept aside", File(folder, "w.damaged").exists())
    }

    @Test
    fun reconnects() {
        val a = Side("a").start()
        val b = Side("b").start()
        pair(a, b)
        waitConnected(a, b)
        b.node.stop()
        b.node.stop()
        assertTrue(b.node.connected().isEmpty())
        waitFor("loss") { a.node.connected().isEmpty() }
        b.start()
        a.node.deviceFound(b.found())
        b.node.deviceFound(a.found())
        waitConnected(a, b)
        SystemClock.sleep(3500)  // the delayed attempt of the larger id
        waitConnected(a, b)
        a.node.localText("wieder da", false)
        waitFor("text") { b.texts.lastOrNull() == "wieder da" }
        SystemClock.sleep(100)
        assertEquals(1, b.texts.size)

        b.stopOnText = true
        a.node.localText("stopp", false)
        waitFor("stop inside a callback") { a.node.connected().isEmpty() }
        b.node.stop()
    }

    @Test
    fun catchUp() {
        val a = Side("a").start()
        val b = Side("b").start()
        pair(a, b)
        waitConnected(a, b)
        a.node.localText("vorher", false)
        waitFor("text") { b.texts.toList() == listOf("vorher") }

        fun away(copy: () -> Unit) {
            b.node.stop()
            waitFor("loss") { a.node.connected().isEmpty() }
            copy()
            b.start()
            a.node.deviceFound(b.found())
            b.node.deviceFound(a.found())
            waitConnected(a, b)
            SystemClock.sleep(3500)  // the delayed attempt of the larger id
            waitConnected(a, b)
        }

        away { a.node.localText("verpasst", false) }
        waitFor("the missed copy arrives") { b.texts.lastOrNull() == "verpasst" }
        SystemClock.sleep(200)
        assertEquals("once", listOf("vorher", "verpasst"), b.texts.toList())
        assertTrue("nothing comes back", a.texts.isEmpty())

        // Sent less than a minute before the loss: it goes out again, for it may not have arrived.
        // b took it because its node is a new one; a node that kept running ignores it.
        away { }
        waitFor("the unsure copy") { b.texts.size == 3 }
        assertEquals("verpasst", b.texts.last())

        away { a.node.localText("geheim", true) }
        SystemClock.sleep(300)
        assertEquals("nothing sensitive", 3, b.texts.size)
        b.node.stop()
    }

    /** With mk_sync_peer on the computer of the virtual phone. A script copies there when wlan_off appears. */
    @Test
    fun wlanOffAndOn() {
        val port = InstrumentationRegistry.getArguments().getString("wlanPeerPort")?.toInt() ?: 0
        assumeTrue("no peer", port != 0)
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        fun shell(command: String) =
            ParcelFileDescriptor.AutoCloseInputStream(instrumentation.uiAutomation.executeShellCommand(command))
                .use { it.readBytes() }
        val a = Side("a")
        assertTrue(a.node.start("0.0.0.0", 0))
        val manager = instrumentation.targetContext.getSystemService(ConnectivityManager::class.java)
        val callback = object : ConnectivityManager.NetworkCallback() {
            override fun onAvailable(network: Network) = a.node.networkChanged()
        }
        manager.registerDefaultNetworkCallback(callback)
        try {
            shell("svc data disable")
            SystemClock.sleep(3000)
            val pairing = a.node.pair("10.0.2.2", port)
            waitFor("code") { a.codes.containsKey(pairing) }
            a.node.answer(pairing, true)
            waitFor("connection") { a.node.connected().size == 1 }
            shell("svc wifi disable")
            waitFor("loss") { a.node.connected().isEmpty() }
            SystemClock.sleep(500)
            a.texts.clear()
            File(folder.parentFile, "wlan_off").writeText("")  // the script copies on the other side now
            SystemClock.sleep(6000)
            assertTrue("nothing arrives without a network", a.texts.isEmpty())
            shell("svc wifi enable")
            waitFor("the copy made meanwhile", 40000) { a.texts.isNotEmpty() }
            SystemClock.sleep(500)
            assertEquals(listOf("offline kopiert"), a.texts.toList())
        } finally {
            manager.unregisterNetworkCallback(callback)
            shell("svc wifi enable")
            shell("svc data enable")
            File(folder.parentFile, "wlan_off").delete()
        }
    }

    /** The network goes dead and nobody is told: the copy sent then is sent again later. */
    @Test
    fun copyIntoADeadNetwork() {
        val a = Side("a").start()
        val b = Side("b").start()
        pair(a, b)
        waitConnected(a, b)
        b.node.stop()
        waitFor("loss") { a.node.connected().isEmpty() }
        b.start()
        val dead = AtomicBoolean(false)
        ServerSocket(0, 1, InetAddress.getByName("127.0.0.1")).use { server ->
            val ends = CopyOnWriteArrayList<Socket>()
            fun pump(from: Socket, to: Socket) = thread {
                runCatching {
                    val buffer = ByteArray(4096)
                    while (true) {
                        val n = from.getInputStream().read(buffer)
                        if (n < 0) break
                        if (dead.get()) continue
                        to.getOutputStream().write(buffer, 0, n)
                    }
                }
            }
            thread {
                runCatching {
                    val one = server.accept()
                    val two = Socket("127.0.0.1", b.node.port)
                    ends += listOf(one, two)
                    pump(one, two)
                    pump(two, one)
                }
            }
            a.node.deviceFound(FoundDevice(b.store.self, "127.0.0.1", server.localPort))
            waitConnected(a, b)
            SystemClock.sleep(200)
            dead.set(true)
            a.node.localText("ins Leere", false)
            SystemClock.sleep(300)
            assertTrue("a believes b is still there", b.id in a.node.connected() && b.texts.isEmpty())
            ends[1].close()  // only b notices
            waitFor("b alone") { b.node.connected().isEmpty() }
            b.node.deviceFound(a.found())
            b.node.networkChanged()
            waitFor("the lost copy") { b.texts.toList() == listOf("ins Leere") }
            SystemClock.sleep(200)
            assertEquals("only once", 1, b.texts.size)
            ends.forEach { it.close() }
        }
    }

    @Test
    fun strangersAndStop() {
        val a = Side("a").start()
        val b = Side("b").start()
        pair(a, b)
        waitConnected(a, b)
        val raw = (0 until 30).mapNotNull { i ->
            runCatching {
                Socket("127.0.0.1", b.node.port).also { if (i % 2 == 1) it.getOutputStream().write(ByteArray(50) { 0x7F }) }
            }.getOrNull()
        }
        a.node.localText("trotzdem", false)
        waitFor("text beside strangers") { b.texts.lastOrNull() == "trotzdem" }
        raw.forEach(Socket::close)

        val d = Side("d").start()
        b.codes.clear()
        waitFor("a free place") {
            b.node.allowPairing(true)
            val pairing = d.node.pair("127.0.0.1", b.node.port)
            waitFor("code or end") { d.codes.containsKey(pairing) || d.results(pairing).isNotEmpty() }
            // b shows its code a moment later than d.
            waitFor("code or end") { b.codes.isNotEmpty() || d.results(pairing).isNotEmpty() }
            d.results(pairing).isEmpty()
        }
        val open = d.codes.keys.first()
        d.node.stop()
        assertEquals(listOf(false), d.results(open))
        waitFor("the other side notices") { b.results(b.codes.keys.first()) == listOf(false) }
        assertEquals(0, d.node.port)
        assertEquals(0L, d.node.pair("127.0.0.1", b.node.port))
        assertFalse(Side("e").node.start("127.0.0.1", b.node.port))
    }

    @Test
    fun pairingEndsOnceAlsoOnStop() {
        val a = Side("a").start()
        val b = Side("b").start()
        repeat(40) { round ->
            val refused = a.node.pair("127.0.0.1", b.node.port)
            waitFor("refusal") { a.results(refused) == listOf(false) }
            val pairing = a.node.pair("127.0.0.1", b.node.port)
            if (round % 2 == 1) Thread.yield()
            a.node.stop()
            assertNotEquals(0L, pairing)
            assertEquals(listOf(false), a.results(pairing))
            a.start()
        }
    }

    @Test
    fun idleNodeSleeps() {
        val a = Side("a").start()
        val b = Side("b").start()
        pair(a, b)
        waitConnected(a, b)
        a.node.allowPairing(false)
        b.node.allowPairing(false)
        SystemClock.sleep(300)
        fun switches() = File("/proc/self/task").listFiles()!!
            .filter { File(it, "comm").readText().trim() == "sync-node" }
            .sumOf { task ->
                File(task, "status").readLines().first { it.startsWith("voluntary_ctxt") }
                    .substringAfter(':').trim().toInt()
            }
        val before = switches()
        assertTrue(before > 0)
        SystemClock.sleep(3000)
        assertTrue("woke up ${switches() - before} times", switches() - before <= 4)
    }

    @Test
    fun discovery() {
        val parsed = Discovery.parse("a".repeat(32), "Händy\n", "192.168.1.5", 80)!!
        assertEquals(FoundDevice(SyncDevice("a".repeat(32), "Händy"), "192.168.1.5", 80), parsed)
        for (address in listOf("8.8.8.8", "127.0.0.1", "0.0.0.0", "172.32.0.1", "1.2.3", "::1", "host"))
            assertNull(address, Discovery.parse("a".repeat(32), "x", address, 80))
        assertNull(Discovery.parse("A".repeat(32), "x", "10.0.0.1", 80))
        assertNull(Discovery.parse("a".repeat(32), "x", "10.0.0.1", 0))

        val context = InstrumentationRegistry.getInstrumentation().targetContext
        fun device(name: String) = SyncDevice(SyncCrypto.random(16)!!.joinToString("") { "%02x".format(it) }, name)
        val one = device("Gerät 1")
        val two = device("手机")
        val seenByOne = CopyOnWriteArrayList<FoundDevice>()
        val seenByTwo = CopyOnWriteArrayList<FoundDevice>()
        val first = Discovery(context) { seenByOne += it }
        val second = Discovery(context) { seenByTwo += it }
        try {
            assertTrue(first.start(one, 40001))
            assertTrue(second.start(two, 40002))
            waitFor("both found", 20000) {
                seenByOne.any { it.device == two && it.port == 40002 } &&
                    seenByTwo.any { it.device == one && it.port == 40001 }
            }
            assertTrue(seenByOne.none { it.device.id == one.id })
            seenByOne.clear()
            first.refresh()
            waitFor("found again", 20000) { seenByOne.any { it.device == two } }
        } finally {
            first.stop()
            second.stop()
        }
        seenByOne.clear()
        first.stop()
        SystemClock.sleep(300)
        assertTrue(seenByOne.isEmpty())
    }

    /** The whole app against a node: switch, pairing in the dialog, clipboard in both directions. */
    @Test
    fun appAndClipboard() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        fun <T> main(block: () -> T): T {
            var result: Result<T>? = null
            instrumentation.runOnMainSync { result = runCatching(block) }
            return result!!.getOrThrow()
        }
        main { ClipboardSync.start(context) }
        assumeTrue("sync is in use on this device", !main { ClipboardSync.enabled })
        val peer = Side("peer").start()
        val intent = Intent(context, SyncActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        val activity = instrumentation.startActivitySync(intent)
        val clipboard = context.getSystemService(ClipboardManager::class.java)
        fun clip() = main { clipboard.primaryClip?.getItemAt(0)?.text?.toString() }
        try {
            waitFor("focus") { activity.hasWindowFocus() }
            main { ClipboardSync.enabled = true }
            assertTrue(main { ClipboardSync.running })
            peer.node.allowPairing(true)
            assertNotEquals(0L, main { ClipboardSync.pair(peer.found()) })
            waitFor("codes") { peer.codes.isNotEmpty() && main { ClipboardSync.pairingState } != null }
            assertEquals(peer.codes.values.first(), main { ClipboardSync.pairingState!!.code })
            waitFor("dialog") { !activity.hasWindowFocus() }
            File(context.cacheDir, "sync_dialog.png").outputStream().use {
                SystemClock.sleep(600)
                instrumentation.uiAutomation.takeScreenshot().compress(Bitmap.CompressFormat.PNG, 100, it)
            }
            peer.node.answer(peer.codes.keys.first(), true)
            val same = instrumentation.uiAutomation.rootInActiveWindow
                .findAccessibilityNodeInfosByText(context.getString(R.string.sync_pair_same)).single { it.isClickable }
            assertTrue(same.performAction(AccessibilityNodeInfo.ACTION_CLICK))
            waitFor("paired and connected") { main { ClipboardSync.members() }.any { it.device.id == peer.id && it.connected } }
            waitFor("dialog closed") { activity.hasWindowFocus() }

            main { clipboard.setPrimaryClip(ClipData.newPlainText("", "vom Handy 你好")) }
            waitFor("text at the peer") { peer.texts.lastOrNull() == "vom Handy 你好" }
            peer.node.localText("vom PC 再见", false)
            waitFor("text on the clipboard") { clip() == "vom PC 再见" }
            val secret = ClipData.newPlainText("", "geheim")
            secret.description.extras = PersistableBundle().apply { putBoolean("android.content.extra.IS_SENSITIVE", true) }
            main { clipboard.setPrimaryClip(secret) }
            main { clipboard.setPrimaryClip(ClipData.newRawUri("", Uri.parse("content://x/y"))) }
            SystemClock.sleep(400)
            assertEquals("no echo, nothing sensitive", listOf("vom Handy 你好"), peer.texts.toList())

            // Reported twice, the second time when an answer is already on its way.
            repeat(30) { round ->
                main {
                    clipboard.setPrimaryClip(ClipData.newPlainText("", "hin $round"))
                    clipboard.setPrimaryClip(ClipData.newPlainText("", "hin $round"))
                }
                waitFor("text at the peer") { peer.texts.lastOrNull() == "hin $round" }
                peer.node.localText("her $round", false)
                waitFor("answer") { clip() == "her $round" }
            }
            SystemClock.sleep(300)
            assertEquals(listOf("vom Handy 你好") + (0 until 30).map { "hin $it" }, peer.texts.toList())
            File(context.cacheDir, "sync_page.png").outputStream().use {
                instrumentation.uiAutomation.takeScreenshot().compress(Bitmap.CompressFormat.PNG, 100, it)
            }

            // Images: a file of an app goes out, and one from the PC can be opened through its address.
            fun bitmap(color: Int) = Bitmap.createBitmap(40, 30, Bitmap.Config.ARGB_8888).apply { eraseColor(color) }
            fun encoded(format: Bitmap.CompressFormat, color: Int) =
                java.io.ByteArrayOutputStream().also { bitmap(color).compress(format, 100, it) }.toByteArray()
            fun insert(type: String, data: ByteArray): Uri {
                val values = android.content.ContentValues().apply {
                    put(android.provider.MediaStore.MediaColumns.DISPLAY_NAME, "mk_test_${SystemClock.elapsedRealtimeNanos()}")
                    put(android.provider.MediaStore.MediaColumns.MIME_TYPE, type)
                }
                val uri = context.contentResolver
                    .insert(android.provider.MediaStore.Images.Media.EXTERNAL_CONTENT_URI, values)!!
                context.contentResolver.openOutputStream(uri)!!.use { it.write(data) }
                return uri
            }
            val inserted = mutableListOf<Uri>()
            try {
                val png = encoded(Bitmap.CompressFormat.PNG, 0x7F00FF00)
                inserted += insert("image/png", png)
                main { clipboard.setPrimaryClip(ClipData.newUri(context.contentResolver, "", inserted.last())) }
                waitFor("image at the peer") { peer.images.size == 1 }
                assertArrayEquals("a PNG stays as it is", png, peer.images[0])
                @Suppress("DEPRECATION")
                inserted += insert("image/webp", encoded(Bitmap.CompressFormat.WEBP, 0xFF0000FF.toInt()))
                main { clipboard.setPrimaryClip(ClipData.newUri(context.contentResolver, "", inserted.last())) }
                waitFor("converted image at the peer") { peer.images.size == 2 }
                assertNotNull(ClipImages.type(peer.images[1]))

                // As messengers do it: a description first, then the image.
                fun mixed(text: String, uri: Uri) = ClipData("", arrayOf("text/plain", "image/png"), ClipData.Item(text))
                    .apply { addItem(ClipData.Item(uri)) }
                val texts = peer.texts.size
                main { clipboard.setPrimaryClip(mixed("[Bild] a.png", inserted[0])) }
                waitFor("image next to a text") { peer.images.size == 3 }
                assertArrayEquals(png, peer.images[2])
                assertEquals("only the image", texts, peer.texts.size)
                inserted += insert("image/png", ByteArray(100))
                main { clipboard.setPrimaryClip(mixed("nur Text", inserted.last())) }
                waitFor("the text, as the image is unusable") { peer.texts.lastOrNull() == "nur Text" }
                assertEquals(3, peer.images.size)
            } finally {
                inserted.forEach { context.contentResolver.delete(it, null, null) }
            }
            for (format in listOf(Bitmap.CompressFormat.PNG, Bitmap.CompressFormat.JPEG)) {
                val image = encoded(format, 0xFFFF0000.toInt())
                peer.node.localImage(image)
                val type = ClipImages.type(image)!!
                waitFor("image on the clipboard") {
                    main { clipboard.primaryClipDescription?.let { it.hasMimeType(type) && it.mimeTypeCount == 1 } } == true
                }
                val uri = main { clipboard.primaryClip!!.getItemAt(0).uri }
                assertEquals(type, context.contentResolver.getType(uri))
                assertArrayEquals(image, context.contentResolver.openInputStream(uri)!!.use { it.readBytes() })
            }
            SystemClock.sleep(300)
            assertEquals("no echo", 3, peer.images.size)

            main { ClipboardSync.enabled = false }
            waitFor("off") { peer.node.connected().isEmpty() }
            main { clipboard.setPrimaryClip(ClipData.newPlainText("", "aus")) }
            SystemClock.sleep(300)
            assertEquals("nur Text", peer.texts.last())
            assertNull("no message after switching off", main { ClipboardSync.pairingResult })
        } finally {
            main {
                ClipboardSync.remove(peer.id)
                ClipboardSync.enabled = false
                activity.finish()
            }
        }
    }

    /**
     * With the Windows program mk_sync_peer, reached through "adb reverse":
     * `am instrument -e peerPort <port>`. It accepts every pairing and answers texts.
     */
    @Test
    fun windowsPeer() {
        val port = InstrumentationRegistry.getArguments().getString("peerPort")?.toInt() ?: 0
        assumeTrue("no peer", port != 0)
        val a = Side("a").start()
        val pairing = a.node.pair("127.0.0.1", port)
        waitFor("code") { a.codes.containsKey(pairing) }
        a.node.answer(pairing, true)
        waitFor("end") { a.results(pairing) == listOf(true) }
        waitFor("connection") { a.node.connected().size == 1 }
        val peer = a.store.members().single()
        for (text in listOf("Grüße 你好 😀", "x".repeat(200_000))) {
            a.node.localText(text, false)
            waitFor("answer") { a.texts.lastOrNull() == "Windows: $text" }
        }
        // Images both ways: it answers with one byte more.
        for (size in listOf(300_000, 2_000_000, 5_000_000, ClipImages.MAX_BYTES - 1)) {
            val image = picture(size, size)
            val begin = SystemClock.elapsedRealtime()
            a.node.localImage(image)
            waitFor("image from Windows", 60000) { a.images.lastOrNull()?.size == size + 1 }
            android.util.Log.i("SyncTest", "$size bytes there and back in ${SystemClock.elapsedRealtime() - begin} ms")
            assertArrayEquals(image + 0, a.images.last())
        }
        // Again, now with the stored key.
        a.node.stop()
        a.start()
        a.node.deviceFound(FoundDevice(peer, "127.0.0.1", port))
        waitFor("connection with the stored key") { peer.id in a.node.connected() }
        a.node.localText("noch einmal", false)
        waitFor("answer") { a.texts.lastOrNull() == "Windows: noch einmal" }
        // Learned words both ways with protocol 3.
        waitFor("word from Windows") { "Windowswort" in a.words.liveTexts() }
        a.words.learn(listOf(WordKey(WordKey.CHINESE, "tang ping", "躺平")))
        a.node.wordsChanged()
        waitFor("Windows answers the word") { "Zurück" in a.words.liveTexts() }
    }
}
