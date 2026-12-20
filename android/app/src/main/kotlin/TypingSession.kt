package io.github.ccjake.morekeyboard

/** What has been typed but not committed, and the candidates for it. For one thread. */
class TypingSession : AutoCloseable {
    private var handle = Native.createSession()

    val input: String get() = String(Native.input(handle), Charsets.UTF_8)
    val candidates: List<String>
        get() = String(Native.candidates(handle), Charsets.UTF_8).split('\n').filter { it.isNotEmpty() }

    fun setEngine(engine: Long) = Native.setEngine(handle, engine)

    // These return the text to commit, or null if the editor has to handle the key itself.
    fun character(codePoint: Int): String? = text(Native.key(handle, CHAR, codePoint))
    fun space(): String? = text(Native.key(handle, SPACE, 0))
    fun enter(): String? = text(Native.key(handle, ENTER, 0))
    fun backspace(): String? = text(Native.key(handle, BACKSPACE, 0))
    fun choose(index: Int): String? = text(Native.choose(handle, index))
    /** Commits everything with the best candidates. */
    fun finish(): String? = text(Native.finish(handle))

    fun reset() = Native.reset(handle)

    override fun close() {
        if (handle != 0L) Native.destroySession(handle)
        handle = 0
    }

    private fun text(bytes: ByteArray?) = bytes?.let { String(it, Charsets.UTF_8) }

    private companion object {  // positions in mk::Key
        const val CHAR = 0
        const val SPACE = 1
        const val ENTER = 2
        const val BACKSPACE = 3
    }
}
