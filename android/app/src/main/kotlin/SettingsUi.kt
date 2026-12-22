package io.github.ccjake.morekeyboard

import android.app.Activity
import android.content.res.ColorStateList
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.CompoundButton
import android.widget.LinearLayout
import android.widget.SeekBar
import android.widget.Switch
import android.widget.TextView

/** Cards and rows of the settings pages, in the colours of the Windows settings window. */
class SettingsUi(private val activity: Activity) {
    val theme = Theme.of(activity)

    fun dp(value: Int): Int = (value * activity.resources.displayMetrics.density).toInt()

    /** A small grey title above a card. */
    fun section(label: String): TextView {
        val view = TextView(activity)
        view.text = label
        view.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
        view.setTextColor(theme.secondary)
        view.setPadding(dp(4), dp(16), dp(4), dp(6))
        return view
    }

    /** A white box with a thin border and round corners; rows go inside, with lines between them. */
    fun card(): LinearLayout {
        val card = LinearLayout(activity)
        card.orientation = LinearLayout.VERTICAL
        card.background = theme.round(theme.surface, dp(8).toFloat(), theme.border, maxOf(1, dp(1) / 2))
        card.clipToOutline = true
        return card
    }

    fun addRows(card: LinearLayout, vararg rows: View) {
        for ((i, row) in rows.withIndex()) {
            if (i > 0) card.addView(divider())
            card.addView(row)
        }
    }

