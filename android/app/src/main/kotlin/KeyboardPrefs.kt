package io.github.ccjake.morekeyboard

import android.content.Context
import android.content.SharedPreferences

/** [Select]: held or tapped while the modifier is held, moving the modifier finger selects text. */
enum class Shortcut { SelectAll, Copy, Paste, Cut, Undo, Redo, Select }

sealed interface ModifierAction {
    data class Command(val shortcut: Shortcut) : ModifierAction
    data class Emoji(val text: String) : ModifierAction
}

enum class CandidateLanguage { Chinese, German, English }

object KeyboardPrefs {
    const val PREFS = "keyboard"
    const val KEY_LAYOUT = "layout"
    const val LAYOUT_QWERTY = "qwerty"
    const val LAYOUT_QWERTZ = "qwertz"
    const val KEY_HEIGHT = "key_height"
    const val KEY_ENGLISH_PUNCT = "english_punct"
    const val KEY_SHUANGPIN = "shuangpin"
    const val KEY_NUMBER_ROW = "number_row"
    const val KEY_VIBRATION = "vibration"
    const val DEFAULT_VIBRATION = 40
    const val KEY_LANG_ZH = "lang_zh"
    const val KEY_LANG_DE = "lang_de"
    const val KEY_LANG_EN = "lang_en"
    /** privateImeOptions of the field on the height settings page: the keyboard shows its resize bar. */
    const val RESIZE_FIELD = "io.github.ccjake.morekeyboard.resize"
    const val MIN_KEY_HEIGHT = 70
    const val MAX_KEY_HEIGHT = 140
    const val MAX_RECENT_EMOJI = 32

    private const val KEY_SELECT_ALL = "shortcut_select_all"
    private const val KEY_COPY = "shortcut_copy"
    private const val KEY_PASTE = "shortcut_paste"
    private const val KEY_MODIFIER_SET = "modifier_actions_set"
    private const val KEY_SELECT_OFFERED = "modifier_select_offered"
    private const val KEY_DEFAULTS_MOVED = "modifier_defaults_moved"
    private const val KEY_RECENT = "recent_emoji"
    private const val MAX_EMOJI_UNITS = 16

    /** On the left: the modifier key is on the right. */
    val DEFAULT_ACTIONS: Map<Char, ModifierAction> = mapOf(
        'a' to ModifierAction.Command(Shortcut.SelectAll),
        'c' to ModifierAction.Command(Shortcut.Copy),
        'q' to ModifierAction.Command(Shortcut.Select),
        'v' to ModifierAction.Command(Shortcut.Paste),
    )

    /** The defaults up to v0.22.0, and where they are now. */
    private val MOVED_DEFAULTS = listOf(
        Triple('p', Shortcut.SelectAll, 'a'),
        Triple('j', Shortcut.Copy, 'c'),
        Triple('k', Shortcut.Paste, 'v'),
        Triple('l', Shortcut.Select, 'q'),
    )

    fun prefs(context: Context) = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    fun modifierActions(context: Context): Map<Char, ModifierAction> {
        val stored = prefs(context)
        if (!stored.getBoolean(KEY_MODIFIER_SET, false)) {
            val migrated = migrateOldShortcuts(stored)
            if (migrated != null) {
                writeActions(context, migrated)
                return migrated
            }
            return DEFAULT_ACTIONS
        }
        val result = LinkedHashMap<Char, ModifierAction>()
        for (letter in 'a'..'z') {
            val action = decode(stored.getString(letterKey(letter), null)) ?: continue
            result[letter] = action
        }
        if (!stored.getBoolean(KEY_SELECT_OFFERED, false)) {
            // Own actions from before the select key: it goes on its old place L once, if L and the
            // action are free, and from there with the other defaults.
            val select = ModifierAction.Command(Shortcut.Select)
            val editor = stored.edit().putBoolean(KEY_SELECT_OFFERED, true)
            if ('l' !in result && select !in result.values) {
                result['l'] = select
                editor.putString(letterKey('l'), encode(select))
            }
            editor.commit()
        }
        if (!stored.getBoolean(KEY_DEFAULTS_MOVED, false)) {
            val moved = moveDefaults(result)
            writeActions(context, moved)
            return moved
        }
        return result.toSortedMap()
    }

