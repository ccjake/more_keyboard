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
        assertEquals(0L, Native.createEngine("你\tni\tx\n".toByteArray(), ByteArray(0), ByteArray(0)))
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
    fun languageModel() {
        assertNotEquals(0L, engine)
        assertTrue(modelLoaded)
        for ((input, want) in listOf("wzmzd" to "我怎么知道", "zhezmkn" to "这怎么可能")) {
            session.reset()
            type(input)
            assertEquals(want, session.candidates.first())
        }
        session.reset()
    }

    @Test
    fun initialsAndSwappedLetters() {
        for ((input, want) in listOf("zm" to "怎么", "nh" to "你好", "zenm" to "怎么", "nihoa" to "你好", "zneme" to "怎么")) {
            session.reset()
            type(input)
            assertTrue("$input: ${session.candidates.take(5)}", want in session.candidates.take(2))
        }
        session.reset()
    }

    @Test
    fun languageOfTheTextBefore() {
        for ((before, want) in listOf("Ich habe heute keine Zeit, aber " to "man", "我今天没有时间，但是" to "满")) {
            session.reset()
            session.setBefore(before)
            type("man")
            assertEquals(before, want, session.candidates.first())
        }
        session.reset()
    }

    /** Every key asks the engine; the keyboard must not wait long even for odd input. */
    @Test
    fun oddInputStaysFast() {
        var slowest = 0L
        for (text in listOf("z".repeat(64), "sh".repeat(32), "wmzzl".repeat(13).take(64))) {
            session.reset()
            for (c in text) {
                val start = System.nanoTime()
                session.character(c.code)
                slowest = maxOf(slowest, System.nanoTime() - start)
            }
        }
        session.reset()
        android.util.Log.i("CoreTest", "slowest key ${slowest / 1_000_000.0} ms")
        assertTrue("slowest key ${slowest / 1_000_000} ms", slowest < 100_000_000L)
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
        var modelLoaded = false
        val engine: Long by lazy {
            val assets = InstrumentationRegistry.getInstrumentation().targetContext.assets
            fun read(name: String) = assets.open(name).use { it.readBytes() }
            Native.createEngine(read("pinyin.tsv"), read("german.tsv"), ByteArray(0)).also {
                modelLoaded = Native.loadLanguageModel(it, assets)
            }
        }
    }
}
