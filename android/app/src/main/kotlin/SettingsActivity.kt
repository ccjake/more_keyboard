package io.github.ccjake.morekeyboard

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.RectF
import android.os.Bundle
import android.util.TypedValue
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.widget.Button
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.RadioGroup
import android.widget.ScrollView
import android.widget.TextView
import kotlin.math.roundToInt

class SettingsActivity : Activity() {
    private lateinit var heightLabel: TextView
    private lateinit var preview: KeyboardPreview
    private var heightPercent = 100
    private var dragStartPercent = 100
    private var dragStartY = 0f

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val pad = pad()
        val root = LinearLayout(this)
        root.orientation = LinearLayout.VERTICAL
        root.setPadding(pad, pad, pad, pad)

        root.addView(heading(R.string.settings_keyboard, first = true))
        val note = TextView(this)
        note.text = getString(R.string.settings_keyboard_note)
        note.setPadding(0, 0, 0, pad / 2)
        root.addView(note)

        val heightRow = LinearLayout(this)
        heightRow.orientation = LinearLayout.HORIZONTAL
        heightRow.gravity = Gravity.CENTER_VERTICAL
        heightLabel = TextView(this)
        heightLabel.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        val resetHeight = Button(this)
        resetHeight.text = getString(R.string.settings_reset)
        resetHeight.setOnClickListener {
            KeyboardPrefs.setKeyHeightPercent(this, 100)
            applyHeight(100)
        }
        heightRow.addView(heightLabel)
        heightRow.addView(resetHeight)
        root.addView(heightRow)

        val handle = HeightHandle(this)
        handle.contentDescription = getString(R.string.settings_height_handle)
        handle.layoutParams = LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            (28 * resources.displayMetrics.density).toInt(),
        )
        root.addView(handle)

        preview = KeyboardPreview(this)
        preview.onLetterClick = { pickAction(it) }
        preview.layoutParams = LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,
        )
        root.addView(preview)

        val resetActions = Button(this)
        resetActions.text = getString(R.string.settings_reset)
        resetActions.setOnClickListener {
            KeyboardPrefs.resetModifierActions(this)
            preview.setActions(KeyboardPrefs.modifierActions(this))
        }
        root.addView(resetActions)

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
            preview.setQwertz(checkedId == ID_QWERTZ)
        }
        root.addView(group)

        root.addView(heading(R.string.settings_group))
        val sync = Button(this)
        sync.text = getString(R.string.settings_group_open)
        sync.setOnClickListener { startActivity(Intent(this, SyncActivity::class.java)) }
        root.addView(sync)

        val scroll = ScrollView(this)
        scroll.fitsSystemWindows = true
        scroll.addView(root)
        refreshFromPrefs()
        setContentView(scroll)
    }

    override fun onResume() {
        super.onResume()
        if (::preview.isInitialized) refreshFromPrefs()
    }

    private fun refreshFromPrefs() {
        heightPercent = KeyboardPrefs.keyHeightPercent(this)
        applyHeight(heightPercent)
        preview.setQwertz(
            KeyboardPrefs.prefs(this).getString(KeyboardPrefs.KEY_LAYOUT, KeyboardPrefs.LAYOUT_QWERTY) ==
                KeyboardPrefs.LAYOUT_QWERTZ,
        )
        preview.setActions(KeyboardPrefs.modifierActions(this))
    }

    private fun applyHeight(percent: Int) {
        heightPercent = percent.coerceIn(KeyboardPrefs.MIN_KEY_HEIGHT, KeyboardPrefs.MAX_KEY_HEIGHT)
        val text = getString(R.string.settings_key_height_value, heightPercent)
        heightLabel.text = text
        heightLabel.contentDescription = text
        preview.setKeyHeightPercent(heightPercent)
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

    private fun steppedPercent(raw: Float): Int {
        val stepped = (raw / HEIGHT_STEP).roundToInt() * HEIGHT_STEP
        return stepped.coerceIn(KeyboardPrefs.MIN_KEY_HEIGHT, KeyboardPrefs.MAX_KEY_HEIGHT)
    }

    private inner class HeightHandle(context: android.content.Context) : View(context) {
        private val fill = Paint(Paint.ANTI_ALIAS_FLAG)
        private val grip = RectF()

        init {
            isClickable = true
            isFocusable = true
            importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_YES
            setWillNotDraw(false)
        }

        override fun onDraw(canvas: Canvas) {
            val night = (resources.configuration.uiMode and android.content.res.Configuration.UI_MODE_NIGHT_MASK) ==
                android.content.res.Configuration.UI_MODE_NIGHT_YES
            fill.color = if (night) 0xFF2A2A2A.toInt() else 0xFFD5D5D5.toInt()
            canvas.drawRect(0f, 0f, width.toFloat(), height.toFloat(), fill)
            val gripWidth = 36 * resources.displayMetrics.density
            val gripHeight = 4 * resources.displayMetrics.density
            val left = (width - gripWidth) / 2f
            val top = (height - gripHeight) / 2f
            grip.set(left, top, left + gripWidth, top + gripHeight)
            fill.color = if (night) 0xFFB0B0B0.toInt() else 0xFF666666.toInt()
            canvas.drawRoundRect(grip, gripHeight / 2f, gripHeight / 2f, fill)
        }

        override fun onTouchEvent(event: MotionEvent): Boolean {
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    parent.requestDisallowInterceptTouchEvent(true)
                    dragStartY = event.rawY
                    dragStartPercent = heightPercent
                    return true
                }
                MotionEvent.ACTION_MOVE -> {
                    parent.requestDisallowInterceptTouchEvent(true)
                    val dy = event.rawY - dragStartY
                    val span = 4f * 52f * resources.displayMetrics.density
                    val raw = dragStartPercent - dy / span * 100f
                    applyHeight(steppedPercent(raw))
                    return true
                }
                MotionEvent.ACTION_UP -> {
                    KeyboardPrefs.setKeyHeightPercent(this@SettingsActivity, heightPercent)
                    return true
                }
                MotionEvent.ACTION_CANCEL -> {
                    applyHeight(KeyboardPrefs.keyHeightPercent(this@SettingsActivity))
                    return true
                }
            }
            return super.onTouchEvent(event)
        }
    }

    private companion object {
        const val ID_QWERTY = 1
        const val ID_QWERTZ = 2
        const val HEIGHT_STEP = 5
    }
}
