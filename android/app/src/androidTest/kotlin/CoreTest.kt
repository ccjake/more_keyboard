package io.github.ccjake.morekeyboard

import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith

/** The C++ core through JNI, with the real dictionaries. */
@RunWith(AndroidJUnit4::class)
class CoreTest {
    private val session = TypingSession().apply { setEngine(engine) }

    @After
    fun close() = session.close()

    private fun type(text: String): String =
        text.codePoints().toArray().joinToString("") {
            (if (it == ' '.code) session.space() else session.character(it)) ?: String(Character.toChars(it))
        }

    @Test
    fun dictionariesLoad() = assertNotEquals(0L, engine)

    @Test
    fun badDictionaryIsRefused() {
        assertEquals(0L, Native.createEngine("你\tni\tx\n".toByteArray(), ByteArray(0)))
    }

    @Test
    fun bothLanguages() {
        assertEquals("", type("nihao"))
        assertEquals("nihao", session.input)
        assertEquals("你好", session.candidates.first())
        assertEquals("你好", type(" "))
        assertEquals("schön ", type("schoen "))
        assertEquals("", type("Straße"))
        assertEquals("Straße", session.input)
    }

    @Test
    fun chooseAndFinish() {
        type("nihao")
        assertNull(session.choose(1000))
        assertNull(session.choose(-1))
        val ni = session.candidates.indexOf("你")
        assertTrue(ni > 0)
        assertEquals("你", session.choose(ni))
        assertEquals("hao", session.input)
        assertEquals("好", session.finish())
        assertNull(session.finish())
        assertEquals("", session.input)
        assertTrue(session.candidates.isEmpty())
    }

    @Test
    fun keysForTheEditor() {
        assertNull(session.backspace())
        assertNull(session.enter())
        assertNull(session.space())
        assertNull(session.character('1'.code))
        assertNull(session.character(0x1F600))
        assertNull(session.character(-1))
        type("ab")
        assertEquals("", session.backspace())
        assertEquals("a", session.input)
        assertEquals("a", session.enter())
        type("ab")
        session.reset()
        assertEquals("", session.input)
    }

    @Test
    fun withoutEngine() = TypingSession().use {
        it.character('a'.code)
        assertEquals(listOf("a"), it.candidates)
        it.setEngine(engine)
        it.character('n'.code)
        assertTrue(it.candidates.size > 1)
        assertFalse(it.candidates.contains(""))
    }

    private companion object {
        val engine: Long by lazy {
            val assets = InstrumentationRegistry.getInstrumentation().targetContext.assets
            fun read(name: String) = assets.open(name).use { it.readBytes() }
            Native.createEngine(read("pinyin.tsv"), read("german.tsv"))
        }
    }
}
