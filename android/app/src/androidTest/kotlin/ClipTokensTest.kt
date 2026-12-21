package io.github.ccjake.morekeyboard

import androidx.test.ext.junit.runners.AndroidJUnit4
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith

/** How a copied text is cut into pieces to pick from. */
@RunWith(AndroidJUnit4::class)
class ClipTokensTest {
    private fun texts(text: String) = ClipTokens.split(text).map { it.text }

    @Test
    fun pieces() {
        val text = "你好 Welt, 2024.5 abc\nzweite Zeile"
        val tokens = ClipTokens.split(text)
        assertEquals(listOf("你", "好", "Welt", ",", "2024.5", "abc", "zweite", "Zeile"), tokens.map { it.text })
        for (t in tokens) assertEquals(t.text, text.substring(t.start, t.end))
        assertEquals(listOf(false, false, false, false, false, false, true, false), tokens.map { it.newLine })

        assertEquals(
            listOf("it's", "Straße-Bahn", "12:30", "1,000", "A4", "2024-12-21", "😀", "👍🏽", "👨‍👩‍👧"),
            texts("it's Straße-Bahn 12:30 1,000 A4 2024-12-21 😀👍🏽👨‍👩‍👧"),
        )
        assertEquals(listOf("3", "."), texts("3."))
        assertEquals(listOf("Ende", "."), texts("Ende."))
        assertEquals(listOf("（", "你", "）", "。"), texts("（你）。"))
        assertEquals(listOf("über", "Ärger", "123456789"), texts("  über\tÄrger  123456789 "))
        assertEquals(listOf("中", "文", "abc", "中"), texts("中文abc中"))
        assertTrue(texts("").isEmpty())
        assertTrue(texts(" \n\t ").isEmpty())
    }

    @Test
    fun joining() {
        val text = "你好 Welt, 2024.5 abc\nzweite Zeile"
        val tokens = ClipTokens.split(text)
        fun join(vararg picked: Int) = ClipTokens.join(text, tokens, picked.toList())
        assertEquals("好 Welt", join(1, 2))
        assertEquals("你好", join(0, 1))
        assertEquals("好 Welt 2024.5", join(1, 2, 4))
        assertEquals("好 Welt 2024.5", join(4, 2, 1))  // any order
        assertEquals("Welt,", join(2, 3))
        assertEquals("abc\nzweite", join(5, 6))
        assertEquals(text, join(*IntArray(tokens.size) { it }))
        assertEquals("", join())
        val zh = "我们今天去"
        assertEquals("我今去", ClipTokens.join(zh, ClipTokens.split(zh), listOf(0, 2, 4)))
        val mixed = "我 und du"
        assertEquals("我 du", ClipTokens.join(mixed, ClipTokens.split(mixed), listOf(0, 2)))
    }
}
