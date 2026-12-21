package io.github.ccjake.morekeyboard

import android.content.Context
import android.content.res.Configuration
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.RectF
import android.view.View
import android.widget.LinearLayout

/** Letter-row preview used by the settings screen. */
internal class KeyboardPreview(context: Context) : LinearLayout(context) {
    var onLetterClick: ((Char) -> Unit)? = null
    /** False on the height page: plain keys, no modifier functions. */
    var showActions = true
        set(value) {
            field = value
            refreshKeys()
        }

    private val keys = ArrayList<PreviewKey>()
    private var qwertz = false
    private var keyHeightPercent = 100
    private var actions: Map<Char, ModifierAction> = emptyMap()
    private var night = false

    init {
        orientation = VERTICAL
        refreshFromPrefs()
    }

    fun setQwertz(enabled: Boolean) {
        if (qwertz == enabled) return
        qwertz = enabled
        rebuild()
    }

    fun setKeyHeightPercent(percent: Int) {
        keyHeightPercent = percent.coerceIn(KeyboardPrefs.MIN_KEY_HEIGHT, KeyboardPrefs.MAX_KEY_HEIGHT)
        applyHeights()
    }

    fun setActions(map: Map<Char, ModifierAction>) {
        actions = map.mapKeys { it.key.lowercaseChar() }
        refreshKeys()
    }

    fun refreshFromPrefs() {
        val stored = KeyboardPrefs.prefs(context)
        qwertz = stored.getString(KeyboardPrefs.KEY_LAYOUT, KeyboardPrefs.LAYOUT_QWERTY) ==
            KeyboardPrefs.LAYOUT_QWERTZ
        keyHeightPercent = KeyboardPrefs.keyHeightPercent(context)
        actions = KeyboardPrefs.modifierActions(context)
        rebuild()
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        rebuild()
    }

    private fun rebuild() {
        night = (resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK) ==
            Configuration.UI_MODE_NIGHT_YES
        setBackgroundColor(if (night) 0xFF1C1C1C.toInt() else 0xFFE6E6E6.toInt())
        removeAllViews()
        keys.clear()
        val height = keyHeight()
        addLetterRow(if (qwertz) ROW1_QWERTZ else ROW1_QWERTY, insetEnds = false, height)
        addLetterRow(ROW2, insetEnds = true, height)
        addThirdRow(if (qwertz) ROW3_QWERTZ else ROW3, height)
        refreshKeys()
    }

    private fun addLetterRow(letters: String, insetEnds: Boolean, height: Int) {
        val row = row(height)
        for (i in letters.indices) {
            val wide = insetEnds && (i == 0 || i == letters.lastIndex)
            addKey(row, letters[i], if (wide) 1.5f else 1f, wideLeft = insetEnds && i == 0, wideRight = insetEnds && i == letters.lastIndex, height)
        }
    }

    private fun addThirdRow(letters: String, height: Int) {
        val row = row(height)
        addSpacer(row, 1.5f, height)
        for (ch in letters) addKey(row, ch, 1f, wideLeft = false, wideRight = false, height)
        addSpacer(row, 1.5f, height)
    }

    private fun addKey(
        row: LinearLayout,
        letter: Char,
        weight: Float,
        wideLeft: Boolean,
        wideRight: Boolean,
        height: Int,
    ) {
        val key = PreviewKey(context)
        key.letter = letter
        key.wideLeft = wideLeft
        key.wideRight = wideRight
        key.owner = this
        key.layoutParams = LayoutParams(0, height, weight)
        key.setOnClickListener { onLetterClick?.invoke(letter) }
        key.isClickable = onLetterClick != null
        row.addView(key)
        keys.add(key)
    }

    private fun addSpacer(row: LinearLayout, weight: Float, height: Int) {
        row.addView(View(context), LayoutParams(0, height, weight))
    }

    private fun row(height: Int): LinearLayout {
        val row = LinearLayout(context)
        row.orientation = HORIZONTAL
        addView(row, LayoutParams(LayoutParams.MATCH_PARENT, height))
        return row
    }

