package io.github.ccjake.morekeyboard

import java.io.File
import java.nio.file.Files
import java.nio.file.StandardCopyOption

data class WordKey(val lang: Int, val code: String, val text: String) {
    companion object {
        const val CHINESE = 1
        const val GERMAN = 2
    }
}

/** Text the user put on a code: it is the first candidate when exactly the code is typed. */
data class Phrase(val code: String, val text: String) {
    /** What removes it, or adds it. */
    val key: WordKey get() = WordKey(WordKey.GERMAN, "=$code", text)

    companion object {
        /** [typed] in lower case, or null if it cannot be a code: letters and digits, a letter first, not too long. */
        fun codeOf(typed: String): String? =
            NativeWords.phraseCode(typed.toByteArray(Charsets.UTF_8))?.takeIf { it.isNotEmpty() }
                ?.let { String(it, Charsets.UTF_8) }

        fun validText(text: String): Boolean = NativeWords.validPhraseText(text.toByteArray(Charsets.UTF_8))
    }
}

/** The user's words on this device. Thread-safe. The file stays in app-private storage. */
class UserWordStore(file: File, selfId: String) {
    class Received(val valid: Boolean, val changed: Boolean, val reply: ByteArray?)

    private val file = file
    private val selfId = selfId
    private val lock = Any()
    private var handle = 0L
    private val engines = LinkedHashSet<Long>()
    private var listener: (() -> Unit)? = null

    init {
        handle = open()
    }

    fun learn(keys: List<WordKey>): Boolean {
        val now = System.currentTimeMillis()
        var changed = false
        var notify: (() -> Unit)? = null
        synchronized(lock) {
            if (handle == 0L) return false
            for (key in keys) {
                if (NativeWords.learn(handle, key.lang, utf8(key.code), utf8(key.text), now)) changed = true
            }
            if (changed) {
                saveLocked()
                pushEnginesLocked()
                notify = listener
            }
        }
        notify?.invoke()
        return changed
    }

    fun remove(key: WordKey): Boolean = change {
        NativeWords.remove(it, key.lang, utf8(key.code), utf8(key.text), System.currentTimeMillis())
    }

    /** Adds a phrase, or brings it to the front: [Phrase.key] or [TypingSession.pinKey]. False if it cannot be stored. */
    fun pin(key: WordKey): Boolean = change {
        NativeWords.addPhrase(it, utf8(key.code), utf8(key.text), System.currentTimeMillis())
    }

    /** Back to the words of the dictionaries. The phrases stay. */
    fun forgetLearned(): Boolean = change { NativeWords.forgetLearned(it, System.currentTimeMillis()) }

    fun removeAllPhrases(): Boolean = change { NativeWords.removeAllPhrases(it, System.currentTimeMillis()) }

    /** Newest first. */
    fun phrases(): List<Phrase> = synchronized(lock) {
        if (handle == 0L) return emptyList()
        decodeTexts(NativeWords.phrases(handle) ?: return emptyList()).chunked(2)
            .filter { it.size == 2 }.map { Phrase(it[0], it[1]) }
    }

    private fun change(apply: (Long) -> Boolean): Boolean {
        var notify: (() -> Unit)? = null
        val changed: Boolean
        synchronized(lock) {
            if (handle == 0L) return false
            changed = apply(handle)
            if (changed) {
                saveLocked()
                pushEnginesLocked()
                notify = listener
            }
        }
        if (changed) notify?.invoke()
        return changed
    }

    fun liveTexts(): List<String> = synchronized(lock) {
        if (handle == 0L) return emptyList()
        decodeTexts(NativeWords.liveTexts(handle) ?: return emptyList())
    }

    fun removed(key: WordKey): Boolean = synchronized(lock) {
        if (handle == 0L) return false
        NativeWords.removed(handle, key.lang, utf8(key.code), utf8(key.text))
    }

    fun pending(peer: String): ByteArray? = synchronized(lock) {
        if (handle == 0L) return null
        NativeWords.pending(handle, utf8(peer))
    }

    fun receive(peer: String, message: ByteArray): Received {
        var notify: (() -> Unit)? = null
        val result: Received
        synchronized(lock) {
            if (handle == 0L) return Received(false, false, null)
            val packed = NativeWords.receive(handle, utf8(peer), message)
                ?: return Received(false, false, null)
            result = decodeReceived(packed)
            if (result.changed) {
                saveLocked()
                pushEnginesLocked()
                notify = listener
            }
        }
        if (result.changed) notify?.invoke()
        return result
    }

    fun forget(peer: String): Boolean = synchronized(lock) {
        if (handle == 0L) return false
        val changed = NativeWords.forget(handle, utf8(peer))
        if (changed) saveLocked()
        changed
    }

    fun attach(engine: Long) {
        if (engine == 0L) return
        Words.rememberEngine(engine)
        synchronized(lock) {
            engines.add(engine)
            if (handle != 0L) NativeWords.applyToEngine(handle, engine)
        }
    }

    fun setListener(listener: (() -> Unit)?) {
        synchronized(lock) { this.listener = listener }
    }

    internal fun closeNative() {
        synchronized(lock) {
            if (handle != 0L) NativeWords.destroy(handle)
            handle = 0L
            engines.clear()
            listener = null
        }
    }

