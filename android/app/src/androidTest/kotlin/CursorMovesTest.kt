package io.github.ccjake.morekeyboard

import androidx.test.ext.junit.runners.AndroidJUnit4
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class CursorMovesTest {
    @Test
    fun charsStopAtTheEnds() {
        assertEquals(0, CursorMoves.chars("abc", 1, -5))
        assertEquals(3, CursorMoves.chars("abc", 1, 5))
        assertEquals(2, CursorMoves.chars("abc", 1, 1))
        // An emoji is two chars but one step.
        val text = "a😀b"
        assertEquals(3, CursorMoves.chars(text, 1, 1))
        assertEquals(1, CursorMoves.chars(text, 3, -1))
    }

    @Test
    fun linesKeepTheColumn() {
        val text = "hallo\nab\nwelt"
        // From "hal|lo" down: line "ab" is short, so the end of it; then "wel|t".
        assertEquals(8, CursorMoves.lines(text, 3, 1))
        assertEquals(12, CursorMoves.lines(text, 3, 2))
        assertEquals(3, CursorMoves.lines(text, 12, -2))
        // Past the first or last line: the start or the end, never somewhere else.
        assertEquals(0, CursorMoves.lines(text, 3, -1))
        assertEquals(text.length, CursorMoves.lines(text, 10, 1))
    }
}
