package io.github.ccjake.morekeyboard

import androidx.test.ext.junit.runners.AndroidJUnit4
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class UpdaterTest {
    private fun answer(name: String, url: String, digest: String = "sha256:AB12", size: Long = 1000) = """
        {"tag_name":"v0.11.0","body":"新版本","assets":[
          {"name":"more_keyboard-windows-x64-0.11.0.zip","size":5,"digest":"sha256:00",
           "browser_download_url":"https://github.com/ccjake/multi_keyboard/releases/download/v0.11.0/w.zip"},
          {"name":"$name","size":$size,"digest":"$digest","browser_download_url":"$url"}]}
    """.trimIndent()

    private val good = "https://github.com/ccjake/multi_keyboard/releases/download/v0.11.0/more_keyboard-android-0.11.0.apk"

    @Test
    fun readsTheAndroidPackage() {
        val release = Updater.parse(answer("more_keyboard-android-0.11.0.apk", good))!!
        assertEquals("0.11.0", release.version)
        assertEquals(good, release.url)
        assertEquals(1000L, release.size)
        assertEquals("ab12", release.sha256)
        assertEquals("新版本", release.notes)
        val before = good.replace("multi_keyboard", "more_keyboard")
        assertEquals(before, Updater.parse(answer("more_keyboard-android-0.11.0.apk", before))!!.url)
    }

    @Test
    fun refusesOtherPackages() {
        assertNull(Updater.parse(answer("more_keyboard-android-0.10.0.apk", good)))
        assertNull(Updater.parse(answer("more_keyboard-android-0.11.0.apk", "https://example.com/a.apk")))
        assertNull(Updater.parse(answer("more_keyboard-android-0.11.0.apk", good, digest = "")))
        assertNull(Updater.parse(answer("more_keyboard-android-0.11.0.apk", good, size = 0)))
    }

    @Test
    fun comparesVersions() {
        assertTrue(Updater.isNewer("0.11.0", "0.10.2"))
        assertTrue(Updater.isNewer("0.11.0", "0.9.9"))
        assertTrue(Updater.isNewer("1.0", "0.99.0"))
        assertTrue(Updater.isNewer("0.11.0", "dev"))
        assertFalse(Updater.isNewer("0.11.0", "0.11.0"))
        assertFalse(Updater.isNewer("0.11.0", "0.11.1"))
        assertFalse(Updater.isNewer("weird", "0.1"))
    }
}
