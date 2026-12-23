package io.github.ccjake.morekeyboard

import android.os.SystemClock
import android.util.Base64
import android.util.Log
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import java.io.IOException
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class VoiceModelTest {
    private val folder = File(InstrumentationRegistry.getInstrumentation().targetContext.cacheDir, "voice-test")

    /** A tar file of skip.wav, one.bin and two.txt, as two bzip2 streams. */
    private val archive = Base64.decode(
        """
        QlpoMTFBWSZTWfeWrKwAAExbj8iAQAHdgAGAcivfwAgABAAAAggACAggAHQSlPFGpo0DPUjQNom0EpENGhoADTQA73zaEYiUrW8i
        JQctowYIoBSYv1HEhaoQYVAhEMIMXYVQnM6WjNIWweQ4U2yDM0Uy8fP04/z0mvEXUkaj3dkKbCA6rSB2Q3F3JFOFCQ95asrAQlpo
        OTFBWSZTWa/PeWYAAJr///+6d53R////NvX//X+/////L5/95+ep/wnXPu/+zr67sAF7MoBKVQmnqaA0aaNGmaho0eoeoGTQG9UN
        AGhoaGg00PSGExBpoyYID0EaGg00ZHtSPUGmTR6gfqj9U8p6n6o9o1QiVMgGgAAANAAAGhoAHqNABiANGgAAAAAGgAeobUaA9TRo
        A0AABoIkkZAABoNNAAAGgNDRoANAAAaaMTIMgAGE00AAAAAAAAAA0ND8pnIcMqjgEALY8BAAjDuZGWQV10YgI6MAhAdM1xggKbS4
        rtJD8S2JOhQQhACn4pT86Wy2UvKEt8kwL6GAz6xnf4+9xDEYoxPbTD/SYukGRMUMl2o7fQGDz4icyTS2IXGxzJUBBVlRAUMtM0RD
        gbODzirXFqKVuTqAjpINmkivu60dgeGjez9ftoTvAfu9H2bWr2FHUwMneUXWsXV1Qd5s1HUGviihi4s988gCVEYiAl96LgQEc9qT
        EBKaWlX3UZ+mbWvX69a9t/yusqpi3Mnmr5V1S8a2rRm7VnihwZGnA8X4naF4T5BZ9rxx0bRlJkvR5WR5CTNnQABB3gACDutXDMlK
        f2h4dQ6f160bK8UBBx6aWykAEF7tW/c6pSFf8lvhQAEN36mXX4YfPYQCGoX4l4o+b7ORwWvI4kIGPwaf7S16yAhGqwMLqqy4CDYB
        DTgIXK0oxibO2kqyYsGZ54t42lYxTMTS8GssLGHB8UG5s6lToa39s1bxiR5tJx4dlbLAIN0RAaiAIO1AEJdiZY0zafAQh+Bq6icy
        JqWpiiiNNgQ5du08ivXXf8XckU4UJCvz3lmA
        """,
        Base64.DEFAULT,
    )
    private val hashes = mapOf(
        "one.bin" to "4a2896868e21ea5020162be67a58ff8361e59790946fb4a859ef8e1516bf13f7",
        "two.txt" to "56864c555fd244229f4a2ce46514dd9c6c376f1e9cce7a00019e7ce11007fc99",
    )

    private fun unpack(bytes: ByteArray, wanted: Map<String, String>) {
        folder.deleteRecursively()
        folder.mkdirs()
        VoiceModel.unpack(BZip2Input(bytes.inputStream()), folder, wanted)
    }

    @Test
    fun unpacksTheWantedFiles() {
        unpack(archive, hashes)
        assertEquals(setOf("one.bin", "two.txt"), folder.list()!!.toSet())
        assertEquals("你好，世界\n".repeat(40), File(folder, "two.txt").readText())
        assertEquals(1211L, File(folder, "one.bin").length())
    }

    @Test
    fun refusesDamagedOrIncompleteArchives() {
        assertThrows(IOException::class.java) { unpack(archive, hashes + ("one.bin" to "00")) }
        assertThrows(IOException::class.java) { unpack(archive, hashes + ("three" to "00")) }
        assertThrows(IOException::class.java) { unpack(archive.copyOf(archive.size / 2), hashes) }
        assertThrows(IOException::class.java) { unpack(ByteArray(100), hashes) }
    }

    @Test
    fun oneDownloadForAllModels() {
        val (live, marks, whole) = VoiceModels.wanted(true)
        assertEquals(listOf(VoiceModel.LIVE, VoiceModel.MARKS, VoiceModel.WHOLE), listOf(live, marks, whole))
        assertEquals("not enough memory for the last", listOf(live, marks), VoiceModels.wanted(false))
        val all = listOf(live, marks, whole)
        assertEquals(0L, VoiceModels.spaceFor(emptyList()))
        assertTrue(VoiceModels.spaceFor(all) > all.sumOf { it.unpacked } + whole.size)
        assertTrue(VoiceModels.spaceFor(all) < all.sumOf { it.unpacked + it.size })
        assertTrue(VoiceModels.spaceFor(listOf(marks)) < VoiceModels.spaceFor(listOf(live)))
    }

    @Test
    fun noticesProcessorsThatWouldCrashTheLibrary() {
        folder.deleteRecursively()
        for (n in 0..2) File(folder, "cpu$n/cache/index2").mkdirs()
        for (n in 0..1) File(folder, "cpu$n/cache/index2/size").writeText("512K\n")
        val cpuinfo = File(folder, "cpuinfo")
        cpuinfo.writeText("processor\t: 0\nCPU part\t: 0xd0b\n\nprocessor\t: 1\n")
        assertTrue(SpeechEngine.processorsReadable(cpuinfo, folder))  // 2 is off and has no cache
        cpuinfo.writeText("processor\t: 0\nCPU part\t: 0xd0b\n")
        assertFalse(SpeechEngine.processorsReadable(cpuinfo, folder))
        assertTrue(SpeechEngine.processorsReadable())
    }

    @Test
    fun cutsLongRecordingsWhereTheyAreQuiet() {
        val rate = VoiceInput.RATE
        assertEquals(listOf(0 until 100), WholeRecognizer.pieces(FloatArray(100)))
        val samples = FloatArray(rate * 50) { if (it % 2 == 0) 0.1f else -0.1f }
        samples.fill(0f, rate * 15, rate * 15 + rate / 2)
        val parts = WholeRecognizer.pieces(samples)
        assertEquals(0, parts.first().first)
        assertEquals(samples.size - 1, parts.last().last)
        for ((a, b) in parts.zipWithNext()) assertEquals(a.last + 1, b.first)
        assertTrue(parts.all { it.last - it.first < rate * 20 })
        assertTrue(parts[1].first in rate * 15..rate * 15 + rate / 2)
    }

    @Test
    fun wordsOfTheUserAsTokens() {
        val hints = VoiceHints(
            listOf("<blk>", "▁小", "▁明", "▁毛", "▁the", "▁K", "u", "ber", "ne", "te", "s", "▁to", "b", "e", "r", "▁"),
        )
        assertEquals("▁小 ▁明", hints.split("小明"))
        assertEquals("▁小 ▁K u ber ne te s ▁明", hints.split("小Kubernetes 明"))
        assertNull(hints.split("小强"))
        assertNull(hints.split("小/明"))
        assertNull(hints.split("Grüße"))
        // Phrases first and stronger; learned words only in Chinese.
        assertEquals(
            "▁小 ▁明 :2.0/▁K u ber ne te s :2.0/▁明 ▁毛 :1.5",
            hints.encode(listOf("小明", "Kubernetes", "明", "小/毛", "小强"), listOf("明毛", "小明", "毛", "the")),
        )
        assertEquals("", hints.encode(emptyList(), emptyList()))
    }

    /** Needs the model and 1.wav of its archive; see docs/ARCHITECTURE.md. */
    @Test
    fun hearsShortAndLongRecordings() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val wav = File(context.filesDir, "voice-test/1.wav")
        assumeTrue(VoiceModel.WHOLE.installed(context) && wav.exists())
        val bytes = wav.readBytes()
        val samples = FloatArray((bytes.size - 44) / 2) {
            ((bytes[45 + 2 * it].toInt() shl 8) or (bytes[44 + 2 * it].toInt() and 255)) / 32768f
        }
        val recognizer = WholeRecognizer.load(VoiceModel.WHOLE.folder(context))!!
        try {
            for (n in listOf(0, 1, 100, 1600, 7999, 8000)) recognizer.recognise(samples.copyOf(n), emptyList(), emptyList())
            val start = SystemClock.uptimeMillis()
            val text = recognizer.recognise(samples, emptyList(), emptyList())
            Log.i("VoiceModelTest", "${samples.size / VoiceInput.RATE} s in ${SystemClock.uptimeMillis() - start} ms: $text")
            assertTrue(text, text.startsWith("这是第一种") && "always" in text)
            val words = List(3000) { "${(0x4e00 + it % 90).toChar()}${(0x5b00 + it % 97).toChar()}" }
            val hinted = recognizer.recognise(samples, listOf("小明", "Kubernetes"), words)
            assertTrue(hinted, hinted.startsWith("这是第一种") && "always" in hinted)
            val minutes = FloatArray(samples.size * 18) { samples[it % samples.size] }
            val long = recognizer.recognise(minutes, listOf("小明"), emptyList())
            assertTrue(long, long.split("什么意思").size > 14)
            assertEquals("", recognizer.recognise(samples, emptyList(), emptyList()) { true })
        } finally {
            recognizer.release()
        }
    }

    @Test
    fun addsOnlyTheMissingMarks() {
        assertEquals("我用 iPhone 3.5 寸的", Punctuator.withoutMarks("我用 iPhone， 3.5 寸的。"))
        assertEquals("好的走吧", Punctuator.withoutMarks("好的， 走吧。 "))
        assertEquals("", Punctuator.withoutMarks("。 "))
        assertEquals("为啥呀？他拉不住， 也不行啊。", Punctuator.merge("为啥呀他拉不住， 也不行啊", "为啥呀？他拉不住也不行啊。"))
        assertEquals("开始 talk about topics.", Punctuator.merge("开始 talk about topics", "开始talk about topics。"))
        assertEquals("hello, how are you?", Punctuator.merge("hello how are you", "hello，how are you？"))
        assertEquals("打 3.5 折吧。", Punctuator.merge("打 3.5 折吧", "打3 . 5折吧。"))
        assertEquals("it's fine today.", Punctuator.merge("it's fine today", "it ， s fine today。"))
        assertEquals("好的", Punctuator.merge("好的", "好的。"))
        assertEquals("在吗？", Punctuator.merge("在吗", "在吗？"))
        assertEquals("不一样的字", Punctuator.merge("不一样的字", "不一样字。"))
    }

    /** Needs the model. */
    @Test
    fun punctuatesAsTheModelSays() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        assumeTrue(VoiceModel.MARKS.installed(context))
        val punctuator = Punctuator.load(VoiceModel.MARKS.folder(context))!!
        try {
            assertEquals("你们很熟悉吗？", punctuator.add("你们很熟悉吗"))
            assertEquals("为啥呀？他拉不住也不行啊。", punctuator.add("为啥呀他拉不住也不行啊"))
            for (text in listOf("", "。", " ", "嗯", "a", "😀", "3.5")) punctuator.add(text)
            val long = "今天天气很好我们一起去公园走走吧".repeat(100)
            val start = SystemClock.uptimeMillis()
            assertEquals(long, punctuator.add(long).filter { it.isLetterOrDigit() })
            Log.i("VoiceModelTest", "marks for ${long.length} characters in ${SystemClock.uptimeMillis() - start} ms")
        } finally {
            punctuator.release()
        }
    }

    @Test
    fun marksWithoutSpaces() {
        assertEquals("这是第一种，第二种 always 什么意思？", VoiceInput.tidy(" 这是第一种， 第二种 always 什么意思？ ", false))
        assertEquals("这是第一种, 第二种 always 什么意思?", VoiceInput.tidy(" 这是第一种， 第二种 always 什么意思？ ", true))
        assertEquals("", VoiceInput.tidy(" ", false))
    }
}
