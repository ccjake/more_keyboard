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
    external fun createEngine(pinyin: ByteArray, german: ByteArray): Long

    /** The engine is kept as long as the process lives, so there is no function to free it. */
    external fun createSession(): Long

    external fun destroySession(session: Long)

    /** Until then the session offers the input itself only. */
    external fun setEngine(session: Long, engine: Long)

    /** [key] is the position in `mk::Key`. Null if the key was not handled, else the text to commit. */
    external fun key(session: Long, key: Int, codePoint: Int): ByteArray?

    external fun choose(session: Long, index: Int): ByteArray?

    external fun finish(session: Long): ByteArray?

    external fun reset(session: Long)

    external fun input(session: Long): ByteArray

    /** All candidates, best first, separated by line feeds. Empty if there are none. */
    external fun candidates(session: Long): ByteArray
}
