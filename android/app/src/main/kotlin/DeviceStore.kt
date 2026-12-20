package io.github.ccjake.morekeyboard

import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.AtomicFile
import java.io.File
import java.security.KeyStore
import java.security.SecureRandom
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/** This device and its group, encrypted with a keystore key. */
class DeviceStore(file: File, deviceName: String) {
    val ok: Boolean
    val self: SyncDevice
    val identity: ByteArray

    private val file = file
    private val lock = Any()
    private var state = ByteArray(0)
    private var members = emptyList<SyncDevice>()

    init {
        var loadedOk = false
        var loadedSelf = SyncDevice("", "")
        var loadedIdentity = ByteArray(0)
        try {
            val raw = readFile()
            if (raw == null) {
                loadedOk = false
            } else if (raw.isEmpty() && missing()) {
                val created = createIdentity(deviceName)
                val made = if (created != null) {
                    NativeGroup.create(utf8(created.id), utf8(created.name))
                } else {
                    null
                }
                if (created != null && made != null && save(made) && take(made)) {
                    loadedSelf = selfFrom(made) ?: created
                    loadedIdentity = identityFrom(made)
                    loadedOk = loadedIdentity.size == IDENTITY_SIZE
                } else if (made != null) {
                    wipe(made)
                }
            } else {
                val parsed = parseFile(raw)
                wipe(raw)
                if (parsed != null) {
                    val version = parsed.first
                    val plain = parsed.second
                    val loaded = NativeGroup.load(plain)
                    wipe(plain)
                    if (loaded != null && (version == VERSION || save(loaded)) && take(loaded)) {
                        val device = selfFrom(loaded)
                        val key = identityFrom(loaded)
                        if (device != null && key.size == IDENTITY_SIZE) {
                            loadedSelf = device
                            loadedIdentity = key
                            loadedOk = true
                        } else {
                            wipe(key)
                        }
                    } else if (loaded != null) {
                        wipe(loaded)
                    }
                }
            }
        } catch (_: Exception) {
            loadedOk = false
        }
        if (!loadedOk) {
            wipe(state)
            state = ByteArray(0)
            members = emptyList()
            loadedSelf = SyncDevice("", "")
            wipe(loadedIdentity)
            loadedIdentity = ByteArray(0)
        }
        ok = loadedOk
        self = loadedSelf
        identity = loadedIdentity
    }

    fun members(): List<SyncDevice> = synchronized(lock) {
        if (!ok) return emptyList()
        members
    }

    fun isMember(id: String): Boolean = synchronized(lock) {
        if (!ok) return false
        members.any { it.id == id }
    }

    fun key(id: String, kind: Int): ByteArray? = synchronized(lock) {
        if (!ok) return null
        NativeGroup.key(state, utf8(id), kind)
    }

    fun keyKind(id: String): Int = synchronized(lock) {
        if (!ok) return 0
        NativeGroup.keyKind(state, utf8(id))
    }

    /** True if the device is a member afterwards. */
    fun joined(device: SyncDevice, identity: ByteArray): Boolean = synchronized(lock) {
        if (!ok || identity.size != IDENTITY_SIZE || identity[0] != 4.toByte()) return false
        val next = NativeGroup.joined(state, utf8(device.id), utf8(device.name), identity)
        if (next != null) {
            if (!replace(next)) {
                wipe(next)
                return false
            }
        }
        members.any { it.id == device.id }
    }

    fun seen(device: SyncDevice, identity: ByteArray): Boolean = synchronized(lock) {
        if (!ok) return false
        val next = NativeGroup.seen(state, utf8(device.id), utf8(device.name), identity) ?: return false
        if (!replace(next)) {
            wipe(next)
            return false
        }
        true
    }

    fun remove(id: String): Boolean = synchronized(lock) {
        if (!ok) return false
        val next = NativeGroup.remove(state, utf8(id)) ?: return false
        if (!replace(next)) {
            wipe(next)
            return false
        }
        true
    }

