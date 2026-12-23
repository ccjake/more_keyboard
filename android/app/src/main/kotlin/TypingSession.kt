package io.github.ccjake.morekeyboard

/** What has been typed but not committed, and the candidates for it. For one thread. */
class TypingSession : AutoCloseable {
    private var handle = Native.createSession()

    /** UTF-16 units to delete before the cursor, from the last key, choose or finish. */
    var lastDeleteBefore: Int = 0
        private set

    val input: String get() = String(Native.input(handle), Charsets.UTF_8)
    val candidates: List<String>
        get() = String(Native.candidates(handle), Charsets.UTF_8).split('\n').filter { it.isNotEmpty() }

    init {
        Native.setSmartSpace(handle, true)
    }

    fun setEngine(engine: Long) = Native.setEngine(handle, engine)

    fun setEnglishPunct(on: Boolean) = Native.setEnglishPunct(handle, on)

    /**
     * The end of the text before the cursor: its language goes first. Call it before every
     * letter that starts a composition; empty if the editor does not tell.
     */
    fun setBefore(text: String) = Native.setBefore(handle, text.toByteArray(Charsets.UTF_8))

    fun setSmartSpace(on: Boolean) = Native.setSmartSpace(handle, on)

    // These return the text to commit, or null if the editor has to handle the key itself.
    fun character(codePoint: Int): String? = text(Native.key(handle, CHAR, codePoint))
    /** Whether this digit goes on with the code of a phrase; then [character] adds it. */
    fun takesDigit(codePoint: Int): Boolean =
        codePoint in '0'.code..'9'.code && Native.takesDigit(handle, codePoint)
    fun space(): String? = text(Native.key(handle, SPACE, 0))
    fun enter(): String? = text(Native.key(handle, ENTER, 0))
    fun backspace(): String? = text(Native.key(handle, BACKSPACE, 0))
    fun choose(index: Int): String? = text(Native.choose(handle, index))
    /** Phrases whose code of digits ends [before], see [Native.suggest]. */
    fun suggest(before: String): List<String> =
        String(Native.suggest(handle, before.toByteArray(Charsets.UTF_8)), Charsets.UTF_8).split('\n').filter { it.isNotEmpty() }
    fun takeSuggestion(index: Int): String? = text(Native.takeSuggestion(handle, index))
    /** The characters [lastDeleteBefore] counts; empty if they are spaces. */
    val lastDeleteText: String get() = String(Native.deleteText(handle), Charsets.UTF_8)
    /** Commits everything with the best candidates. */
    fun finish(): String? = text(Native.finish(handle))

    fun reset() {
        lastDeleteBefore = 0
        Native.reset(handle)
    }

    fun requery() = Native.requery(handle)

    /** Words learned by the last key, choose or finish. */
    fun learned(): List<WordKey> = decodeKeys(Native.learned(handle)).map { it.second }

    fun keyOf(index: Int): WordKey {
        val keys = decodeKeys(Native.candidateKeys(handle))
        if (index < 0 || index >= keys.size) return WordKey(0, "", "")
        return keys[index].second
    }

    /** For [UserWordStore.pin]: puts this candidate first when the same is typed. Null if that cannot be. */
    fun pinKey(index: Int): WordKey? = decodeKeys(Native.pinKey(handle, index)).firstOrNull()?.second

    fun isRawCandidate(index: Int): Boolean {
        val keys = decodeKeys(Native.candidateKeys(handle))
        if (index < 0 || index >= keys.size) return false
        return keys[index].first == RAW
    }

    override fun close() {
        if (handle != 0L) Native.destroySession(handle)
        handle = 0
    }

    private fun text(bytes: ByteArray?): String? {
        lastDeleteBefore = 0
        if (bytes == null) return null
        if (bytes.isEmpty()) return ""
        lastDeleteBefore = bytes[0].toInt() and 0xFF
        return if (bytes.size == 1) "" else String(bytes, 1, bytes.size - 1, Charsets.UTF_8)
    }

    private companion object {  // positions in mk::Key
        const val CHAR = 0
        const val SPACE = 1
        const val ENTER = 2
        const val BACKSPACE = 3
        const val RAW = 3  // mk::Lang::Raw
        const val ENGLISH = 4  // mk::Lang::English

        fun decodeKeys(encoded: ByteArray): List<Pair<Int, WordKey>> {
            val out = ArrayList<Pair<Int, WordKey>>()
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
            fun blob(): String? {
                val n = u32() ?: return null
                if (n < 0 || at + n > encoded.size) return null
                val text = String(encoded, at, n, Charsets.UTF_8)
                at += n
                return text
            }
            val count = u32() ?: return emptyList()
            if (count < 0) return emptyList()
            repeat(count) {
                val lang = u32() ?: return out
                val code = blob() ?: return out
                val text = blob() ?: return out
                // In the word store "German" means a word in Latin letters.
                val keyLang = if (lang == RAW || lang == ENGLISH) WordKey.GERMAN else lang
                out.add(lang to WordKey(keyLang, code, text))
            }
            return out
        }
    }
}
