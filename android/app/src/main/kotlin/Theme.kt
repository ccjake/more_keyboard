package io.github.ccjake.morekeyboard

import android.content.Context
import android.content.res.Configuration
import android.graphics.drawable.GradientDrawable

/** The colours of the keyboard and the settings, the same as in the Windows candidate bar and settings. */
class Theme private constructor(val night: Boolean) {
    val accent = 0xFF2F6FED.toInt()
    val accentPressed = 0xFF2559C4.toInt()
    val onAccent = 0xFFFFFFFF.toInt()
    /** Behind the cards of the settings, and behind the keys. */
    val page = if (night) 0xFF1F1F1F.toInt() else 0xFFF3F4F6.toInt()
    /** Cards, letter keys. */
    val surface = if (night) 0xFF2B2B2B.toInt() else 0xFFFFFFFF.toInt()
    val text = if (night) 0xFFF2F2F2.toInt() else 0xFF1F1F1F.toInt()
    val secondary = if (night) 0xFF9A9A9A.toInt() else 0xFF808080.toInt()
    val dim = if (night) 0xFF707070.toInt() else 0xFFB0B0B0.toInt()
    val border = if (night) 0xFF454545.toInt() else 0xFFD9D9D9.toInt()
    /** Buttons in the settings. */
    val control = if (night) 0xFF3A3A3A.toInt() else 0xFFF3F4F6.toInt()
    /** Keys that do something else than type: shift, backspace, the page keys. */
    val functionKey = if (night) 0xFF3A3A3A.toInt() else 0xFFDDE1E7.toInt()
    val pressed = if (night) 0xFF505050.toInt() else 0xFFC9CED6.toInt()
    /** Behind the keys of the keyboard. */
    val keyboard = if (night) 0xFF1A1A1A.toInt() else 0xFFE9EBEF.toInt()
    /** A pale accent: chosen pieces, the active tab, a held modifier. */
    val accentSoft = if (night) 0xFF243A66.toInt() else 0xFFDCE6FC.toInt()

    fun round(color: Int, radiusPx: Float, strokeColor: Int = 0, strokePx: Int = 0): GradientDrawable =
        GradientDrawable().apply {
            setColor(color)
            cornerRadius = radiusPx
            if (strokePx > 0) setStroke(strokePx, strokeColor)
        }

    companion object {
        private val day = Theme(false)
        private val dark = Theme(true)

        fun of(night: Boolean): Theme = if (night) dark else day

        fun of(context: Context): Theme = of(
            (context.resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK) ==
                Configuration.UI_MODE_NIGHT_YES,
        )
    }
}
