package io.github.ccjake.morekeyboard

import android.accessibilityservice.AccessibilityServiceInfo
import android.content.Intent
import android.graphics.Bitmap
import android.graphics.Rect
import android.os.ParcelFileDescriptor
import android.os.SystemClock
import android.text.InputType
import android.util.Log
import android.view.InputDevice
import android.view.MotionEvent
import android.view.accessibility.AccessibilityNodeInfo
import android.view.accessibility.AccessibilityWindowInfo
import android.view.inputmethod.InputMethodManager
import android.widget.EditText
import android.widget.LinearLayout
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith

/** Types with real touches on the keyboard window. Makes this the current input method. */
@RunWith(AndroidJUnit4::class)
class KeyboardTest {
    private val instrumentation = InstrumentationRegistry.getInstrumentation()
    private val automation = instrumentation.uiAutomation
    private lateinit var activity: SetupActivity
    private lateinit var first: EditText
    private lateinit var second: EditText

    private fun shell(command: String): String =
        ParcelFileDescriptor.AutoCloseInputStream(automation.executeShellCommand(command)).use {
            String(it.readBytes())
        }

    @Before
    fun open() {
        automation.serviceInfo = automation.serviceInfo.apply {
            flags = flags or AccessibilityServiceInfo.FLAG_RETRIEVE_INTERACTIVE_WINDOWS
        }
        val id = "${instrumentation.targetContext.packageName}/.MoreKeyboardService"
        shell("ime enable $id")
        shell("ime set $id")
        val intent = Intent(instrumentation.targetContext, SetupActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK)
        activity = instrumentation.startActivitySync(intent) as SetupActivity
        fields()
        // The first input waits for the dictionaries.
        waitFor("dictionaries") {
            tap("n"); tap("i")
            val ready = candidate("你") != null
            tap("删除"); tap("删除")
            ready
        }
        waitFor("empty field") { text(first) == "" }
    }

    @After
    fun close() = instrumentation.runOnMainSync { activity.finish() }

