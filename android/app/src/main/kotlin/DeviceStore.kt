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

/** This device's identity and the keys of paired devices, encrypted with a keystore key. */
class DeviceStore(file: File, deviceName: String) {
    val ok: Boolean
    val self: SyncDevice

    private val file = file
    private val lock = Any()
    private val entries = ArrayList<Entry>()

    init {
        var loadedOk = false
        var loadedSelf = SyncDevice("", "")
        try {
            val raw = readFile()
            if (raw == null) {
                loadedOk = false
            } else if (raw.isEmpty() && missing()) {
                val created = createIdentity(deviceName)
                if (created != null && save(created, emptyList())) {
                    loadedSelf = created
                    loadedOk = true
                }
            } else {
                val parsed = parseFile(raw)
                wipe(raw)
                if (parsed != null) {
                    loadedSelf = parsed.first
                    entries.addAll(parsed.second)
                    loadedOk = true
                }
            }
        } catch (_: Exception) {
            loadedOk = false
        }
        if (!loadedOk) {
            wipeEntries(entries)
            loadedSelf = SyncDevice("", "")
        }
        ok = loadedOk
        self = loadedSelf
    }

    fun key(id: String): ByteArray? = synchronized(lock) {
        if (!ok) return null
        for (entry in entries) {
            if (entry.device.id == id) return entry.key.copyOf()
        }
        null
    }

    fun paired(): List<SyncDevice> = synchronized(lock) {
        if (!ok) return emptyList()
        entries.map { it.device }
    }

    fun add(device: SyncDevice, key: ByteArray): Boolean = synchronized(lock) {
        if (!ok) return false
        if (!validId(device.id) || !validName(device.name) || key.size != KEY_SIZE) return false
        if (device.id == self.id) return false
        val next = ArrayList<Entry>(entries.size + 1)
        var replaced = false
        for (entry in entries) {
            if (entry.device.id == device.id) {
                next.add(Entry(device, key.copyOf()))
                replaced = true
            } else {
                next.add(Entry(entry.device, entry.key.copyOf()))
            }
        }
        if (!replaced) {
            if (next.size >= MAX_DEVICES) {
                wipeEntries(next)
                return false
            }
            next.add(Entry(device, key.copyOf()))
        }
        if (!save(self, next)) {
            wipeEntries(next)
            return false
        }
        wipeEntries(entries)
        entries.addAll(next)
        true
    }

