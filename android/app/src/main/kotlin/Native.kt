package io.github.ccjake.morekeyboard

import android.content.res.AssetManager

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

    /** [english] may be empty: then there is no English. A bad English file is ignored. */
    external fun createEngine(pinyin: ByteArray, german: ByteArray, english: ByteArray): Long

    /**
     * Reads chinese.lm from the assets. Slow. Without it, or if this returns false,
     * Chinese sentences are less accurate. Call it before the engine is used.
     */
    external fun loadLanguageModel(engine: Long, assets: AssetManager): Boolean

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

    /** Whether this digit goes on with the code of a phrase that is being typed. */
    external fun takesDigit(session: Long, digit: Int): Boolean

    external fun choose(session: Long, index: Int): ByteArray?

    /**
     * While nothing is composed: the phrases whose whole code ends [before], the text before the
     * cursor with the digit just typed. Separated by line feeds; the next key ends them.
     */
    external fun suggest(session: Long, before: ByteArray): ByteArray

    /** Like [choose], for one of [suggest]. */
    external fun takeSuggestion(session: Long, index: Int): ByteArray?

    /** What `deleteBefore` of the last key or choice has to find before the cursor; empty: spaces. */
    external fun deleteText(session: Long): ByteArray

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

    /** The phrase that puts this candidate first for the same input. Same encoding as [candidateKeys], or empty. */
    external fun pinKey(session: Long, index: Int): ByteArray

    /** The words learned by the last key, choose or finish. Same encoding as [candidateKeys]. */
    external fun learned(session: Long): ByteArray

    external fun requery(session: Long)

    /** The text before the cursor. Call it before every key that starts a composition. */
    external fun setBefore(session: Long, text: ByteArray)

    external fun setSmartSpace(session: Long, on: Boolean)

    external fun setEnglishPunct(session: Long, on: Boolean)

    /** Safe while queries run. Does not wait for a query. All off is ignored. */
    external fun setLanguages(engine: Long, chinese: Boolean, german: Boolean, english: Boolean)

    /** Chinese is typed in Xiaohe double pinyin instead of full pinyin. Safe while queries run. */
    external fun setShuangpin(engine: Long, on: Boolean)
}
