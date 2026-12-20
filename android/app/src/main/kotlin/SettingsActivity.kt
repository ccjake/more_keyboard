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
import android.widget.TextView

class SettingsActivity : Activity() {
    private val shortcutLetters = mutableMapOf<Shortcut, TextView>()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val pad = pad()
        val root = LinearLayout(this)
        root.orientation = LinearLayout.VERTICAL
        root.setPadding(pad, pad, pad, pad)

        root.addView(heading(R.string.setup_layout, first = true))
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
        for (shortcut in listOf(Shortcut.SelectAll, Shortcut.Copy, Shortcut.Paste)) {
            root.addView(shortcutRow(shortcut, pad))
        }
        val reset = Button(this)
        reset.text = getString(R.string.settings_reset)
        reset.setOnClickListener {
            KeyboardPrefs.resetShortcuts(this)
            refreshShortcutRows()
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
        refreshShortcutRows()
    }

    override fun onResume() {
        super.onResume()
        refreshShortcutRows()
    }

    private fun shortcutRow(shortcut: Shortcut, pad: Int): LinearLayout {
        val row = LinearLayout(this)
        row.orientation = LinearLayout.HORIZONTAL
        row.gravity = Gravity.CENTER_VERTICAL
        row.isClickable = true
        row.isFocusable = true
        row.setPadding(0, pad / 2, 0, pad / 2)
        val name = TextView(this)
        name.text = getString(shortcutName(shortcut))
        name.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        val letter = TextView(this)
        letter.gravity = Gravity.END
        shortcutLetters[shortcut] = letter
        row.addView(name)
        row.addView(letter)
        row.setOnClickListener { pickLetter(shortcut) }
        return row
    }

    private fun pickLetter(shortcut: Shortcut) {
        val items = Array(26) { i -> ('A' + i).toString() }
        AlertDialog.Builder(this)
            .setItems(items) { _, which ->
                KeyboardPrefs.setShortcut(this, shortcut, 'a' + which)
                refreshShortcutRows()
            }
            .show()
    }

    private fun refreshShortcutRows() {
        val current = KeyboardPrefs.shortcuts(this)
        for ((shortcut, view) in shortcutLetters) {
            view.text = current.getValue(shortcut).uppercaseChar().toString()
        }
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

        fun shortcutName(shortcut: Shortcut): Int = when (shortcut) {
            Shortcut.SelectAll -> R.string.shortcut_select_all
            Shortcut.Copy -> R.string.shortcut_copy
            Shortcut.Paste -> R.string.shortcut_paste
        }
    }
}