    fun leave(): ByteArray? = synchronized(lock) {
        if (!ok) return null
        val packed = NativeGroup.leave(state) ?: return null
        val parsed = splitLeave(packed)
        wipe(packed)
        if (parsed == null) return null
        if (!replace(parsed.second)) {
            wipe(parsed.first)
            wipe(parsed.second)
            return null
        }
        parsed.first
    }

    fun list(): ByteArray? = synchronized(lock) {
        if (!ok) return null
        NativeGroup.list(state)
    }

    fun merge(from: String, list: ByteArray): Int = synchronized(lock) {
        if (!ok) return -1
        val packed = NativeGroup.merge(state, utf8(from), list) ?: return -1
        if (packed.isEmpty()) {
            wipe(packed)
            return -1
        }
        val flags = packed[0].toInt() and 0xFF
        val next = packed.copyOfRange(1, packed.size)
        wipe(packed)
        if (flags and 3 != 0) {
            if (!replace(next)) {
                wipe(next)
                return -1
            }
        } else {
            wipe(next)
        }
        flags
    }

    private fun take(next: ByteArray): Boolean {
        val parsed = parseDevices(next) ?: return false
        wipe(state)
        state = next
        members = parsed.second
        return true
    }

    private fun replace(next: ByteArray): Boolean {
        if (!save(next)) return false
        return take(next)
    }

    private fun missing(): Boolean = !file.exists() && !File(file.path + ".bak").exists()

    private fun readFile(): ByteArray? {
        if (missing()) return ByteArray(0)
        return try {
            if (file.exists() && file.length() > MAX_FILE) return null
            val atomic = AtomicFile(file)
            atomic.openRead().use { input ->
                val bytes = input.readBytes()
                if (bytes.size > MAX_FILE) null else bytes
            }
        } catch (_: Exception) {
            null
        }
    }

    private fun save(plainState: ByteArray): Boolean {
        val blob = protect(plainState) ?: return false
        val out = ByteArray(12 + blob.size)
        MAGIC.copyInto(out, 0)
        writeU32(out, 4, VERSION)
        writeU32(out, 8, blob.size)
        blob.copyInto(out, 12)
        wipe(blob)
        return try {
            file.parentFile?.mkdirs()
            val atomic = AtomicFile(file)
            val stream = atomic.startWrite()
            try {
                stream.write(out)
                atomic.finishWrite(stream)
                true
            } catch (_: Exception) {
                atomic.failWrite(stream)
                false
            }
        } catch (_: Exception) {
            false
        } finally {
            wipe(out)
        }
    }

    private fun selfFrom(stateBytes: ByteArray): SyncDevice? = parseDevices(stateBytes)?.first

    private fun identityFrom(stateBytes: ByteArray): ByteArray {
        val encoded = NativeGroup.devices(stateBytes) ?: return ByteArray(0)
        val identity = blobAt(encoded, identityOffset(encoded))
        wipe(encoded)
        return identity ?: ByteArray(0)
    }

