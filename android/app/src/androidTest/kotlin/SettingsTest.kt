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
    }

    private fun openPage(page: String) {
        val intent = Intent(context, SettingsActivity::class.java)
            .putExtra(SettingsActivity.EXTRA_PAGE, page)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK)
        activity = instrumentation.startActivitySync(intent) as SettingsActivity
        instrumentation.waitForIdleSync()
    }

    @After
    fun close() {
        KeyboardPrefs.resetModifierActions(context)
        KeyboardPrefs.setKeyHeightPercent(context, 100)
        if (::activity.isInitialized) instrumentation.runOnMainSync { activity.finish() }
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

    /** Waits for a shown view of the first activity with exactly this text. */
    private fun waitView(text: String): View {
        var found: View? = null
        waitFor("view $text") {
            instrumentation.runOnMainSync {
                val list = ArrayList<View>()
                activity.window.decorView.findViewsWithText(list, text, View.FIND_VIEWS_WITH_TEXT)
                found = list.firstOrNull { (it as? android.widget.TextView)?.text?.toString() == text && it.isShown }
            }
            found != null
        }
        return found ?: throw AssertionError("no $text")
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
    fun mainPageOpensTheKeyboardPages() {
        openPage(SettingsActivity.PAGE_MAIN)
        // No keyboard on the main page, only the two entries.
        assertEquals(null, view("P：全选"))
        val monitor = instrumentation.addMonitor(SettingsActivity::class.java.name, null, false)
        clickText("修饰键功能")
        val modifier = instrumentation.waitForMonitorWithTimeout(monitor, 5000) as SettingsActivity
        assertEquals(SettingsActivity.PAGE_MODIFIER, modifier.intent.getStringExtra(SettingsActivity.EXTRA_PAGE))
        instrumentation.runOnMainSync { modifier.finish() }
        instrumentation.waitForIdleSync()
        instrumentation.removeMonitor(monitor)
        val second = instrumentation.addMonitor(SettingsActivity::class.java.name, null, false)
        val entry = waitView("键盘高度：100%")
        instrumentation.runOnMainSync { (entry.parent as View).performClick() }
        val height = instrumentation.waitForMonitorWithTimeout(second, 5000) as SettingsActivity
        assertEquals(SettingsActivity.PAGE_HEIGHT, height.intent.getStringExtra(SettingsActivity.EXTRA_PAGE))
        instrumentation.runOnMainSync { height.finish() }
        instrumentation.removeMonitor(second)
    }

    @Test
    fun modifierKeysOnAKeyboard() {
        openPage(SettingsActivity.PAGE_MODIFIER)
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
        openPage(SettingsActivity.PAGE_HEIGHT)
        val handle = view("拖动调节键盘高度")
        assertNotNull(handle)
        scrollTo(handle!!)
        val sample = view("P：未设置")!!  // plain keys on the height page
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
        assertTrue("keys grow while dragging", view("P：未设置")!!.height > before)
        assertEquals(100, KeyboardPrefs.keyHeightPercent(context))  // saved only when the finger lifts
        send(MotionEvent.ACTION_UP, -150f)
        waitFor("saved") { KeyboardPrefs.keyHeightPercent(context) > 100 }
        val percent = KeyboardPrefs.keyHeightPercent(context)
        assertTrue("$percent", percent <= KeyboardPrefs.MAX_KEY_HEIGHT && percent % 5 == 0)
        assertNotNull(view("键盘高度 $percent%"))
    }
}
