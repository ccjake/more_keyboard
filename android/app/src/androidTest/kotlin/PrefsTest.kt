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
    fun reset() {
        KeyboardPrefs.resetModifierActions(context)
        KeyboardPrefs.setKeyHeightPercent(context, 100)
        KeyboardPrefs.setLanguage(context, CandidateLanguage.Chinese, true)
        KeyboardPrefs.setLanguage(context, CandidateLanguage.German, true)
        KeyboardPrefs.setLanguage(context, CandidateLanguage.English, false)
    }

    @Test
    fun oneLanguageStaysOn() {
        KeyboardPrefs.prefs(context).edit().remove("lang_zh").remove("lang_de").remove("lang_en").commit()
        assertEquals(setOf(CandidateLanguage.Chinese, CandidateLanguage.German), KeyboardPrefs.languages(context))
        assertEquals(true, KeyboardPrefs.setLanguage(context, CandidateLanguage.English, true))
        assertEquals(true, KeyboardPrefs.setLanguage(context, CandidateLanguage.Chinese, false))
        assertEquals(true, KeyboardPrefs.setLanguage(context, CandidateLanguage.German, false))
        assertEquals(false, KeyboardPrefs.setLanguage(context, CandidateLanguage.English, false))
        assertEquals(setOf(CandidateLanguage.English), KeyboardPrefs.languages(context))
    }

    @Test
    fun defaults() {
        KeyboardPrefs.resetModifierActions(context)
        assertEquals(
            mapOf(
                'a' to ModifierAction.Command(Shortcut.SelectAll),
                'c' to ModifierAction.Command(Shortcut.Copy),
                'v' to ModifierAction.Command(Shortcut.Paste),
                'q' to ModifierAction.Command(Shortcut.Select),
            ),
            KeyboardPrefs.modifierActions(context),
        )
        assertEquals(100, KeyboardPrefs.keyHeightPercent(context))
    }

    @Test
    fun anyLetterTakesAnAction() {
        KeyboardPrefs.setModifierAction(context, 'X', ModifierAction.Command(Shortcut.Cut))
        KeyboardPrefs.setModifierAction(context, 'e', ModifierAction.Emoji("👍"))
        // The same action may sit on two letters.
        KeyboardPrefs.setModifierAction(context, 'd', ModifierAction.Command(Shortcut.Copy))
        // Not letters of the keyboard, or an empty emoji: ignored.
        KeyboardPrefs.setModifierAction(context, '1', ModifierAction.Command(Shortcut.Undo))
        KeyboardPrefs.setModifierAction(context, 'f', ModifierAction.Emoji(" "))
        // null takes the action away.
        KeyboardPrefs.setModifierAction(context, 'a', null)
        assertEquals(
            mapOf(
                'x' to ModifierAction.Command(Shortcut.Cut),
                'e' to ModifierAction.Emoji("👍"),
                'd' to ModifierAction.Command(Shortcut.Copy),
                'c' to ModifierAction.Command(Shortcut.Copy),
                'v' to ModifierAction.Command(Shortcut.Paste),
                'q' to ModifierAction.Command(Shortcut.Select),
            ),
            KeyboardPrefs.modifierActions(context),
        )
    }

    @Test
    fun ownActionsGetTheSelectKeyOnce() {
        // Actions set before the select key existed: it comes once, if L is free.
        val stored = KeyboardPrefs.prefs(context)
        stored.edit().clear().putBoolean("modifier_actions_set", true).putString("modifier_p", "cmd:Copy").commit()
        assertEquals(
            mapOf('q' to ModifierAction.Command(Shortcut.Select), 'p' to ModifierAction.Command(Shortcut.Copy)),
            KeyboardPrefs.modifierActions(context),
        )
        KeyboardPrefs.setModifierAction(context, 'q', null)
        assertEquals(mapOf('p' to ModifierAction.Command(Shortcut.Copy)), KeyboardPrefs.modifierActions(context))
        KeyboardPrefs.resetModifierActions(context)
    }

    @Test
    fun oldDefaultsMoveToTheLeftOnce() {
        fun store(vararg actions: Pair<Char, String>) {
            val editor = KeyboardPrefs.prefs(context).edit().clear()
                .putBoolean("modifier_actions_set", true).putBoolean("modifier_select_offered", true)
            for ((letter, action) in actions) editor.putString("modifier_$letter", action)
            editor.commit()
        }
        // The old defaults, stored as they were.
        store('p' to "cmd:SelectAll", 'j' to "cmd:Copy", 'k' to "cmd:Paste", 'l' to "cmd:Select")
        assertEquals(KeyboardPrefs.DEFAULT_ACTIONS, KeyboardPrefs.modifierActions(context))
        // Own keys stay: C has an emoji, so copying stays on J; P was given something else.
        store('p' to "cmd:Undo", 'j' to "cmd:Copy", 'k' to "cmd:Paste", 'c' to "emoji:👍", 'x' to "cmd:Cut")
        val own = mapOf(
            'p' to ModifierAction.Command(Shortcut.Undo),
            'j' to ModifierAction.Command(Shortcut.Copy),
            'v' to ModifierAction.Command(Shortcut.Paste),
            'c' to ModifierAction.Emoji("👍"),
            'x' to ModifierAction.Command(Shortcut.Cut),
        )
        assertEquals(own, KeyboardPrefs.modifierActions(context))
        // Put back on K by hand afterwards, it stays there.
        KeyboardPrefs.setModifierAction(context, 'v', null)
        KeyboardPrefs.setModifierAction(context, 'k', ModifierAction.Command(Shortcut.Paste))
        assertEquals(ModifierAction.Command(Shortcut.Paste), KeyboardPrefs.modifierActions(context)['k'])
        assertEquals(null, KeyboardPrefs.modifierActions(context)['v'])
    }

    @Test
    fun keyHeightStaysInRange() {
        KeyboardPrefs.setKeyHeightPercent(context, 120)
        assertEquals(120, KeyboardPrefs.keyHeightPercent(context))
        KeyboardPrefs.setKeyHeightPercent(context, 10)
        assertEquals(KeyboardPrefs.MIN_KEY_HEIGHT, KeyboardPrefs.keyHeightPercent(context))
        KeyboardPrefs.setKeyHeightPercent(context, 500)
        assertEquals(KeyboardPrefs.MAX_KEY_HEIGHT, KeyboardPrefs.keyHeightPercent(context))
    }
}
