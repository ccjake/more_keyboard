package io.github.ccjake.morekeyboard

import android.content.Context

enum class Shortcut { SelectAll, Copy, Paste }

object KeyboardPrefs {
    const val PREFS = "keyboard"
    const val KEY_LAYOUT = "layout"
    const val LAYOUT_QWERTY = "qwerty"
    const val LAYOUT_QWERTZ = "qwertz"

    private const val KEY_SELECT_ALL = "shortcut_select_all"
    private const val KEY_COPY = "shortcut_copy"
    private const val KEY_PASTE = "shortcut_paste"

    val DEFAULT_SHORTCUTS: Map<Shortcut, Char> = mapOf(Shortcut.SelectAll to 'p', Shortcut.Copy to 'j', Shortcut.Paste to 'k')

    fun prefs(context: Context) = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    fun shortcuts(context: Context): Map<Shortcut, Char> {
        val stored = prefs(context)
        return DEFAULT_SHORTCUTS.mapValues { (shortcut, fallback) ->
            letterOr(stored.getString(prefKey(shortcut), null), fallback)
        }
    }

    fun setShortcut(context: Context, shortcut: Shortcut, letter: Char) {
        val lower = letter.lowercaseChar()
        if (lower !in 'a'..'z') return
        val current = shortcuts(context)
        val previous = current.getValue(shortcut)
        if (previous == lower) return
        val editor = prefs(context).edit()
        val occupant = current.entries.firstOrNull { it.key != shortcut && it.value == lower }?.key
        if (occupant != null) editor.putString(prefKey(occupant), previous.toString())
        editor.putString(prefKey(shortcut), lower.toString())
        editor.commit()
    }

    fun resetShortcuts(context: Context) {
        val editor = prefs(context).edit()
        for ((shortcut, letter) in DEFAULT_SHORTCUTS) editor.putString(prefKey(shortcut), letter.toString())
        editor.commit()
    }

    private fun prefKey(shortcut: Shortcut): String = when (shortcut) {
        Shortcut.SelectAll -> KEY_SELECT_ALL
        Shortcut.Copy -> KEY_COPY
        Shortcut.Paste -> KEY_PASTE
    }

    private fun letterOr(stored: String?, fallback: Char): Char {
        val ch = stored?.singleOrNull()?.lowercaseChar() ?: return fallback
        return if (ch in 'a'..'z') ch else fallback
    }
}