    private fun divider(): View {
        val line = View(activity)
        line.setBackgroundColor(theme.border)
        val params = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, maxOf(1, dp(1) / 2))
        params.setMargins(dp(16), 0, 0, 0)
        line.layoutParams = params
        return line
    }

    private fun baseRow(): LinearLayout {
        val row = LinearLayout(activity)
        row.orientation = LinearLayout.HORIZONTAL
        row.gravity = Gravity.CENTER_VERTICAL
        row.minimumHeight = dp(56)
        row.setPadding(dp(16), dp(8), dp(12), dp(8))
        row.isClickable = true
        row.isFocusable = true
        val ripple = TypedValue()
        activity.theme.resolveAttribute(android.R.attr.selectableItemBackground, ripple, true)
        row.setBackgroundResource(ripple.resourceId)
        return row
    }

    private fun label(text: String): TextView {
        val view = TextView(activity)
        view.text = text
        view.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f)
        view.setTextColor(theme.text)
        return view
    }

    /**
     * A row that opens something: the label is its first child, then the value in grey and an arrow.
     * [value] is null for no value.
     */
    fun row(text: String, value: String?, arrow: Boolean = true, click: () -> Unit): LinearLayout {
        val row = baseRow()
        val name = label(text)
        name.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        row.addView(name)
        val shown = TextView(activity)
        shown.text = value ?: ""
        shown.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
        shown.setTextColor(theme.secondary)
        shown.visibility = if (value == null) View.GONE else View.VISIBLE
        row.addView(shown)
        if (arrow) {
            val mark = TextView(activity)
            mark.text = "›"
            mark.setTextSize(TypedValue.COMPLEX_UNIT_SP, 22f)
            mark.setTextColor(theme.secondary)
            mark.setPadding(dp(8), 0, dp(4), dp(2))
            mark.importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
            row.addView(mark)
        }
        row.setOnClickListener { click() }
        return row
    }

    fun setValue(row: LinearLayout, value: String?) {
        val shown = row.getChildAt(1) as TextView
        shown.text = value ?: ""
        shown.visibility = if (value == null) View.GONE else View.VISIBLE
    }

    /**
     * A switch with its title and a grey note under them. The title's parent is the clickable row
     * of title and switch; a click on the note works too.
     */
    fun switchRow(text: String, note: String?, toggle: Switch, click: () -> Unit): LinearLayout {
        val block = baseRow()
        block.orientation = LinearLayout.VERTICAL
        block.gravity = Gravity.NO_GRAVITY
        val row = LinearLayout(activity)
        row.orientation = LinearLayout.HORIZONTAL
        row.gravity = Gravity.CENTER_VERTICAL
        val name = label(text)
        name.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        toggle.isClickable = false
        toggle.isFocusable = false
        tint(toggle)
        row.addView(name)
        row.addView(toggle)
        row.setOnClickListener { click() }
        block.addView(row)
        if (note != null) {
            val line = note(note)
            line.setPadding(0, 0, dp(56), 0)
            block.addView(line)
        }
        block.setOnClickListener { click() }
        return block
    }

    /** A title with the value on the right, a slider from 0 to 100, and a note; [done] when it is let go. */
    fun sliderRow(text: String, note: String, value: Int, shown: (Int) -> String, done: (Int) -> Unit): LinearLayout {
        val block = LinearLayout(activity)
        block.orientation = LinearLayout.VERTICAL
        block.setPadding(dp(16), dp(14), dp(16), dp(12))
        val row = LinearLayout(activity)
        row.orientation = LinearLayout.HORIZONTAL
        row.gravity = Gravity.CENTER_VERTICAL
        val name = label(text)
        name.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        val number = TextView(activity)
        number.text = shown(value)
        number.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
        number.setTextColor(theme.secondary)
        row.addView(name)
        row.addView(number)
        val slider = SeekBar(activity)
        slider.max = 100
        slider.progress = value
        slider.contentDescription = text
        slider.progressTintList = ColorStateList.valueOf(theme.accent)
        slider.thumbTintList = ColorStateList.valueOf(theme.accent)
        slider.progressBackgroundTintList = ColorStateList.valueOf(theme.secondary)
        slider.setPadding(dp(8), dp(12), dp(8), dp(12))
        slider.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            private var dragging = false
            override fun onProgressChanged(bar: SeekBar, progress: Int, fromUser: Boolean) {
                number.text = shown(progress)
                if (fromUser && !dragging) done(progress)  // from the keyboard or a screen reader
            }
            override fun onStartTrackingTouch(bar: SeekBar) {
                dragging = true
            }
            override fun onStopTrackingTouch(bar: SeekBar) {
                dragging = false
                done(bar.progress)
            }
        })
        block.addView(row)
        block.addView(slider)
        block.addView(note(note))
        return block
    }

    /** A grey line of explanation. */
    fun note(text: String): TextView {
        val view = TextView(activity)
        view.text = text
        view.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
        view.setTextColor(theme.secondary)
        view.setPadding(0, dp(2), 0, 0)
        return view
    }

    /** A check box or radio button as a full-width row of a card. */
    fun <T : CompoundButton> choice(button: T, text: String): T {
        button.text = text
        button.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f)
        button.setTextColor(theme.text)
        button.minHeight = dp(56)
        button.setPadding(dp(12), 0, dp(12), 0)
        button.layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)
            .apply { setMargins(dp(12), 0, dp(12), 0) }
        tint(button)
        return button
    }

    private fun tint(button: CompoundButton) {
        val states = arrayOf(intArrayOf(android.R.attr.state_checked), intArrayOf())
        val tint = ColorStateList(states, intArrayOf(theme.accent, theme.secondary))
        button.buttonTintList = tint
        if (button is Switch) {
            button.thumbTintList = ColorStateList(states, intArrayOf(theme.onAccent, if (theme.night) 0xFFBDBDBD.toInt() else 0xFFFFFFFF.toInt()))
            button.trackTintList = ColorStateList(states, intArrayOf(theme.accent, theme.border))
            button.trackTintMode = android.graphics.PorterDuff.Mode.SRC
        }
    }

    /** The page: grey, with the cards 16 dp from the edges. */
    fun page(): LinearLayout {
        val root = LinearLayout(activity)
        root.orientation = LinearLayout.VERTICAL
        root.setPadding(dp(16), 0, dp(16), dp(24))
        return root
    }
}