    private fun fields() {
        val type = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_MULTI_LINE
        instrumentation.runOnMainSync {
            first = EditText(activity).apply { inputType = type }
            second = EditText(activity).apply { inputType = type }
            activity.setContentView(LinearLayout(activity).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(0, 300, 0, 0)
                addView(first)
                addView(second)
            })
        }
        focus(first)
        waitFor("keyboard") { key("空格") != null }
    }

    /** Moves on to another field. Replacing the views would make the system hide the keyboard. */
    private fun useField(type: Int) {
        first = second
        instrumentation.runOnMainSync { first.inputType = type }
        focus(first)
    }

    private fun focus(field: EditText) {
        instrumentation.runOnMainSync {
            field.requestFocus()
            activity.getSystemService(InputMethodManager::class.java).showSoftInput(field, 0)
        }
        waitFor("focus") {
            var active = false
            instrumentation.runOnMainSync {
                active = activity.getSystemService(InputMethodManager::class.java).isActive(field)
            }
            active
        }
        SystemClock.sleep(300)  // the service learns of it a little later
    }

    private fun waitFor(what: String, done: () -> Boolean) {
        val end = SystemClock.uptimeMillis() + 10_000
        while (!done()) {
            if (SystemClock.uptimeMillis() >= end) {
                File(instrumentation.targetContext.cacheDir, "failed.png").outputStream().use {
                    automation.takeScreenshot().compress(Bitmap.CompressFormat.PNG, 100, it)
                }
                throw AssertionError("timeout: $what")
            }
            SystemClock.sleep(50)
        }
    }

    private fun nodes(description: String): List<Rect> {
        val found = mutableListOf<Rect>()
        fun visit(node: AccessibilityNodeInfo?) {
            if (node == null) return
            if (node.isVisibleToUser && node.contentDescription?.toString() == description) {
                // Positions may be outdated, or for a moment without that of the window.
                val cached = Rect().also(node::getBoundsInScreen)
                node.refresh()
                val bounds = Rect().also(node::getBoundsInScreen)
                if (cached != bounds) Log.w("KeyboardTest", "position of $description corrected: $cached $bounds")
                if (bounds.top > activity.resources.displayMetrics.heightPixels / 2) {
                    found += bounds
                } else {
                    Log.w("KeyboardTest", "position of $description refused: $bounds")
                }
            }
            for (i in 0 until node.childCount) visit(node.getChild(i))
        }
        automation.windows.filter { it.type == AccessibilityWindowInfo.TYPE_INPUT_METHOD }.forEach { visit(it.root) }
        return found
    }

    private val known = mutableMapOf<String, Rect>()  // the letters do not move

    /** Keys are below the candidates, which may have the same text. */
    private fun key(description: String): Rect? = nodes(description).maxByOrNull { it.top }
    private fun candidate(text: String): Rect? = nodes(text).minByOrNull { it.top }

    private fun touch(down: Long, action: Int, vararg points: Rect) {
        val properties = Array(points.size) { i ->
            MotionEvent.PointerProperties().apply { id = i; toolType = MotionEvent.TOOL_TYPE_FINGER }
        }
        val coords = Array(points.size) { i ->
            MotionEvent.PointerCoords().apply {
                x = points[i].exactCenterX(); y = points[i].exactCenterY(); pressure = 1f; size = 1f
            }
        }
        val event = MotionEvent.obtain(
            down, SystemClock.uptimeMillis(), action, points.size, properties, coords, 0, 0, 1f, 1f, 0, 0,
            InputDevice.SOURCE_TOUCHSCREEN, 0,
        )
        assertTrue(automation.injectInputEvent(event, true))
        event.recycle()
    }

    private fun tap(at: Rect, hold: Long = 0) {
        val down = SystemClock.uptimeMillis()
        touch(down, MotionEvent.ACTION_DOWN, at)
        if (hold > 0) SystemClock.sleep(hold)
        touch(down, MotionEvent.ACTION_UP, at)
    }

    private fun find(description: String): Rect {
        waitFor("key $description") { key(description) != null }
        return key(description)!!
    }

    private fun tap(description: String, hold: Long = 0) = tap(find(description), hold)

    private fun type(text: String) {
        text.forEach { c -> tap(known.getOrPut(c.toString()) { find(if (c == ' ') "空格" else c.toString()) }) }
    }

    private fun text(field: EditText): String {
        var text = ""
        instrumentation.runOnMainSync { text = field.text.toString() }
        return text
    }

    private fun expect(text: String, field: EditText = first) {
        val end = SystemClock.uptimeMillis() + 3000
        while (text(field) != text && SystemClock.uptimeMillis() < end) SystemClock.sleep(20)
        SystemClock.sleep(150)
        assertEquals(text, text(field))
    }

    private fun set(text: String) = instrumentation.runOnMainSync {
        first.setText(text)
        first.setSelection(text.length)
    }

    @Test
    fun mixedLanguages() {
        type("nihao")
        expect("nihao")
        type(" ")
        expect("你好")
        type("schoen ")
        expect("你好schön ")
        type("nihao")
        waitFor("candidate") { candidate("你好") != null }
        tap(candidate("你好")!!)
        expect("你好schön 你好")
        type(",")
        expect("你好schön 你好，")
    }

    @Test
    fun partialCandidate() {
        type("nihao")
        waitFor("candidates") { candidate("你好") != null }
        val start = candidate("你好")!!
        repeat(8) {
            if (candidate("你") != null) return@repeat
            val down = SystemClock.uptimeMillis()
            val from = Rect(start.left + 500, start.top, start.left + 500, start.bottom)
            touch(down, MotionEvent.ACTION_DOWN, from)
            for (x in 1..10) touch(down, MotionEvent.ACTION_MOVE, Rect(from).apply { offset(-40 * x, 0) })
            touch(down, MotionEvent.ACTION_UP, Rect(from).apply { offset(-400, 0) })
            SystemClock.sleep(500)
        }
        assertNotNull("scrolled to 你", candidate("你"))
        tap(candidate("你")!!)
        expect("你hao")
        type(" ")
        expect("你好")
    }

    @Test
    fun shiftAndLongPress() {
        tap("大写")
        tap("H")
        type("aus")
        expect("Haus")
        tap("回车")
        expect("Haus")
        tap("回车")
        expect("Haus\n")
        tap("o", hold = 800)
        tap("s", hold = 800)
        tap("回车")
        expect("Haus\nöß")
        tap("大写")
        tap("U", hold = 800)
        tap("回车")
        expect("Haus\nößÜ")
    }

    @Test
    fun symbolsFinishTheComposition() {
        type("nihao")
        tap("符号")
        tap("1")
        expect("你好1")
        tap("@")
        tap("更多符号")
        tap("„")
        tap("字母")
        type("a")
        expect("你好1@„a")
    }

    @Test
    fun decimalPoint() {
        type("nihao ")
        tap("符号")
        "3.5".forEach { tap(it.toString()) }
        tap("字母")
        type(".")
        expect("你好3.5.")
        type("hao .")
        expect("你好3.5.好。")
    }

    @Test
    fun backClosesTheKeyboard() {
        automation.performGlobalAction(android.accessibilityservice.AccessibilityService.GLOBAL_ACTION_BACK)
        waitFor("keyboard closed") { key("空格") == null }
        assertTrue(!activity.isFinishing)
    }

    @Test
    fun backspace() {
        set("a\uD83D\uDE00")
        tap("删除")
        expect("a")
        type("ni")
        tap("删除")
        expect("an")
        tap("删除")
        tap("删除")
        expect("")
        tap("删除")
        expect("")
        set("abcdef")
        instrumentation.runOnMainSync { first.setSelection(1, 5) }
        SystemClock.sleep(200)
        tap("删除")
        expect("af")
        set("x".repeat(60))
        tap("删除", hold = 1500)
        SystemClock.sleep(200)
        assertTrue("repeats: ${text(first).length}", text(first).length in 25..50)
    }

    @Test
    fun fastTyping() {
        "nihao".forEach { known[it.toString()] = find(it.toString()) }
        type("nihao".repeat(10))
        expect("nihao".repeat(10))
        tap("回车")
        expect("nihao".repeat(10))
    }

    @Test
    fun twoThumbs() {
        val n = find("n")
        val i = find("i")
        val down = SystemClock.uptimeMillis()
        touch(down, MotionEvent.ACTION_DOWN, n)
        touch(down, MotionEvent.ACTION_POINTER_DOWN or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), n, i)
        touch(down, MotionEvent.ACTION_POINTER_UP or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), n, i)
        touch(down, MotionEvent.ACTION_UP, n)
        expect("ni")  // in the order of the touches, although i was released first
    }

    @Test
    fun cursorMoves() {
        set("abc")
        type("ni")
        expect("abcni")
        instrumentation.runOnMainSync { first.setSelection(0) }
        SystemClock.sleep(300)
        type("x")
        tap("回车")
        expect("xabcni")
    }

    @Test
    fun appChangesTheText() {
        type("ni")
        expect("ni")
        set("")  // as a chat does after sending
        SystemClock.sleep(300)
        type("hao")
        expect("hao")
        type(" ")
        expect("好")
    }

    @Test
    fun compositionStaysInItsField() {
        type("ni")
        expect("ni")
        focus(second)
        type("hao ")
        expect("好", second)
        expect("ni")
    }

    @Test
    fun passwordIsTypedDirectly() {
        useField(InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD)
        type("nihao")
        expect("nihao")
        assertEquals(null, candidate("你好"))
        type(" ")
        expect("nihao ")
        tap("删除")
        expect("nihao")
    }

    @Test
    fun numberFieldShowsDigits() {
        useField(InputType.TYPE_CLASS_NUMBER)
        tap("1")
        tap("2")
        expect("12")
    }
}
