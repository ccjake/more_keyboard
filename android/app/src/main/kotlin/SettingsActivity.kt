package io.github.ccjake.morekeyboard

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.content.SharedPreferences
import android.os.Bundle
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.RadioGroup
import android.widget.ScrollView
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast

class SettingsActivity : Activity() {
    private lateinit var heightLabel: TextView
    private lateinit var preview: KeyboardPreview
    private var heightPercent = 100

    private var page = PAGE_MAIN
    private var heightEntry: LinearLayout? = null
    private var englishPunctSwitch: Switch? = null
    private var langZh: CheckBox? = null
    private var langDe: CheckBox? = null
    private var langEn: CheckBox? = null
    private var refreshingLangs = false
    private var previewReady = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        page = intent.getStringExtra(EXTRA_PAGE) ?: PAGE_MAIN
        val pad = pad()
        val root = LinearLayout(this)
        root.orientation = LinearLayout.VERTICAL
        root.setPadding(pad, pad, pad, pad)
        if (page == PAGE_HEIGHT) {
            buildHeightPage(root)
            val frame = android.widget.FrameLayout(this)
            frame.fitsSystemWindows = true
            frame.addView(root)
            refreshFromPrefs()
            setContentView(frame)
            return
        }
        when (page) {
            PAGE_MODIFIER -> buildModifierPage(root)
            else -> buildMainPage(root)
        }
        val scroll = ScrollView(this)
        scroll.fitsSystemWindows = true
        scroll.addView(root)
        refreshFromPrefs()
        setContentView(scroll)
    }

    private fun buildMainPage(root: LinearLayout) {
        root.addView(heading(R.string.settings_keyboard, first = true))
        val height = entry(getString(R.string.settings_height_title), PAGE_HEIGHT)
        heightEntry = height
        root.addView(height)
        root.addView(entry(getString(R.string.settings_modifier_title), PAGE_MODIFIER))
        root.addView(englishPunctRow())
        root.addView(languageBlock())

        root.addView(heading(R.string.setup_layout))
        val stored = KeyboardPrefs.prefs(this)
        val group = RadioGroup(this)
        val qwerty = RadioButton(this)
        qwerty.id = ID_QWERTY
        qwerty.text = getString(R.string.setup_qwerty)
        val qwertz = RadioButton(this)
        qwertz.id = ID_QWERTZ
        qwertz.text = getString(R.string.setup_qwertz)
        group.addView(qwerty)
        group.addView(qwertz)
        val qwertzOn = stored.getString(KeyboardPrefs.KEY_LAYOUT, KeyboardPrefs.LAYOUT_QWERTY) ==
            KeyboardPrefs.LAYOUT_QWERTZ
        if (qwertzOn) qwertz.isChecked = true else qwerty.isChecked = true
        group.setOnCheckedChangeListener { _, checkedId ->
            val value = if (checkedId == ID_QWERTZ) {
                KeyboardPrefs.LAYOUT_QWERTZ
            } else {
                KeyboardPrefs.LAYOUT_QWERTY
            }
            stored.edit().putString(KeyboardPrefs.KEY_LAYOUT, value).apply()
        }
        root.addView(group)

        root.addView(heading(R.string.settings_group))
        val sync = Button(this)
        sync.text = getString(R.string.settings_group_open)
        sync.setOnClickListener { startActivity(Intent(this, SyncActivity::class.java)) }
        root.addView(sync)

        root.addView(heading(R.string.settings_about))
        @Suppress("DEPRECATION")
        val versionName = packageManager.getPackageInfo(packageName, 0).versionName ?: ""
        val version = TextView(this)
        version.text = getString(R.string.settings_version, versionName)
        version.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f)
        val versionColor = TypedValue()
        theme.resolveAttribute(android.R.attr.textColorPrimary, versionColor, true)
        if (versionColor.resourceId != 0) {
            version.setTextColor(getColorStateList(versionColor.resourceId))
        } else {
            version.setTextColor(versionColor.data)
        }
        root.addView(version)
        val about = TextView(this)
        about.text = getString(R.string.settings_about_line)
        about.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
        val aboutColor = TypedValue()
        theme.resolveAttribute(android.R.attr.textColorSecondary, aboutColor, true)
        if (aboutColor.resourceId != 0) {
            about.setTextColor(getColorStateList(aboutColor.resourceId))
        } else {
            about.setTextColor(aboutColor.data)
        }
        root.addView(about)
    }

    /** Candidate languages: a heading-like label, three boxes, and a note. */
    private fun languageBlock(): LinearLayout {
        val block = LinearLayout(this)
        block.orientation = LinearLayout.VERTICAL
        val pad = pad()
        val label = TextView(this)
        label.text = getString(R.string.settings_candidate_languages)
        label.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
        label.paint.isFakeBoldText = true
        label.setPadding(0, pad / 2, 0, pad / 4)
        val labelColor = TypedValue()
        theme.resolveAttribute(android.R.attr.textColorPrimary, labelColor, true)
        if (labelColor.resourceId != 0) {
            label.setTextColor(getColorStateList(labelColor.resourceId))
        } else {
            label.setTextColor(labelColor.data)
        }
        block.addView(label)
        langZh = languageBox(R.string.settings_lang_zh, CandidateLanguage.Chinese)
        langDe = languageBox(R.string.settings_lang_de, CandidateLanguage.German)
        langEn = languageBox(R.string.settings_lang_en, CandidateLanguage.English)
        block.addView(langZh)
        block.addView(langDe)
        block.addView(langEn)
        val hint = TextView(this)
        hint.text = getString(R.string.settings_candidate_languages_note)
        hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
        hint.setPadding(0, 0, 0, pad * 3 / 4)
        val hintColor = TypedValue()
        theme.resolveAttribute(android.R.attr.textColorSecondary, hintColor, true)
        if (hintColor.resourceId != 0) {
            hint.setTextColor(getColorStateList(hintColor.resourceId))
        } else {
            hint.setTextColor(hintColor.data)
        }
        block.addView(hint)
        refreshLanguageBoxes()
        return block
    }

    private fun languageBox(label: Int, language: CandidateLanguage): CheckBox {
        val box = CheckBox(this)
        box.text = getString(label)
        box.setOnCheckedChangeListener { _, on ->
            if (refreshingLangs) return@setOnCheckedChangeListener
            if (!KeyboardPrefs.setLanguage(this, language, on)) {
                refreshingLangs = true
                box.isChecked = true
                refreshingLangs = false
                Toast.makeText(this, R.string.settings_lang_need_one, Toast.LENGTH_SHORT).show()
                return@setOnCheckedChangeListener
            }
            Dictionaries.applyLanguages(this)
        }
        return box
    }

    private fun refreshLanguageBoxes() {
        refreshingLangs = true
        val langs = KeyboardPrefs.languages(this)
        langZh?.isChecked = CandidateLanguage.Chinese in langs
        langDe?.isChecked = CandidateLanguage.German in langs
        langEn?.isChecked = CandidateLanguage.English in langs
        refreshingLangs = false
    }

    /** A row of the main page that opens one of the keyboard pages: its label, then an arrow. */
    private fun entry(label: String, target: String): LinearLayout {
        val row = LinearLayout(this)
        row.orientation = LinearLayout.HORIZONTAL
        row.gravity = Gravity.CENTER_VERTICAL
        val pad = pad()
        row.setPadding(0, pad * 3 / 4, 0, pad * 3 / 4)
        row.isClickable = true
        row.isFocusable = true
        val ripple = TypedValue()
        theme.resolveAttribute(android.R.attr.selectableItemBackground, ripple, true)
        row.setBackgroundResource(ripple.resourceId)
        val color = TypedValue()
        theme.resolveAttribute(android.R.attr.textColorPrimary, color, true)
        val text = TextView(this)
        text.text = label
        text.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f)
        if (color.resourceId != 0) text.setTextColor(getColorStateList(color.resourceId)) else text.setTextColor(color.data)
        text.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        val arrow = TextView(this)
        arrow.text = "›"
        arrow.setTextSize(TypedValue.COMPLEX_UNIT_SP, 22f)
        arrow.importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
        row.addView(text)
        row.addView(arrow)
        row.setOnClickListener {
            startActivity(Intent(this, SettingsActivity::class.java).putExtra(EXTRA_PAGE, target))
        }
        return row
    }

    /** A switch row: the label's parent is the clickable row, as the settings test expects. */
    private fun englishPunctRow(): LinearLayout {
        val block = LinearLayout(this)
        block.orientation = LinearLayout.VERTICAL
        val row = LinearLayout(this)
        row.orientation = LinearLayout.HORIZONTAL
        row.gravity = Gravity.CENTER_VERTICAL
        val pad = pad()
        row.setPadding(0, pad * 3 / 4, 0, pad / 4)
        row.isClickable = true
        row.isFocusable = true
        val ripple = TypedValue()
        theme.resolveAttribute(android.R.attr.selectableItemBackground, ripple, true)
        row.setBackgroundResource(ripple.resourceId)
        val color = TypedValue()
        theme.resolveAttribute(android.R.attr.textColorPrimary, color, true)
        val text = TextView(this)
        text.text = getString(R.string.settings_english_punct)
        text.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f)
        if (color.resourceId != 0) text.setTextColor(getColorStateList(color.resourceId)) else text.setTextColor(color.data)
        text.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        val toggle = Switch(this)
        toggle.isClickable = false
        toggle.isFocusable = false
        toggle.isChecked = KeyboardPrefs.englishPunct(this)
        englishPunctSwitch = toggle
        row.addView(text)
        row.addView(toggle)
        row.setOnClickListener {
            val on = !KeyboardPrefs.englishPunct(this)
            KeyboardPrefs.setEnglishPunct(this, on)
            toggle.isChecked = on
        }
        val hint = TextView(this)
        hint.text = getString(R.string.settings_english_punct_note)
        hint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
        hint.setPadding(0, 0, 0, pad * 3 / 4)
        val hintColor = TypedValue()
        theme.resolveAttribute(android.R.attr.textColorSecondary, hintColor, true)
        if (hintColor.resourceId != 0) {
            hint.setTextColor(getColorStateList(hintColor.resourceId))
        } else {
            hint.setTextColor(hintColor.data)
        }
        block.addView(row)
        block.addView(hint)
        return block
    }

    private var heightField: EditText? = null
    private val heightListener = SharedPreferences.OnSharedPreferenceChangeListener { _, key ->
        if (key == KeyboardPrefs.KEY_HEIGHT) refreshFromPrefs()
    }

    /**
     * The real keyboard, at the bottom where it always is: the field below asks it for the
     * bar above its keys, and dragging that bar changes the height.
     */
    private fun buildHeightPage(root: LinearLayout) {
        title = getString(R.string.settings_height_title)
        root.addView(note(R.string.settings_height_note))
        val heightRow = LinearLayout(this)
        heightRow.orientation = LinearLayout.HORIZONTAL
        heightRow.gravity = Gravity.CENTER_VERTICAL
        heightLabel = TextView(this)
        heightLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18f)
        heightLabel.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        val resetHeight = Button(this)
        resetHeight.text = getString(R.string.settings_reset)
        resetHeight.setOnClickListener {
            KeyboardPrefs.setKeyHeightPercent(this, 100)
            heightField?.let { field -> getSystemService(InputMethodManager::class.java).restartInput(field) }
        }
        heightRow.addView(heightLabel)
        heightRow.addView(resetHeight)
        root.addView(heightRow)

        root.addView(View(this), LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))
        val field = EditText(this)
        field.hint = getString(R.string.settings_height_field)
        field.privateImeOptions = KeyboardPrefs.RESIZE_FIELD
        field.layoutParams = LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,
        )
        root.addView(field)
        heightField = field
        window.setSoftInputMode(
            WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE or
                WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE,
        )
        field.requestFocus()
        KeyboardPrefs.prefs(this).registerOnSharedPreferenceChangeListener(heightListener)
    }

    override fun onDestroy() {
        KeyboardPrefs.prefs(this).unregisterOnSharedPreferenceChangeListener(heightListener)
        super.onDestroy()
    }

    private fun buildModifierPage(root: LinearLayout) {
        title = getString(R.string.settings_modifier_title)
        root.addView(note(R.string.settings_modifier_page_note))
        addPreview(root, clickable = true)
        val resetActions = Button(this)
        resetActions.text = getString(R.string.settings_reset)
        resetActions.setOnClickListener {
            KeyboardPrefs.resetModifierActions(this)
            preview.setActions(KeyboardPrefs.modifierActions(this))
        }
        root.addView(resetActions)
    }

    private fun addPreview(root: LinearLayout, clickable: Boolean) {
        preview = KeyboardPreview(this)
        preview.showActions = clickable
        if (clickable) preview.onLetterClick = { pickAction(it) }
        preview.layoutParams = LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,
        )
        root.addView(preview)
        previewReady = true
    }

    private fun note(text: Int): TextView {
        val view = TextView(this)
        view.text = getString(text)
        view.setPadding(0, 0, 0, pad() / 2)
        return view
    }

    override fun onResume() {
        super.onResume()
        refreshFromPrefs()
    }

    private fun refreshFromPrefs() {
        heightPercent = KeyboardPrefs.keyHeightPercent(this)
        (heightEntry?.getChildAt(0) as? TextView)?.text = getString(R.string.settings_height_entry, heightPercent)
        englishPunctSwitch?.isChecked = KeyboardPrefs.englishPunct(this)
        refreshLanguageBoxes()
        if (::heightLabel.isInitialized) {
            val text = getString(R.string.settings_key_height_value, heightPercent)
            heightLabel.text = text
            heightLabel.contentDescription = text
        }
        if (!previewReady) return
        preview.setKeyHeightPercent(heightPercent)
        preview.setQwertz(
            KeyboardPrefs.prefs(this).getString(KeyboardPrefs.KEY_LAYOUT, KeyboardPrefs.LAYOUT_QWERTY) ==
                KeyboardPrefs.LAYOUT_QWERTZ,
        )
        preview.setActions(KeyboardPrefs.modifierActions(this))
    }

    private fun pickAction(letter: Char) {
        val items = arrayOf(
            getString(R.string.settings_unset),
            getString(R.string.shortcut_select_all),
            getString(R.string.shortcut_copy),
            getString(R.string.shortcut_paste),
            getString(R.string.shortcut_cut),
            getString(R.string.shortcut_undo),
            getString(R.string.shortcut_redo),
            getString(R.string.settings_emoji),
        )
        AlertDialog.Builder(this)
            .setItems(items) { _, which ->
                when (which) {
                    0 -> KeyboardPrefs.setModifierAction(this, letter, null)
                    1 -> KeyboardPrefs.setModifierAction(this, letter, ModifierAction.Command(Shortcut.SelectAll))
                    2 -> KeyboardPrefs.setModifierAction(this, letter, ModifierAction.Command(Shortcut.Copy))
                    3 -> KeyboardPrefs.setModifierAction(this, letter, ModifierAction.Command(Shortcut.Paste))
                    4 -> KeyboardPrefs.setModifierAction(this, letter, ModifierAction.Command(Shortcut.Cut))
                    5 -> KeyboardPrefs.setModifierAction(this, letter, ModifierAction.Command(Shortcut.Undo))
                    6 -> KeyboardPrefs.setModifierAction(this, letter, ModifierAction.Command(Shortcut.Redo))
                    7 -> pickEmoji(letter)
                }
                if (which != 7) preview.setActions(KeyboardPrefs.modifierActions(this))
            }
            .show()
    }

    private fun pickEmoji(letter: Char) {
        val pad = pad()
        val grid = LinearLayout(this)
        grid.orientation = LinearLayout.VERTICAL
        grid.setPadding(pad, pad, pad, pad)
        val emoji = EmojiData.allEmoji()
        var index = 0
        val dialog = AlertDialog.Builder(this).create()
        while (index < emoji.size) {
            val row = LinearLayout(this)
            row.orientation = LinearLayout.HORIZONTAL
            val end = (index + 8).coerceAtMost(emoji.size)
            for (i in index until end) {
                val item = emoji[i]
                val cell = TextView(this)
                cell.text = item
                cell.contentDescription = item
                cell.gravity = Gravity.CENTER
                cell.setTextSize(TypedValue.COMPLEX_UNIT_SP, 22f)
                cell.setPadding(0, pad / 2, 0, pad / 2)
                cell.isClickable = true
                cell.isFocusable = true
                cell.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
                cell.setOnClickListener {
                    KeyboardPrefs.setModifierAction(this, letter, ModifierAction.Emoji(item))
                    preview.setActions(KeyboardPrefs.modifierActions(this))
                    dialog.dismiss()
                }
                row.addView(cell)
            }
            for (i in end until index + 8) {
                val spacer = TextView(this)
                spacer.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
                row.addView(spacer)
            }
            grid.addView(row)
            index += 8
        }
        val scroll = ScrollView(this)
        scroll.addView(grid)
        dialog.setView(scroll)
        dialog.show()
    }

    private fun heading(label: Int, first: Boolean = false): TextView {
        val view = TextView(this)
        view.text = getString(label)
        view.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
        view.paint.isFakeBoldText = true
        val pad = pad()
        view.setPadding(0, if (first) 0 else pad, 0, pad / 2)
        return view
    }

    private fun pad(): Int = (16 * resources.displayMetrics.density).toInt()

    companion object {
        const val EXTRA_PAGE = "page"
        const val PAGE_MAIN = "main"
        const val PAGE_HEIGHT = "height"
        const val PAGE_MODIFIER = "modifier"
        private const val ID_QWERTY = 1
        private const val ID_QWERTZ = 2
    }
}