    /** What still is where the old defaults had it goes to its new letter, unless the user has something there. */
    private fun moveDefaults(actions: Map<Char, ModifierAction>): Map<Char, ModifierAction> {
        val result = actions.toMutableMap()
        for ((from, shortcut, to) in MOVED_DEFAULTS) {
            if (result[from] != ModifierAction.Command(shortcut) || to in result) continue
            result.remove(from)
            result[to] = ModifierAction.Command(shortcut)
        }
        return result.toSortedMap()
    }

    fun setModifierAction(context: Context, letter: Char, action: ModifierAction?) {
        val lower = letter.lowercaseChar()
        if (lower !in 'a'..'z') return
        if (action is ModifierAction.Emoji && !validEmoji(action.text)) return
        val current = modifierActions(context).toMutableMap()
        if (action == null) current.remove(lower) else current[lower] = action
        writeActions(context, current)
    }

    fun resetModifierActions(context: Context) {
        writeActions(context, DEFAULT_ACTIONS)
    }

    fun keyHeightPercent(context: Context): Int {
        val stored = prefs(context).getInt(KEY_HEIGHT, 100)
        return stored.coerceIn(MIN_KEY_HEIGHT, MAX_KEY_HEIGHT)
    }

    fun setKeyHeightPercent(context: Context, percent: Int) {
        val clamped = percent.coerceIn(MIN_KEY_HEIGHT, MAX_KEY_HEIGHT)
        prefs(context).edit().putInt(KEY_HEIGHT, clamped).commit()
    }

    /** How strong a key vibrates, 0 (off) to 100. */
    fun vibration(context: Context): Int =
        prefs(context).getInt(KEY_VIBRATION, DEFAULT_VIBRATION).coerceIn(0, 100)

    fun setVibration(context: Context, strength: Int) {
        prefs(context).edit().putInt(KEY_VIBRATION, strength.coerceIn(0, 100)).commit()
    }

    /** A row with the digits above the letters. */
    fun numberRow(context: Context): Boolean = prefs(context).getBoolean(KEY_NUMBER_ROW, false)

    fun setNumberRow(context: Context, on: Boolean) {
        prefs(context).edit().putBoolean(KEY_NUMBER_ROW, on).commit()
    }

    fun englishPunct(context: Context): Boolean =
        prefs(context).getBoolean(KEY_ENGLISH_PUNCT, false)

    fun setEnglishPunct(context: Context, on: Boolean) {
        prefs(context).edit().putBoolean(KEY_ENGLISH_PUNCT, on).commit()
    }

    /** Chinese in Xiaohe double pinyin (小鹤双拼) instead of full pinyin. */
    fun shuangpin(context: Context): Boolean = prefs(context).getBoolean(KEY_SHUANGPIN, false)

    fun setShuangpin(context: Context, on: Boolean) {
        prefs(context).edit().putBoolean(KEY_SHUANGPIN, on).commit()
    }

    /** Never empty: if nothing is on, Chinese and German. */
    fun languages(context: Context): Set<CandidateLanguage> {
        val stored = prefs(context)
        val chosen = LinkedHashSet<CandidateLanguage>()
        if (stored.getBoolean(KEY_LANG_ZH, true)) chosen.add(CandidateLanguage.Chinese)
        if (stored.getBoolean(KEY_LANG_DE, true)) chosen.add(CandidateLanguage.German)
        if (stored.getBoolean(KEY_LANG_EN, false)) chosen.add(CandidateLanguage.English)
        if (chosen.isEmpty()) {
            chosen.add(CandidateLanguage.Chinese)
            chosen.add(CandidateLanguage.German)
        }
        return chosen
    }