    private companion object {
        val MAGIC = byteArrayOf('M'.code.toByte(), 'K'.code.toByte(), 'D'.code.toByte(), 'S'.code.toByte())
        const val VERSION = 2
        const val VERSION_OLD = 1
        const val MAX_NAME = 64
        const val IDENTITY_SIZE = 65
        const val MAX_FILE = 256 * 1024
        const val IV_SIZE = 12
        const val ALIAS = "mk-device-store"

        fun createIdentity(deviceName: String): SyncDevice? {
            val rnd = ByteArray(16)
            try {
                SecureRandom().nextBytes(rnd)
                val id = toHex(rnd)
                var name = cutUtf8(stripControls(deviceName), MAX_NAME)
                if (name.isEmpty() || !validName(name)) name = "Android"
                return SyncDevice(id, name)
            } catch (_: Exception) {
                return null
            } finally {
                wipe(rnd)
            }
        }

        fun validName(name: String): Boolean {
            val bytes = utf8(name)
            if (bytes.size > MAX_NAME) return false
            return validUtf8Name(bytes)
        }

        fun validUtf8Name(bytes: ByteArray): Boolean {
            var i = 0
            while (i < bytes.size) {
                val c = bytes[i].toInt() and 0xFF
                if (c < 0x20 || c == 0x7F) return false
                val len = when {
                    c < 0x80 -> 1
                    c and 0xE0 == 0xC0 -> 2
                    c and 0xF0 == 0xE0 -> 3
                    c and 0xF8 == 0xF0 -> 4
                    else -> return false
                }
                if (i + len > bytes.size) return false
                for (k in 1 until len) {
                    val t = bytes[i + k].toInt() and 0xFF
                    if (t and 0xC0 != 0x80) return false
                }
                if (len == 2 && c < 0xC2) return false
                if (len == 3) {
                    val c1 = bytes[i + 1].toInt() and 0xFF
                    if (c == 0xE0 && c1 < 0xA0) return false
                    if (c == 0xED && c1 >= 0xA0) return false
                }
                if (len == 4) {
                    val c1 = bytes[i + 1].toInt() and 0xFF
                    if (c == 0xF0 && c1 < 0x90) return false
                    if (c == 0xF4 && c1 >= 0x90) return false
                    if (c > 0xF4) return false
                }
                i += len
            }
            return true
        }

        fun utf8(text: String): ByteArray = text.toByteArray(Charsets.UTF_8)

        fun stripControls(text: String): String {
            val out = StringBuilder(text.length)
            var i = 0
            while (i < text.length) {
                val cp = text.codePointAt(i)
                val n = Character.charCount(cp)
                if (cp >= 0x20 && cp != 0x7F && (cp < 0x80 || cp > 0x9F)) {
                    out.appendCodePoint(cp)
                }
                i += n
            }
            return out.toString()
        }

        fun cutUtf8(text: String, maxBytes: Int): String {
            val bytes = text.toByteArray(Charsets.UTF_8)
            if (bytes.size <= maxBytes) return text
            var n = maxBytes
            while (n > 0 && (bytes[n].toInt() and 0xC0) == 0x80) n--
            return String(bytes, 0, n, Charsets.UTF_8)
        }

        fun toHex(bytes: ByteArray): String {
            val digits = "0123456789abcdef"
            val out = CharArray(bytes.size * 2)
            for (i in bytes.indices) {
                val v = bytes[i].toInt() and 0xFF
                out[i * 2] = digits[v shr 4]
                out[i * 2 + 1] = digits[v and 0x0F]
            }
            return String(out)
        }

        fun writeU32(out: ByteArray, at: Int, value: Int) {
            out[at] = (value and 0xFF).toByte()
            out[at + 1] = ((value shr 8) and 0xFF).toByte()
            out[at + 2] = ((value shr 16) and 0xFF).toByte()
            out[at + 3] = ((value shr 24) and 0xFF).toByte()
        }

        fun readU32(input: ByteArray, at: Int): Int? {
            if (at + 4 > input.size) return null
            return (input[at].toInt() and 0xFF) or
                ((input[at + 1].toInt() and 0xFF) shl 8) or
                ((input[at + 2].toInt() and 0xFF) shl 16) or
                ((input[at + 3].toInt() and 0xFF) shl 24)
        }

        fun parseFile(fileBytes: ByteArray): Pair<Int, ByteArray>? {
            if (fileBytes.size < 12) return null
            if (fileBytes[0] != MAGIC[0] || fileBytes[1] != MAGIC[1] ||
                fileBytes[2] != MAGIC[2] || fileBytes[3] != MAGIC[3]
            ) {
                return null
            }
            val version = readU32(fileBytes, 4) ?: return null
            if (version != VERSION && version != VERSION_OLD) return null
            val blobSize = readU32(fileBytes, 8) ?: return null
            if (blobSize <= IV_SIZE || fileBytes.size != 12 + blobSize) return null
            val blob = fileBytes.copyOfRange(12, fileBytes.size)
            val plain = unprotect(blob)
            wipe(blob)
            if (plain == null) return null
            return version to plain
        }

        fun parseDevices(stateBytes: ByteArray): Pair<SyncDevice, List<SyncDevice>>? {
            val encoded = NativeGroup.devices(stateBytes) ?: return null
            try {
                var at = 0
                val id = blobAt(encoded, at) ?: return null
                at += 4 + id.size
                val name = blobAt(encoded, at) ?: return null
                at += 4 + name.size
                val identity = blobAt(encoded, at) ?: return null
                at += 4 + identity.size
                if (identity.size != IDENTITY_SIZE) return null
                val self = SyncDevice(String(id, Charsets.UTF_8), String(name, Charsets.UTF_8))
                val list = ArrayList<SyncDevice>()
                while (at < encoded.size) {
                    val peerId = blobAt(encoded, at) ?: return null
                    at += 4 + peerId.size
                    val peerName = blobAt(encoded, at) ?: return null
                    at += 4 + peerName.size
                    list.add(SyncDevice(String(peerId, Charsets.UTF_8), String(peerName, Charsets.UTF_8)))
                }
                return self to list
            } finally {
                wipe(encoded)
            }
        }

        fun identityOffset(encoded: ByteArray): Int {
            val id = blobAt(encoded, 0) ?: return -1
            val nameAt = 4 + id.size
            val name = blobAt(encoded, nameAt) ?: return -1
            return nameAt + 4 + name.size
        }

        fun blobAt(data: ByteArray, at: Int): ByteArray? {
            if (at < 0 || at + 4 > data.size) return null
            val n = ((data[at].toInt() and 0xFF) shl 24) or
                ((data[at + 1].toInt() and 0xFF) shl 16) or
                ((data[at + 2].toInt() and 0xFF) shl 8) or
                (data[at + 3].toInt() and 0xFF)
            if (n < 0 || at + 4 + n > data.size) return null
            return data.copyOfRange(at + 4, at + 4 + n)
        }

        fun splitLeave(packed: ByteArray): Pair<ByteArray, ByteArray>? {
            val list = blobAt(packed, 0) ?: return null
            val at = 4 + list.size
            if (at > packed.size) return null
            return list to packed.copyOfRange(at, packed.size)
        }

        fun secretKey(): SecretKey? {
            return try {
                val store = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
                val existing = store.getKey(ALIAS, null) as? SecretKey
                if (existing != null) return existing
                val generator = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore")
                generator.init(
                    KeyGenParameterSpec.Builder(
                        ALIAS,
                        KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT,
                    )
                        .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                        .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                        .setKeySize(256)
                        .build(),
                )
                generator.generateKey()
            } catch (_: Exception) {
                null
            }
        }

        fun protect(plain: ByteArray): ByteArray? {
            val key = secretKey() ?: return null
            return try {
                val cipher = Cipher.getInstance("AES/GCM/NoPadding")
                cipher.init(Cipher.ENCRYPT_MODE, key)
                val iv = cipher.iv ?: return null
                if (iv.size != IV_SIZE) return null
                val sealed = cipher.doFinal(plain)
                iv + sealed
            } catch (_: Exception) {
                null
            }
        }

        fun unprotect(blob: ByteArray): ByteArray? {
            if (blob.size <= IV_SIZE) return null
            val key = secretKey() ?: return null
            return try {
                val iv = blob.copyOfRange(0, IV_SIZE)
                val sealed = blob.copyOfRange(IV_SIZE, blob.size)
                val cipher = Cipher.getInstance("AES/GCM/NoPadding")
                cipher.init(Cipher.DECRYPT_MODE, key, GCMParameterSpec(128, iv))
                cipher.doFinal(sealed)
            } catch (_: Exception) {
                null
            }
        }

        fun wipe(data: ByteArray) {
            data.fill(0)
        }
    }
}