    fun remove(id: String): Boolean = synchronized(lock) {
        if (!ok) return false
        val next = ArrayList<Entry>(entries.size)
        var found = false
        for (entry in entries) {
            if (entry.device.id == id) {
                found = true
            } else {
                next.add(Entry(entry.device, entry.key.copyOf()))
            }
        }
        if (!found) {
            wipeEntries(next)
            return false
        }
        if (!save(self, next)) {
            wipeEntries(next)
            return false
        }
        wipeEntries(entries)
        entries.addAll(next)
        true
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

    private fun save(selfDevice: SyncDevice, list: List<Entry>): Boolean {
        val plain = encodePlain(selfDevice, list) ?: return false
        val blob = protect(plain)
        wipe(plain)
        if (blob == null) return false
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

    private class Entry(val device: SyncDevice, val key: ByteArray)

    private companion object {
        val MAGIC = byteArrayOf('M'.code.toByte(), 'K'.code.toByte(), 'D'.code.toByte(), 'S'.code.toByte())
        const val VERSION = 1
        const val MAX_DEVICES = 32
        const val KEY_SIZE = 32
        const val ID_SIZE = 32
        const val MAX_NAME = 64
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

        fun validId(id: String): Boolean {
            if (id.length != ID_SIZE) return false
            for (c in id) {
                val hex = c in '0'..'9' || c in 'a'..'f'
                if (!hex) return false
            }
            return true
        }

        fun validName(name: String): Boolean {
            val bytes = utf8(name) ?: return false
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

        fun utf8(text: String): ByteArray? {
            var i = 0
            while (i < text.length) {
                val c = text[i]
                if (c.isHighSurrogate()) {
                    if (i + 1 >= text.length || !text[i + 1].isLowSurrogate()) return null
                    i += 2
                } else if (c.isLowSurrogate()) {
                    return null
                } else {
                    i += 1
                }
            }
            return text.toByteArray(Charsets.UTF_8)
        }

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

        fun writeU16(out: ByteArray, at: Int, value: Int) {
            out[at] = (value and 0xFF).toByte()
            out[at + 1] = ((value shr 8) and 0xFF).toByte()
        }

        fun writeU32(out: ByteArray, at: Int, value: Int) {
            out[at] = (value and 0xFF).toByte()
            out[at + 1] = ((value shr 8) and 0xFF).toByte()
            out[at + 2] = ((value shr 16) and 0xFF).toByte()
            out[at + 3] = ((value shr 24) and 0xFF).toByte()
        }

        fun readU16(input: ByteArray, at: Int): Int? {
            if (at + 2 > input.size) return null
            return (input[at].toInt() and 0xFF) or ((input[at + 1].toInt() and 0xFF) shl 8)
        }

        fun readU32(input: ByteArray, at: Int): Int? {
            if (at + 4 > input.size) return null
            return (input[at].toInt() and 0xFF) or
                ((input[at + 1].toInt() and 0xFF) shl 8) or
                ((input[at + 2].toInt() and 0xFF) shl 16) or
                ((input[at + 3].toInt() and 0xFF) shl 24)
        }

        fun encodePlain(selfDevice: SyncDevice, list: List<Entry>): ByteArray? {
            if (!validId(selfDevice.id) || !validName(selfDevice.name) || list.size > MAX_DEVICES) return null
            val id = selfDevice.id.toByteArray(Charsets.US_ASCII)
            val name = utf8(selfDevice.name) ?: return null
            val parts = ArrayList<ByteArray>()
            var size = 1 + id.size + 2 + name.size + 1
            parts.add(id)
            parts.add(name)
            for (entry in list) {
                if (!validId(entry.device.id) || !validName(entry.device.name) || entry.key.size != KEY_SIZE) {
                    return null
                }
                val peerId = entry.device.id.toByteArray(Charsets.US_ASCII)
                val peerName = utf8(entry.device.name) ?: return null
                size += 1 + peerId.size + 2 + peerName.size + 1 + entry.key.size
                parts.add(peerId)
                parts.add(peerName)
            }
            val out = ByteArray(size)
            var at = 0
            out[at++] = id.size.toByte()
            id.copyInto(out, at)
            at += id.size
            writeU16(out, at, name.size)
            at += 2
            name.copyInto(out, at)
            at += name.size
            out[at++] = list.size.toByte()
            var p = 2
            for (entry in list) {
                val peerId = parts[p++]
                val peerName = parts[p++]
                out[at++] = peerId.size.toByte()
                peerId.copyInto(out, at)
                at += peerId.size
                writeU16(out, at, peerName.size)
                at += 2
                peerName.copyInto(out, at)
                at += peerName.size
                out[at++] = entry.key.size.toByte()
                entry.key.copyInto(out, at)
                at += entry.key.size
            }
            return out
        }

        fun decodePlain(input: ByteArray): Pair<SyncDevice, List<Entry>>? {
            var at = 0
            if (at >= input.size) return null
            val idLen = input[at++].toInt() and 0xFF
            if (idLen != ID_SIZE || at + idLen > input.size) return null
            val id = String(input, at, idLen, Charsets.US_ASCII)
            at += idLen
            if (!validId(id)) return null
            val nameLen = readU16(input, at) ?: return null
            at += 2
            if (nameLen > MAX_NAME || at + nameLen > input.size) return null
            val nameBytes = input.copyOfRange(at, at + nameLen)
            at += nameLen
            if (!validUtf8Name(nameBytes)) return null
            val name = String(nameBytes, Charsets.UTF_8)
            if (at >= input.size) return null
            val count = input[at++].toInt() and 0xFF
            if (count > MAX_DEVICES) return null
            val list = ArrayList<Entry>(count)
            repeat(count) {
                if (at >= input.size) {
                    wipeEntries(list)
                    return null
                }
                val peerIdLen = input[at++].toInt() and 0xFF
                if (peerIdLen != ID_SIZE || at + peerIdLen > input.size) {
                    wipeEntries(list)
                    return null
                }
                val peerId = String(input, at, peerIdLen, Charsets.US_ASCII)
                at += peerIdLen
                if (!validId(peerId)) {
                    wipeEntries(list)
                    return null
                }
                val peerNameLen = readU16(input, at) ?: run {
                    wipeEntries(list)
                    return null
                }
                at += 2
                if (peerNameLen > MAX_NAME || at + peerNameLen > input.size) {
                    wipeEntries(list)
                    return null
                }
                val peerNameBytes = input.copyOfRange(at, at + peerNameLen)
                at += peerNameLen
                if (!validUtf8Name(peerNameBytes)) {
                    wipeEntries(list)
                    return null
                }
                val peerName = String(peerNameBytes, Charsets.UTF_8)
                if (at >= input.size) {
                    wipeEntries(list)
                    return null
                }
                val keyLen = input[at++].toInt() and 0xFF
                if (keyLen != KEY_SIZE || at + keyLen > input.size) {
                    wipeEntries(list)
                    return null
                }
                val key = input.copyOfRange(at, at + keyLen)
                at += keyLen
                for (existing in list) {
                    if (existing.device.id == peerId) {
                        wipe(key)
                        wipeEntries(list)
                        return null
                    }
                }
                list.add(Entry(SyncDevice(peerId, peerName), key))
            }
            if (at != input.size) {
                wipeEntries(list)
                return null
            }
            return SyncDevice(id, name) to list
        }

        fun parseFile(fileBytes: ByteArray): Pair<SyncDevice, List<Entry>>? {
            if (fileBytes.size < 12) return null
            if (fileBytes[0] != MAGIC[0] || fileBytes[1] != MAGIC[1] ||
                fileBytes[2] != MAGIC[2] || fileBytes[3] != MAGIC[3]
            ) {
                return null
            }
            val version = readU32(fileBytes, 4) ?: return null
            if (version != VERSION) return null
            val blobSize = readU32(fileBytes, 8) ?: return null
            if (blobSize <= IV_SIZE || fileBytes.size != 12 + blobSize) return null
            val blob = fileBytes.copyOfRange(12, fileBytes.size)
            val plain = unprotect(blob)
            wipe(blob)
            if (plain == null) return null
            val decoded = decodePlain(plain)
            wipe(plain)
            return decoded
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

        fun wipeEntries(list: MutableList<Entry>) {
            for (entry in list) wipe(entry.key)
            list.clear()
        }
    }
}
