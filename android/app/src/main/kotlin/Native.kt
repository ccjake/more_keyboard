package io.github.ccjake.morekeyboard

/**
 * The C++ core. Texts are UTF-8 bytes, because JNI strings cannot hold every
 * character. Handles are never 0, except for a failure of [createEngine].
 */
internal object Native {
    init {
        System.loadLibrary("morekeyboard")
    }

    /** Contents of pinyin.tsv and german.tsv. Slow. 0 if one of them is not valid. */
    fun createEngine(pinyin: ByteArray, german: ByteArray): Long =
        createEngine(pinyin, german, ByteArray(0))

    /** [bigram] may be empty: then there are no bigrams. A bad bigram file is ignored. */
    fun createEngine(pinyin: ByteArray, german: ByteArray, bigram: ByteArray): Long =
        createEngine(pinyin, german, bigram, ByteArray(0))

    /**
     * [bigram] and [english] may be empty: then there are no bigrams or no English.
     * A bad bigram or English file is ignored.
     */
    external fun createEngine(
        pinyin: ByteArray,
        german: ByteArray,
        bigram: ByteArray,
        english: ByteArray,
    ): Long

    /** The engine is kept as long as the process lives, so there is no function to free it. */
    external fun createSession(): Long

    external fun destroySession(session: Long)

    /** Until then the session offers the input itself only. */
    external fun setEngine(session: Long, engine: Long)

    /**
     * [key] is the position in `mk::Key`. Null if the key was not handled.
     * Else the first byte is `deleteBefore`, then the UTF-8 text to commit.
     */
    external fun key(session: Long, key: Int, codePoint: Int): ByteArray?

    external fun choose(session: Long, index: Int): ByteArray?

    external fun finish(session: Long): ByteArray?

    external fun reset(session: Long)

    external fun input(session: Long): ByteArray

    /** All candidates, best first, separated by line feeds. Empty if there are none. */
    external fun candidates(session: Long): ByteArray

    /**
     * Count, then for every candidate: lang, code and text. Numbers are 4 bytes,
     * big endian. Lang is the position in `mk::Lang`.
     */
    external fun candidateKeys(session: Long): ByteArray

    /** The words learned by the last key, choose or finish. Same encoding as [candidateKeys]. */
    external fun learned(session: Long): ByteArray

    external fun requery(session: Long)

    external fun setSmartSpace(session: Long, on: Boolean)

    external fun setEnglishPunct(session: Long, on: Boolean)

    /** Safe while queries run. Does not wait for a query. All off is ignored. */
    external fun setLanguages(engine: Long, chinese: Boolean, german: Boolean, english: Boolean)
}
