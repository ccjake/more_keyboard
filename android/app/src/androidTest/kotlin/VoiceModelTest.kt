package io.github.ccjake.morekeyboard

import android.util.Base64
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import java.io.IOException
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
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
    fun marksWithoutSpaces() {
        assertEquals("这是第一种，第二种 always 什么意思？", VoiceInput.tidy(" 这是第一种， 第二种 always 什么意思？ ", false))
        assertEquals("这是第一种, 第二种 always 什么意思?", VoiceInput.tidy(" 这是第一种， 第二种 always 什么意思？ ", true))
        assertEquals("", VoiceInput.tidy(" ", false))
    }
}