    private fun open(): Long {
        val id = utf8(selfId)
        if (!file.exists()) return NativeWords.create(id)
        val stored = try {
            if (file.length() > MAX_FILE) ByteArray(0) else file.readBytes()
        } catch (_: Exception) {
            ByteArray(0)
        }
        val loaded = if (stored.isEmpty()) 0L else NativeWords.load(id, stored)
        if (loaded != 0L) return loaded
        keepDamaged()
        return NativeWords.create(id)
    }

    private fun keepDamaged() {
        val damaged = File(file.path + ".damaged")
        try {
            if (damaged.exists()) damaged.delete()
            file.renameTo(damaged)
        } catch (_: Exception) {
        }
    }

    private fun saveLocked() {
        if (handle == 0L) return
        val data = NativeWords.save(handle) ?: return
        val tmp = File(file.path + ".tmp")
        try {
            file.parentFile?.mkdirs()
            tmp.writeBytes(data)
            try {
                Files.move(
                    tmp.toPath(),
                    file.toPath(),
                    StandardCopyOption.REPLACE_EXISTING,
                    StandardCopyOption.ATOMIC_MOVE,
                )
            } catch (_: Exception) {
                if (file.exists()) file.delete()
                tmp.renameTo(file)
            }
        } catch (_: Exception) {
        } finally {
            if (tmp.exists() && tmp.path != file.path) tmp.delete()
        }
    }

    private fun pushEnginesLocked() {
        if (handle == 0L) return
        for (engine in engines) NativeWords.applyToEngine(handle, engine)
    }

    private companion object {
        const val MAX_FILE = 8 * 1024 * 1024

        fun utf8(text: String): ByteArray = text.toByteArray(Charsets.UTF_8)

        fun decodeTexts(encoded: ByteArray): List<String> {
            val out = ArrayList<String>()
            var at = 0
            fun u32(): Int? {
                if (at + 4 > encoded.size) return null
                val v = ((encoded[at].toInt() and 0xFF) shl 24) or
                    ((encoded[at + 1].toInt() and 0xFF) shl 16) or
                    ((encoded[at + 2].toInt() and 0xFF) shl 8) or
                    (encoded[at + 3].toInt() and 0xFF)
                at += 4
                return v
            }
            val count = u32() ?: return emptyList()
            if (count < 0) return emptyList()
            repeat(count) {
                val n = u32() ?: return out
                if (n < 0 || at + n > encoded.size) return out
                out.add(String(encoded, at, n, Charsets.UTF_8))
                at += n
            }
            return out
        }

        fun decodeReceived(packed: ByteArray): Received {
            if (packed.size < 6) return Received(false, false, null)
            val valid = packed[0].toInt() != 0
            val changed = packed[1].toInt() != 0
            val n = ((packed[2].toInt() and 0xFF) shl 24) or
                ((packed[3].toInt() and 0xFF) shl 16) or
                ((packed[4].toInt() and 0xFF) shl 8) or
                (packed[5].toInt() and 0xFF)
            if (n < 0 || 6 + n > packed.size) return Received(valid, changed, null)
            val reply = if (n == 0) null else packed.copyOfRange(6, 6 + n)
            return Received(valid, changed, reply)
        }
    }
}

@Retention(AnnotationRetention.BINARY)
annotation class VisibleForTesting

/** Process-wide user words. */
object Words {
    private const val PREFS = "words"
    private const val KEY_DEVICE_ID = "words_device_id"
    private val lock = Any()
    private var instance: UserWordStore? = null
    private val engines = LinkedHashSet<Long>()

    fun get(context: android.content.Context): UserWordStore {
        val app = context.applicationContext
        synchronized(lock) {
            instance?.let { return it }
            val store = UserWordStore(File(app.filesDir, "words"), deviceId(app))
            for (engine in engines) store.attach(engine)
            instance = store
            return store
        }
    }

    @VisibleForTesting
    fun resetForTests(context: android.content.Context) {
        val app = context.applicationContext
        synchronized(lock) {
            instance?.closeNative()
            instance = null
            val file = File(app.filesDir, "words")
            file.delete()
            File(file.path + ".tmp").delete()
            File(file.path + ".damaged").delete()
            for (engine in engines) NativeWords.clearEngine(engine)
        }
    }

    internal fun rememberEngine(engine: Long) {
        if (engine == 0L) return
        synchronized(lock) { engines.add(engine) }
    }

    private fun deviceId(context: android.content.Context): String {
        val prefs = context.getSharedPreferences(PREFS, android.content.Context.MODE_PRIVATE)
        val existing = prefs.getString(KEY_DEVICE_ID, null)
        if (existing != null && existing.matches(Regex("[0-9a-f]{32}"))) return existing
        val bytes = ByteArray(16)
        java.security.SecureRandom().nextBytes(bytes)
        val digits = "0123456789abcdef"
        val out = CharArray(32)
        for (i in bytes.indices) {
            val v = bytes[i].toInt() and 0xFF
            out[i * 2] = digits[v shr 4]
            out[i * 2 + 1] = digits[v and 0x0F]
        }
        val id = String(out)
        prefs.edit().putString(KEY_DEVICE_ID, id).apply()
        return id
    }
}
