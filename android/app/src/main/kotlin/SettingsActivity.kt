package io.github.ccjake.morekeyboard

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.os.Bundle
import android.util.TypedValue
import android.view.Gravity
import android.view.ViewGroup
import android.widget.Button
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.RadioGroup
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.TextView

class SettingsActivity : Activity() {
    private val actionViews = mutableMapOf<Char, TextView>()
    private lateinit var heightLabel: TextView
    private lateinit var heightSeek: SeekBar

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val pad = pad()
        val root = LinearLayout(this)
        root.orientation = LinearLayout.VERTICAL
        root.setPadding(pad, pad, pad, pad)

        root.addView(heading(R.string.settings_key_height, first = true))
        heightLabel = TextView(this)
        heightLabel.setPadding(0, 0, 0, pad / 2)
        root.addView(heightLabel)
        heightSeek = SeekBar(this)
        heightSeek.max = (KeyboardPrefs.MAX_KEY_HEIGHT - KeyboardPrefs.MIN_KEY_HEIGHT) / HEIGHT_STEP
        heightSeek.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(seekBar: SeekBar?, progress: Int, fromUser: Boolean) {
                showHeight(percentOf(progress))
            }

            override fun onStartTrackingTouch(seekBar: SeekBar?) {}

            override fun onStopTrackingTouch(seekBar: SeekBar?) {
                KeyboardPrefs.setKeyHeightPercent(this@SettingsActivity, percentOf(heightSeek.progress))
            }
        })
        root.addView(heightSeek)
        val resetHeight = Button(this)
        resetHeight.text = getString(R.string.settings_reset)
        resetHeight.setOnClickListener {
            KeyboardPrefs.setKeyHeightPercent(this, 100)
            refreshHeight()
        }
        root.addView(resetHeight)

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
        if (stored.getString(KeyboardPrefs.KEY_LAYOUT, KeyboardPrefs.LAYOUT_QWERTY) ==
            KeyboardPrefs.LAYOUT_QWERTZ
        ) {
            qwertz.isChecked = true
        } else {
            qwerty.isChecked = true
        }
        group.setOnCheckedChangeListener { _, checkedId ->
            val value = if (checkedId == ID_QWERTZ) {
                KeyboardPrefs.LAYOUT_QWERTZ
            } else {
                KeyboardPrefs.LAYOUT_QWERTY
            }
            stored.edit().putString(KeyboardPrefs.KEY_LAYOUT, value).apply()
        }
        root.addView(group)

        root.addView(heading(R.string.settings_modifier))
        val note = TextView(this)
        note.text = getString(R.string.settings_modifier_note)
        note.setPadding(0, 0, 0, pad / 2)
        root.addView(note)
        for (letter in 'A'..'Z') {
            root.addView(actionRow(letter, pad))
        }
        val reset = Button(this)
        reset.text = getString(R.string.settings_reset)
        reset.setOnClickListener {
            KeyboardPrefs.resetModifierActions(this)
            refreshActionRows()
        }
        root.addView(reset)

        root.addView(heading(R.string.settings_group))
        val sync = Button(this)
        sync.text = getString(R.string.settings_group_open)
        sync.setOnClickListener { startActivity(Intent(this, SyncActivity::class.java)) }
        root.addView(sync)

        val scroll = ScrollView(this)
        scroll.fitsSystemWindows = true
        scroll.addView(root)
        setContentView(scroll)
        refreshHeight()
        refreshActionRows()
    }

    override fun onResume() {
        super.onResume()
        refreshHeight()
        refreshActionRows()
    }

    private fun actionRow(letter: Char, pad: Int): LinearLayout {
        val row = LinearLayout(this)
        row.orientation = LinearLayout.HORIZONTAL
        row.gravity = Gravity.CENTER_VERTICAL
        row.isClickable = true
        row.isFocusable = true
        row.setPadding(0, pad / 2, 0, pad / 2)
        val name = TextView(this)
        name.text = letter.toString()
        name.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        val action = TextView(this)
        action.gravity = Gravity.END
        actionViews[letter.lowercaseChar()] = action
        row.addView(name)
        row.addView(action)
        row.setOnClickListener { pickAction(letter.lowercaseChar()) }
        return row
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
                if (which != 7) refreshActionRows()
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
                    refreshActionRows()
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

    private fun refreshActionRows() {
        val current = KeyboardPrefs.modifierActions(this)
        for ((letter, view) in actionViews) {
            view.text = actionLabel(current[letter])
        }
    }

    private fun actionLabel(action: ModifierAction?): String = when (action) {
        null -> getString(R.string.settings_unset)
        is ModifierAction.Command -> getString(shortcutName(action.shortcut))
        is ModifierAction.Emoji -> action.text
    }

    private fun refreshHeight() {
        val percent = KeyboardPrefs.keyHeightPercent(this)
        heightSeek.progress = (percent - KeyboardPrefs.MIN_KEY_HEIGHT) / HEIGHT_STEP
        showHeight(percent)
    }

    private fun showHeight(percent: Int) {
        heightLabel.text = getString(R.string.settings_key_height_value, percent)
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

    private companion object {
        const val ID_QWERTY = 1
        const val ID_QWERTZ = 2
        const val HEIGHT_STEP = 5

        fun percentOf(progress: Int): Int =
            KeyboardPrefs.MIN_KEY_HEIGHT + progress * HEIGHT_STEP

        fun shortcutName(shortcut: Shortcut): Int = when (shortcut) {
            Shortcut.SelectAll -> R.string.shortcut_select_all
            Shortcut.Copy -> R.string.shortcut_copy
            Shortcut.Paste -> R.string.shortcut_paste
            Shortcut.Cut -> R.string.shortcut_cut
            Shortcut.Undo -> R.string.shortcut_undo
            Shortcut.Redo -> R.string.shortcut_redo
        }
    }
}