    /** False if this would switch off the last language: then nothing is stored. */
    fun setLanguage(context: Context, language: CandidateLanguage, on: Boolean): Boolean {
        if (!on) {
            val current = languages(context)
            if (language in current && current.size == 1) return false
        }
        val key = when (language) {
            CandidateLanguage.Chinese -> KEY_LANG_ZH
            CandidateLanguage.German -> KEY_LANG_DE
            CandidateLanguage.English -> KEY_LANG_EN
        }
        prefs(context).edit().putBoolean(key, on).commit()
        return true
    }

    fun recentEmoji(context: Context): List<String> {
        val raw = prefs(context).getString(KEY_RECENT, null) ?: return emptyList()
        if (raw.isEmpty()) return emptyList()
        return raw.split('\n').filter { it.isNotEmpty() }
    }

    fun rememberEmoji(context: Context, emoji: String) {
        if (emoji.isEmpty()) return
        val next = ArrayList<String>(MAX_RECENT_EMOJI)
        next.add(emoji)
        for (item in recentEmoji(context)) {
            if (item != emoji) next.add(item)
            if (next.size >= MAX_RECENT_EMOJI) break
        }
        prefs(context).edit().putString(KEY_RECENT, next.joinToString("\n")).commit()
    }

    fun clearRecentEmoji(context: Context) {
        prefs(context).edit().remove(KEY_RECENT).commit()
    }

    private fun writeActions(context: Context, actions: Map<Char, ModifierAction>) {
        val editor = prefs(context).edit()
        editor.putBoolean(KEY_MODIFIER_SET, true)
        editor.putBoolean(KEY_SELECT_OFFERED, true)
        editor.putBoolean(KEY_DEFAULTS_MOVED, true)
        for (letter in 'a'..'z') {
            val action = actions[letter]
            if (action == null) editor.remove(letterKey(letter))
            else editor.putString(letterKey(letter), encode(action))
        }
        editor.commit()
    }

    private fun migrateOldShortcuts(stored: SharedPreferences): Map<Char, ModifierAction>? {
        if (!stored.contains(KEY_SELECT_ALL) && !stored.contains(KEY_COPY) && !stored.contains(KEY_PASTE)) {
            return null
        }
        val selectAll = letterOr(stored.getString(KEY_SELECT_ALL, null), 'p')
        val copy = letterOr(stored.getString(KEY_COPY, null), 'j')
        val paste = letterOr(stored.getString(KEY_PASTE, null), 'k')
        val result = LinkedHashMap<Char, ModifierAction>()
        result[selectAll] = ModifierAction.Command(Shortcut.SelectAll)
        result[copy] = ModifierAction.Command(Shortcut.Copy)
        result[paste] = ModifierAction.Command(Shortcut.Paste)
        return moveDefaults(result)
    }

    private fun letterKey(letter: Char): String = "modifier_$letter"

    private fun encode(action: ModifierAction): String = when (action) {
        is ModifierAction.Command -> "cmd:${action.shortcut.name}"
        is ModifierAction.Emoji -> "emoji:${action.text}"
    }

    private fun decode(stored: String?): ModifierAction? {
        if (stored == null) return null
        if (stored.startsWith("cmd:")) {
            val name = stored.substring(4)
            val shortcut = Shortcut.entries.firstOrNull { it.name == name } ?: return null
            return ModifierAction.Command(shortcut)
        }
        if (stored.startsWith("emoji:")) {
            val text = stored.substring(6)
            if (!validEmoji(text)) return null
            return ModifierAction.Emoji(text)
        }
        return null
    }

    private fun validEmoji(text: String): Boolean = text.isNotBlank() && text.length <= MAX_EMOJI_UNITS

    private fun letterOr(stored: String?, fallback: Char): Char {
        val ch = stored?.singleOrNull()?.lowercaseChar() ?: return fallback
        return if (ch in 'a'..'z') ch else fallback
    }
}
