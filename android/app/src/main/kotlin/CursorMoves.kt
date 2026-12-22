package io.github.ccjake.morekeyboard

/** Cursor steps inside a text, for moving the cursor with the modifier finger. */
object CursorMoves {
    /** [count] characters left (negative) or right, a surrogate pair counting as one, stopping at the ends. */
    fun chars(text: CharSequence, from: Int, count: Int): Int {
        var at = from.coerceIn(0, text.length)
        repeat(kotlin.math.abs(count)) {
            if (count < 0) {
                if (at == 0) return at
                at--
                if (at > 0 && Character.isLowSurrogate(text[at]) && Character.isHighSurrogate(text[at - 1])) at--
            } else {
                if (at == text.length) return at
                at++
                if (at < text.length && Character.isLowSurrogate(text[at]) && Character.isHighSurrogate(text[at - 1])) at++
            }
        }
        return at
    }

    /**
     * [count] lines up (negative) or down, keeping the column where the line is long enough;
     * from the first line up goes to the start, from the last line down to the end.
     */
    fun lines(text: CharSequence, from: Int, count: Int): Int {
        var at = from.coerceIn(0, text.length)
        val column = at - lineStart(text, at)
        repeat(kotlin.math.abs(count)) {
            at = if (count < 0) {
                val start = lineStart(text, at)
                if (start == 0) return 0
                lineStart(text, start - 1)
            } else {
                val end = lineEnd(text, at)
                if (end == text.length) return text.length
                end + 1
            }
        }
        val end = lineEnd(text, at)
        return minOf(at + column, end).let { if (it > 0 && it < text.length && Character.isLowSurrogate(text[it])) it - 1 else it }
    }

    private fun lineStart(text: CharSequence, at: Int): Int {
        var i = at
        while (i > 0 && text[i - 1] != '\n') i--
        return i
    }

    private fun lineEnd(text: CharSequence, at: Int): Int {
        var i = at
        while (i < text.length && text[i] != '\n') i++
        return i
    }
}
