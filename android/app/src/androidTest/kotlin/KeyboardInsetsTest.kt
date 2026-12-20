package io.github.ccjake.morekeyboard

import android.graphics.Insets
import android.view.View
import android.view.WindowInsets
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith

/** The keyboard leaves room for what the system draws below it. */
@RunWith(AndroidJUnit4::class)
class KeyboardInsetsTest {
    private fun heightWith(insets: WindowInsets?): Int {
        var height = 0
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        instrumentation.runOnMainSync {
            val view = KeyboardView(instrumentation.targetContext)
            if (insets != null) view.dispatchApplyWindowInsets(insets)
            view.measure(
                View.MeasureSpec.makeMeasureSpec(1080, View.MeasureSpec.EXACTLY),
                View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED),
            )
            height = view.measuredHeight
        }
        return height
    }

    private fun bottom(type: Int, px: Int): WindowInsets {
        val inset = Insets.of(0, 0, 0, px)
        return WindowInsets.Builder().setInsets(type, inset).setInsetsIgnoringVisibility(type, inset)
            .setVisible(type, true).build()
    }

    @Test
    fun roomForTheNavigationBar() {
        assertEquals(heightWith(null) + 126, heightWith(bottom(WindowInsets.Type.navigationBars(), 126)))
    }

    /** With gesture navigation the system's "hide" and "switch keyboard" buttons come as captionBar. */
    @Test
    fun roomForTheKeyboardButtons() {
        assertEquals(heightWith(null) + 126, heightWith(bottom(WindowInsets.Type.captionBar(), 126)))
    }

    @Test
    fun nothingWhenNothingIsDrawn() {
        assertEquals(heightWith(null), heightWith(bottom(WindowInsets.Type.navigationBars(), 0)))
    }
}
