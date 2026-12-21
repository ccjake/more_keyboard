package io.github.ccjake.morekeyboard

import android.app.Instrumentation
import android.content.Intent
import android.os.SystemClock
import android.view.MotionEvent
import android.view.View
import android.view.accessibility.AccessibilityNodeInfo
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class SettingsTest {
    private val instrumentation: Instrumentation = InstrumentationRegistry.getInstrumentation()
    private val context = instrumentation.targetContext
    private lateinit var activity: SettingsActivity

    @Before
    fun open() {
        instrumentation.uiAutomation.serviceInfo = instrumentation.uiAutomation.serviceInfo.apply {
            flags = flags or android.accessibilityservice.AccessibilityServiceInfo.FLAG_RETRIEVE_INTERACTIVE_WINDOWS
        }
        KeyboardPrefs.resetModifierActions(context)
        KeyboardPrefs.setKeyHeightPercent(context, 100)
        val intent = Intent(context, SettingsActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK)
        activity = instrumentation.startActivitySync(intent) as SettingsActivity
        instrumentation.waitForIdleSync()
    }

    @After
    fun close() {
        KeyboardPrefs.resetModifierActions(context)
        KeyboardPrefs.setKeyHeightPercent(context, 100)
        instrumentation.runOnMainSync { activity.finish() }
    }

    private fun view(description: String): View? {
        var found: View? = null
        instrumentation.runOnMainSync {
            val list = ArrayList<View>()
            activity.window.decorView.findViewsWithText(list, description, View.FIND_VIEWS_WITH_CONTENT_DESCRIPTION)
            found = list.firstOrNull { it.contentDescription?.toString() == description && it.isShown }
        }
        return found
    }

    private fun waitFor(what: String, check: () -> Boolean) {
        val end = SystemClock.uptimeMillis() + 5000
        while (SystemClock.uptimeMillis() < end) {
            if (check()) return
            SystemClock.sleep(100)
        }
        throw AssertionError("timeout: $what")
    }

    /** Clicks the visible text in any window of the app, e.g. an item of a dialog. */
    private fun clickText(text: String) {
        val automation = instrumentation.uiAutomation
        waitFor("text $text") {
            val roots = automation.windows.mapNotNull { it.root } + listOfNotNull(automation.rootInActiveWindow)
            val node = roots.flatMap { it.findAccessibilityNodeInfosByText(text) }
                .firstOrNull { it.text?.toString() == text || it.contentDescription?.toString() == text }
            var target: AccessibilityNodeInfo? = node
            while (target != null && !target.isClickable) target = target.parent
            target?.performAction(AccessibilityNodeInfo.ACTION_CLICK) == true
        }
        instrumentation.waitForIdleSync()
    }

    private fun scrollTo(v: View) {
        instrumentation.runOnMainSync { v.requestRectangleOnScreen(android.graphics.Rect(0, 0, v.width, v.height), true) }
        instrumentation.waitForIdleSync()
    }

    @Test
    fun modifierKeysOnAKeyboard() {
        // The settings show a keyboard; each letter key says what it does with the modifier.
        assertNotNull(view("P：全选"))
        assertNotNull(view("J：复制"))
        val q = view("Q：未设置")
        assertNotNull(q)
        scrollTo(q!!)
        instrumentation.runOnMainSync { q.performClick() }
        clickText("剪切")
        waitFor("q is cut") { KeyboardPrefs.modifierActions(context)['q'] == ModifierAction.Command(Shortcut.Cut) }
        waitFor("key label") { view("Q：剪切") != null }
        // Taking it away again.
        val cut = view("Q：剪切")!!
        instrumentation.runOnMainSync { cut.performClick() }
        clickText("未设置")
        waitFor("q is free") { KeyboardPrefs.modifierActions(context)['q'] == null }
    }

    @Test
    fun dragToChangeTheHeight() {
        val handle = view("拖动调节键盘高度")
        assertNotNull(handle)
        scrollTo(handle!!)
        val sample = view("P：全选")!!
        val before = sample.height
        val at = IntArray(2)
        instrumentation.runOnMainSync { handle.getLocationOnScreen(at) }
        val x = at[0] + handle.width / 2f
        val y = at[1] + handle.height / 2f
        val down = SystemClock.uptimeMillis()
        fun send(action: Int, dy: Float) {
            val e = MotionEvent.obtain(down, SystemClock.uptimeMillis(), action, x, y + dy, 0)
            instrumentation.sendPointerSync(e)
            e.recycle()
        }
        send(MotionEvent.ACTION_DOWN, 0f)
        // Drag the top edge of the keyboard up: the keys grow while the finger moves.
        for (step in 1..10) send(MotionEvent.ACTION_MOVE, -15f * step)
        instrumentation.waitForIdleSync()
        assertTrue("keys grow while dragging", view("P：全选")!!.height > before)
        assertEquals(100, KeyboardPrefs.keyHeightPercent(context))  // saved only when the finger lifts
        send(MotionEvent.ACTION_UP, -150f)
        waitFor("saved") { KeyboardPrefs.keyHeightPercent(context) > 100 }
        val percent = KeyboardPrefs.keyHeightPercent(context)
        assertTrue("$percent", percent <= KeyboardPrefs.MAX_KEY_HEIGHT && percent % 5 == 0)
        assertNotNull(view("键盘高度 $percent%"))
    }
}