    private fun applyHeights() {
        val height = keyHeight()
        for (i in 0 until childCount) {
            val row = getChildAt(i)
            val rowParams = row.layoutParams
            rowParams.height = height
            row.layoutParams = rowParams
            if (row is LinearLayout) {
                for (j in 0 until row.childCount) {
                    val child = row.getChildAt(j)
                    val params = child.layoutParams
                    params.height = height
                    child.layoutParams = params
                }
            }
        }
        requestLayout()
    }

    private fun refreshKeys() {
        for (key in keys) {
            val action = if (showActions) actions[key.letter] else null
            key.actionText = actionLabel(action)
            val shown = key.letter.uppercaseChar().toString()
            val actionName = key.actionText.ifEmpty { context.getString(R.string.settings_unset) }
            key.contentDescription = context.getString(R.string.settings_preview_key, shown, actionName)
            key.invalidate()
        }
    }

    private fun actionLabel(action: ModifierAction?): String = when (action) {
        null -> ""
        is ModifierAction.Command -> context.getString(shortcutName(action.shortcut))
        is ModifierAction.Emoji -> action.text
    }

    internal fun keyHeight(): Int = dp(52) * keyHeightPercent / 100

    internal fun isNight(): Boolean = night

    internal fun dp(value: Int): Int = (value * resources.displayMetrics.density).toInt()

    private fun shortcutName(shortcut: Shortcut): Int = when (shortcut) {
        Shortcut.SelectAll -> R.string.shortcut_select_all
        Shortcut.Copy -> R.string.shortcut_copy
        Shortcut.Paste -> R.string.shortcut_paste
        Shortcut.Cut -> R.string.shortcut_cut
        Shortcut.Undo -> R.string.shortcut_undo
        Shortcut.Redo -> R.string.shortcut_redo
    }

    private class PreviewKey(context: Context) : View(context) {
        var owner: KeyboardPreview? = null
        var letter = 'a'
        var actionText = ""
        var wideLeft = false
        var wideRight = false

        private val fill = Paint(Paint.ANTI_ALIAS_FLAG)
        private val letterPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val actionPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val rect = RectF()

        init {
            isClickable = true
            isFocusable = true
            importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_YES
            setWillNotDraw(false)
        }

        override fun onDraw(canvas: Canvas) {
            val owner = owner ?: return
            val inset = owner.dp(3).toFloat()
            val left = if (wideLeft) width / 3f + inset else inset
            val right = if (wideRight) width * 2f / 3f - inset else width - inset
            rect.set(left, inset, right, height - inset)
            val night = owner.isNight()
            val hasAction = actionText.isNotEmpty()
            fill.color = when {
                hasAction && night -> 0xFF4A6274.toInt()
                hasAction -> 0xFFB7C9D6.toInt()
                night -> 0xFF3A3A3A.toInt()
                else -> 0xFFFFFFFF.toInt()
            }
            canvas.drawRoundRect(rect, owner.dp(6).toFloat(), owner.dp(6).toFloat(), fill)
            val midX = (left + right) / 2f
            letterPaint.color = if (night) 0xFFF2F2F2.toInt() else 0xFF1A1A1A.toInt()
            letterPaint.textAlign = Paint.Align.CENTER
            letterPaint.textSize = owner.dp(18).toFloat()
            actionPaint.color = if (night) 0xFFD0D0D0.toInt() else 0xFF333333.toInt()
            actionPaint.textAlign = Paint.Align.CENTER
            actionPaint.textSize = owner.dp(9).toFloat()
            val letterY = if (hasAction) {
                height * 0.42f - (letterPaint.descent() + letterPaint.ascent()) / 2f
            } else {
                height / 2f - (letterPaint.descent() + letterPaint.ascent()) / 2f
            }
            canvas.drawText(letter.uppercaseChar().toString(), midX, letterY, letterPaint)
            if (hasAction) {
                val actionY = height * 0.72f - (actionPaint.descent() + actionPaint.ascent()) / 2f
                canvas.drawText(actionText, midX, actionY, actionPaint)
            }
        }
    }

    private companion object {
        const val ROW1_QWERTY = "qwertyuiop"
        const val ROW1_QWERTZ = "qwertzuiop"
        const val ROW2 = "asdfghjkl"
        const val ROW3 = "zxcvbnm"
        const val ROW3_QWERTZ = "yxcvbnm"
    }
}
