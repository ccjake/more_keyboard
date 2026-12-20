package io.github.ccjake.morekeyboard

import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class PrefsTest {
    private val context = InstrumentationRegistry.getInstrumentation().targetContext

    @After
    fun reset() = KeyboardPrefs.resetShortcuts(context)

    @Test
    fun defaults() {
        KeyboardPrefs.resetShortcuts(context)
        assertEquals(
            mapOf(Shortcut.SelectAll to 'p', Shortcut.Copy to 'j', Shortcut.Paste to 'k'),
            KeyboardPrefs.shortcuts(context),
        )
    }

    @Test
    fun aLetterIsUsedOnlyOnce() {
        KeyboardPrefs.setShortcut(context, Shortcut.Copy, 'c')
        assertEquals('c', KeyboardPrefs.shortcuts(context)[Shortcut.Copy])
        // Taking a letter that another shortcut has: the two swap.
        KeyboardPrefs.setShortcut(context, Shortcut.Paste, 'c')
        assertEquals(mapOf(Shortcut.SelectAll to 'p', Shortcut.Copy to 'k', Shortcut.Paste to 'c'), KeyboardPrefs.shortcuts(context))
        // Capitals and other characters are not letters of the keyboard.
        KeyboardPrefs.setShortcut(context, Shortcut.SelectAll, 'A')
        assertEquals('a', KeyboardPrefs.shortcuts(context)[Shortcut.SelectAll])
        KeyboardPrefs.setShortcut(context, Shortcut.SelectAll, '1')
        assertEquals('a', KeyboardPrefs.shortcuts(context)[Shortcut.SelectAll])
    }
}
