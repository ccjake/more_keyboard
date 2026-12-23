package io.github.ccjake.morekeyboard

import android.accessibilityservice.AccessibilityServiceInfo
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Intent
import android.graphics.Bitmap
import android.graphics.PointF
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
import androidx.test.runner.lifecycle.ActivityLifecycleMonitorRegistry
import androidx.test.runner.lifecycle.Stage
import java.io.File
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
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
        Words.resetForTests(instrumentation.targetContext)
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
    fun close() {
        KeyboardPrefs.resetModifierActions(instrumentation.targetContext)
        KeyboardPrefs.setKeyHeightPercent(instrumentation.targetContext, 100)
        KeyboardPrefs.setEnglishPunct(instrumentation.targetContext, false)
        KeyboardPrefs.setNumberRow(instrumentation.targetContext, false)
        KeyboardPrefs.setLanguage(instrumentation.targetContext, CandidateLanguage.German, true)
        instrumentation.runOnMainSync { activity.finish() }
        Words.resetForTests(instrumentation.targetContext)
    }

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
        // Right after a start the first request may get lost, and the window still slides in.
        var asked = SystemClock.uptimeMillis()
        var last: Rect? = null
        waitFor("keyboard") {
            val now = key("空格")
            val stands = now != null && now == last
            last = now
            if (now == null && SystemClock.uptimeMillis() - asked > 2000) {
                focus(first)
                asked = SystemClock.uptimeMillis()
            }
            if (!stands) SystemClock.sleep(150)
            stands
        }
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

    /** Text the keyboard did not type decides which language goes first. */
    @Test
    fun languageOfTheField() {
        set("Ich habe heute keine Zeit, aber ")
        type("man ")
        expect("Ich habe heute keine Zeit, aber man ")
        set("我今天没有时间，但是")
        SystemClock.sleep(300)  // the system restarts the input after setText
        type("man ")
        expect("我今天没有时间，但是满")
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
        tap("数字")
        tap("1")
        expect("你好1")
        tap("符号")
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
        tap("数字")
        "3.5".forEach { tap(it.toString()) }
        tap("字母")
        swipeUp(",")  // the full stop is above the comma
        expect("你好3.5.")
        type("hao ")
        swipeUp(",")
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
    fun learnsNewWords() {
        // A word typed as it is, committed with Enter, is offered next time.
        type("zzqwort")
        tap("回车")  // commits the composition as typed, no new line
        expect("zzqwort")
        type("zzqw")
        find("zzqwort")
        tap(candidate("zzqwort")!!)
        expect("zzqwortzzqwort ")  // a learned word is German: it gets its space
        // Long press on a candidate: the candidate row asks, 删除选词 removes the learned word.
        type(" ")
        set("")
        type("zzqw")
        tap(candidate("zzqwort")!!, hold = 800)
        tap("取消")
        assertNotNull("cancel keeps it", candidate("zzqwort"))
        tap(candidate("zzqwort")!!, hold = 800)
        tap("删除选词")
        waitFor("removed") { candidate("zzqwort") == null }
        assertEquals("zzqw", text(first))  // the input stays
        tap("删除"); tap("删除"); tap("删除"); tap("删除")
        type("zzqwort")
        SystemClock.sleep(300)
        assertTrue("not learned any more", Words.get(instrumentation.targetContext).liveTexts().none { it == "zzqwort" })
    }

    @Test
    fun usedWordsMoveUp() {
        type("dan")
        find("但")
        val base = candidateTexts().indexOf("单")
        assertTrue("单 is not first: $base", base > 0)
        repeat(2) {
            tap(candidate("单")!!)
            expect(if (it == 0) "单" else "单单")
            type("dan")
            find("但")
        }
        assertEquals("used twice: first", "单", candidateTexts().first())
        // A dictionary word: removing clears what was learned, the word stays.
        tap(candidate("单")!!, hold = 800)
        tap("删除选词")
        waitFor("back in place") { candidateTexts().firstOrNull() == "但" }
        assertNotNull("dictionary word stays", candidate("单"))
    }

    @Test
    fun privateFieldsDoNotLearn() {
        instrumentation.runOnMainSync {
            second.imeOptions = android.view.inputmethod.EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING
        }
        useField(InputType.TYPE_CLASS_TEXT)
        type("zzqwort")
        tap("回车")
        SystemClock.sleep(300)
        assertTrue(Words.get(instrumentation.targetContext).liveTexts().none { it == "zzqwort" })
    }

    /** Candidate texts left to right (the row may need scrolling; only those on screen). */
    private fun candidateTexts(): List<String> {
        val found = mutableListOf<Pair<Rect, String>>()
        fun visit(node: AccessibilityNodeInfo?) {
            if (node == null) return
            val d = node.contentDescription?.toString()
            if (node.isVisibleToUser && node.text != null && d == node.text.toString()) {
                val r = Rect().also(node::getBoundsInScreen)
                found += r to d
            }
            for (i in 0 until node.childCount) visit(node.getChild(i))
        }
        automation.windows.filter { it.type == AccessibilityWindowInfo.TYPE_INPUT_METHOD }.forEach { visit(it.root) }
        val top = found.minOfOrNull { it.first.top } ?: return emptyList()
        return found.filter { it.first.top == top }.sortedBy { it.first.left }.map { it.second }
    }

    @Test
    fun browserFieldsShowCandidates() {
        // Browsers mark the address bar as URI and search boxes as "no suggestions".
        // The height bar belongs to the settings page only.
        assertEquals(null, key("拖动调节键盘高度"))
        useField(InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI)
        type("nihao")
        find("你好")
        type(" ")
        expect("你好")
        // A dot keeps the letters as typed: baidu.com, not 百度.com.
        set("")
        type("baidu")
        swipeUp(",")
        expect("baidu.")

        useField(InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS)
        set("")
        type("nihao")
        find("你好")
        type(" ")
        expect("你好")
    }

    /** Holds the modifier (the shift key) while tapping [key]; the shift key is not released in between. */
    private fun withModifier(key: String, before: () -> Unit = {}) {
        // Touch the top edge: the bottom of the screen is the system's gesture area, which
        // takes a second finger away from the keyboard on the emulator.
        val shift = find("修饰键").let { Rect(it.left, it.top + 4, it.right, it.top + 4) }
        val down = SystemClock.uptimeMillis()
        touch(down, MotionEvent.ACTION_DOWN, shift)
        SystemClock.sleep(400)  // long enough for the highlight
        before()
        val target = find(key)
        touch(down, MotionEvent.ACTION_POINTER_DOWN or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), shift, target)
        SystemClock.sleep(50)
        touch(down, MotionEvent.ACTION_POINTER_UP or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), shift, target)
        touch(down, MotionEvent.ACTION_UP, shift)
        SystemClock.sleep(300)
    }

    private fun selection(): Pair<Int, Int> {
        var range = 0 to 0
        instrumentation.runOnMainSync { range = first.selectionStart to first.selectionEnd }
        return range
    }

    private fun clipboard(): String {
        var text = ""
        instrumentation.runOnMainSync {
            val clip = activity.getSystemService(ClipboardManager::class.java).primaryClip
            text = clip?.getItemAt(0)?.coerceToText(activity)?.toString() ?: ""
        }
        return text
    }

    private fun copy(text: String, sensitive: Boolean = false) = instrumentation.runOnMainSync {
        val clip = ClipData.newPlainText("test", text)
        if (sensitive) {
            clip.description.extras = android.os.PersistableBundle().apply {
                putBoolean("android.content.extra.IS_SENSITIVE", true)
            }
        }
        activity.getSystemService(ClipboardManager::class.java).setPrimaryClip(clip)
    }

    @Test
    fun clipboardSuggestion() {
        // A new copy is offered in the candidate row; a tap pastes it once.
        copy("hallo clip")
        waitFor("offered") { candidate("剪贴板：hallo clip") != null }
        assertEquals(null, key("设置"))
        tap(candidate("剪贴板：hallo clip")!!)
        expect("hallo clip")
        waitFor("gone after pasting") { candidate("剪贴板：hallo clip") == null && key("设置") != null }

        // Space pastes it too; the next space is a space again.
        set("")
        copy("zweiter")
        waitFor("offered") { candidate("剪贴板：zweiter") != null }
        type(" ")
        expect("zweiter")
        type(" ")
        expect("zweiter ")

        // Typing something else dismisses it for good.
        set("")
        copy("dritter")
        waitFor("offered") { candidate("剪贴板：dritter") != null }
        type("a")
        expect("a")
        assertEquals(null, candidate("剪贴板：dritter"))
        tap("删除")
        expect("")
        SystemClock.sleep(300)
        assertEquals("not again", null, candidate("剪贴板：dritter"))
        type(" ")
        expect(" ")

        // Long texts are shortened in the row and pasted whole.
        set("")
        val long = "eins\nzwei drei vier fünf sechs sieben"
        copy(long)
        waitFor("shortened") { candidate("剪贴板：eins zwei drei vier…") != null }
        tap(candidate("剪贴板：eins zwei drei vier…")!!)
        expect(long)

        // Nothing sensitive, and nothing while typing.
        set("")
        copy("geheim", sensitive = true)
        SystemClock.sleep(500)
        assertEquals(null, candidate("剪贴板：geheim"))
        type("ni")
        waitFor("candidates") { candidate("你") != null }
        copy("später")
        SystemClock.sleep(500)
        assertEquals(null, candidate("剪贴板：später"))
        type(" ")
        expect("你")
        SystemClock.sleep(300)
        assertEquals("a copy made while typing is not offered later", null, candidate("剪贴板：später"))
    }

    @Test
    fun clipboardSuggestionLooks() {
        copy("sieh mal")
        waitFor("offered") { candidate("剪贴板：sieh mal") != null }
        // The row shows a clipboard sign before the text, and an arrow to open it.
        var shown = ""
        fun visit(node: AccessibilityNodeInfo?) {
            if (node == null) return
            if (node.contentDescription?.toString() == "剪贴板：sieh mal") shown = node.text?.toString() ?: ""
            for (i in 0 until node.childCount) visit(node.getChild(i))
        }
        automation.windows.filter { it.type == AccessibilityWindowInfo.TYPE_INPUT_METHOD }.forEach { visit(it.root) }
        assertEquals("📋 sieh mal", shown)
        waitFor("arrow") { key("展开剪贴板") != null }
        type("a")
        expect("a")
        assertEquals(null, key("展开剪贴板"))
    }

    @Test
    fun clipboardPieces() {
        val text = "你好 Welt, 2024.5 abc\nzweite Zeile"
        copy(text)
        waitFor("offered") { candidate("剪贴板：你好 Welt, 2024.5 abc…") != null }
        tap("展开剪贴板")
        waitFor("pieces") { key("2024.5") != null }
        assertEquals("the letters make room", null, key("q"))
        // Taps pick single pieces; a second tap drops one again.
        tap("好"); tap("Welt"); tap("abc"); tap("2024.5"); tap("abc")
        tap("粘贴所选")
        expect("好 Welt 2024.5")
        waitFor("closed after pasting") { key("q") != null && key("2024.5") == null }
        assertEquals("used up", null, candidate("剪贴板：你好 Welt, 2024.5 abc…"))

        // Sliding over a line picks all of it.
        set("")
        copy("eins zwei drei\nvier")
        waitFor("offered") { candidate("剪贴板：eins zwei drei vier") != null }
        tap("展开剪贴板")
        waitFor("pieces") { key("drei") != null }
        val from = key("eins")!!
        val to = key("drei")!!
        val down = SystemClock.uptimeMillis()
        touch(down, MotionEvent.ACTION_DOWN, from)
        for (step in 1..10) {
            val x = from.centerX() + (to.centerX() - from.centerX()) * step / 10
            touch(down, MotionEvent.ACTION_MOVE, Rect(x, from.top, x, from.bottom))
        }
        touch(down, MotionEvent.ACTION_UP, to)
        SystemClock.sleep(200)
        tap("粘贴所选")
        expect("eins zwei drei")

        // All of it, and back without pasting.
        set("")
        copy("a b\nc")
        waitFor("offered") { candidate("剪贴板：a b c") != null }
        tap("展开剪贴板")
        waitFor("pieces") { key("全选") != null }
        tap("返回")
        waitFor("back") { key("q") != null }
        assertNotNull("still offered", candidate("剪贴板：a b c"))
        tap("展开剪贴板")
        tap("全选")
        tap("粘贴所选")
        expect("a b\nc")
    }

    @Test
    fun germanWordsGetASpace() {
        type("schoen")
        waitFor("candidate") { candidate("schön") != null }
        tap(candidate("schön")!!)
        expect("schön ")
        type(",")
        expect("schön, ")  // the comma and the space change places
        type(" schoen ")  // a space out of habit is not a second one
        expect("schön, schön ")
        swipeUp(",")  // the full stop
        expect("schön, schön. ")
        type("nihao ")
        swipeUp(",")
        expect("schön, schön. 你好。")
    }

    @Test
    fun englishWords() {
        val context = instrumentation.targetContext
        KeyboardPrefs.setLanguage(context, CandidateLanguage.English, true)
        try {
            focus(second)  // the keyboard reads the settings when it starts on a field
            first = second
            type("weekend ")
            expect("weekend ")
            type(",")
            expect("weekend, ")
            type("nihao ")
            expect("weekend, 你好")
        } finally {
            KeyboardPrefs.setLanguage(context, CandidateLanguage.English, false)
            Dictionaries.applyLanguages(context)
        }
    }

    @Test
    fun englishPunctuation() {
        KeyboardPrefs.setEnglishPunct(instrumentation.targetContext, true)
        focus(second)  // the keyboard reads the settings when it starts on a field
        first = second
        type("nihao,")
        expect("你好,")
        type("nihao ")
        swipeUp(",")
        expect("你好,你好.")
    }

    @Test
    fun clipboardSuggestionInOtherFields() {
        copy("überall")
        waitFor("offered") { candidate("剪贴板：überall") != null }
        // Still offered in the next field until it is used.
        focus(second)
        first = second
        waitFor("offered in the next field") { candidate("剪贴板：überall") != null }
        type(" ")
        expect("überall")
        // Never in a password field.
        copy("kein passwort")
        waitFor("offered") { candidate("剪贴板：kein passwort") != null }
        useField(InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD)
        set("")
        SystemClock.sleep(500)
        assertEquals(null, candidate("剪贴板：kein passwort"))
        type(" ")
        expect(" ")
    }

    /** Puts an image on the clipboard as the sync does. Returns its length. */
    private fun copyImage(): Int {
        val data = java.io.ByteArrayOutputStream().also {
            android.graphics.Bitmap.createBitmap(30, 20, android.graphics.Bitmap.Config.ARGB_8888)
                .compress(android.graphics.Bitmap.CompressFormat.PNG, 100, it)
        }.toByteArray()
        val clip = ClipImages.store(instrumentation.targetContext, data)!!
        instrumentation.runOnMainSync {
            activity.getSystemService(ClipboardManager::class.java).setPrimaryClip(clip)
        }
        return data.size
    }

    @Test
    fun imageSuggestion() {
        val offer = "[复制的图片]"
        copyImage()
        waitFor("offered") { candidate(offer) != null }
        assertEquals("an image has no pieces", null, key("展开剪贴板"))
        // A field for text only: nothing is left behind.
        tap(candidate(offer)!!)
        SystemClock.sleep(800)
        expect("")
        waitFor("gone") { candidate(offer) == null && key("设置") != null }
        // Space is a space and dismisses it.
        copyImage()
        waitFor("offered again") { candidate(offer) != null }
        type(" ")
        expect(" ")
        assertEquals(null, candidate(offer))
        // A later text replaces it.
        copyImage()
        waitFor("offered a third time") { candidate(offer) != null }
        copy("text danach")
        waitFor("text instead") { candidate("剪贴板：text danach") != null && candidate(offer) == null }
    }

    @Test
    fun imageGoesToAnotherApp() {
        val size = copyImage()
        val intent = Intent().setClassName(instrumentation.context.packageName, "io.github.ccjake.morekeyboard.WebFieldActivity")
            .putExtra("image", true)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK)
        instrumentation.context.startActivity(intent)
        fun state(): String = automation.windows.mapNotNull { it.root }
            .flatMap { it.findAccessibilityNodeInfosByText("web ") }
            .firstNotNullOfOrNull { it.text?.toString()?.takeIf { t -> t.startsWith("web ") } } ?: ""
        try {
            waitFor("field") { state() == "web empty" }
            waitFor("offered") { candidate("[复制的图片]") != null }
            SystemClock.sleep(500)
            tap(candidate("[复制的图片]")!!)
            waitFor("the app has the image: ${state()}") { state() == "web image $size" }
        } finally {
            shell("am force-stop ${instrumentation.context.packageName}")
        }
    }

    @Test
    fun modifierShortcuts() {
        set("hallo welt")
        // While the modifier is held, the shortcut keys say what they do.
        withModifier("全选") { assertNotNull(key("复制")); assertNotNull(key("粘贴")) }
        assertEquals(0 to 10, selection())
        withModifier("复制")
        assertEquals("hallo welt", clipboard())
        assertEquals("hallo welt", text(first))  // a shortcut types nothing
        instrumentation.runOnMainSync { first.setSelection(10) }
        SystemClock.sleep(200)
        withModifier("粘贴")
        expect("hallo welthallo welt")
        // Released, the keys are letters again.
        assertNotNull(key("p"))
        assertEquals(null, key("全选"))
    }

    @Test
    fun modifierPastesAgainAfterTheEditorRestarts() {
        // Some editors restart the input after every change; the held modifier must stay.
        instrumentation.runOnMainSync {
            first.addTextChangedListener(object : android.text.TextWatcher {
                override fun beforeTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) = Unit
                override fun onTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) = Unit
                override fun afterTextChanged(s: android.text.Editable?) {
                    activity.getSystemService(InputMethodManager::class.java).restartInput(first)
                }
            })
        }
        copy("ab")
        set("")
        val shift = find("修饰键").let { Rect(it.left, it.top + 4, it.right, it.top + 4) }
        val down = SystemClock.uptimeMillis()
        touch(down, MotionEvent.ACTION_DOWN, shift)
        SystemClock.sleep(400)
        val paste = find("粘贴")
        repeat(3) {
            touch(down, MotionEvent.ACTION_POINTER_DOWN or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), shift, paste)
            SystemClock.sleep(50)
            touch(down, MotionEvent.ACTION_POINTER_UP or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), shift, paste)
            SystemClock.sleep(400)
            assertNotNull("still held after paste ${it + 1}", key("粘贴"))
        }
        touch(down, MotionEvent.ACTION_UP, shift)
        expect("ababab")
        waitFor("released") { key("粘贴") == null }
    }

    @Test
    fun modifierMovesTheCursorAndSelects() {
        set("hallo welt")
        assertEquals(10 to 10, selection())
        fun place(p: Int): Float {
            var x = 0f
            instrumentation.runOnMainSync { x = first.layout.getPrimaryHorizontal(p) }
            return x
        }
        val shift = find("修饰键").let { Rect(it.left + 2, it.top + 4, it.left + 2, it.top + 4) }
        val down = SystemClock.uptimeMillis()
        touch(down, MotionEvent.ACTION_DOWN, shift)
        SystemClock.sleep(400)
        // Out of the key to the left (that only starts the moving), then three steps further.
        var x = shift.left
        fun moveTo(nx: Int, vararg others: Rect) {
            while (x > nx) {
                x = maxOf(nx, x - 10)
                touch(down, MotionEvent.ACTION_MOVE, Rect(x, shift.top, x, shift.top), *others)
                SystemClock.sleep(10)
            }
        }
        moveTo(shift.left - 10)
        moveTo(shift.left - 10 - (place(10) - place(7)).toInt())
        waitFor("cursor moved") { selection() == 7 to 7 }
        // The select key, tapped with another finger, makes the moving select.
        val select = find("选择")
        val here = Rect(x, shift.top, x, shift.top)
        touch(down, MotionEvent.ACTION_POINTER_DOWN or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), here, select)
        SystemClock.sleep(50)
        touch(down, MotionEvent.ACTION_POINTER_UP or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), here, select)
        SystemClock.sleep(200)
        try {
            moveTo(x - (place(7) - place(5)).toInt())
            waitFor("selected") { selection() == 5 to 7 || selection() == 7 to 5 }
        } finally {
            touch(down, MotionEvent.ACTION_UP, Rect(x, shift.top, x, shift.top))
        }
        SystemClock.sleep(300)
        assertEquals("hallo welt", text(first))
        assertNotNull("letters again", key("p"))
    }

    /** Modifier and [name] go down in this order; the modifier is let go first, [name] after [hold] ms. */
    private fun modifierLetGoFirst(name: String, hold: Long) {
        val shift = find("修饰键").let { Rect(it.left, it.top + 4, it.right, it.top + 4) }
        val down = SystemClock.uptimeMillis()
        touch(down, MotionEvent.ACTION_DOWN, shift)
        SystemClock.sleep(400)
        val other = find(name)
        touch(down, MotionEvent.ACTION_POINTER_DOWN or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), shift, other)
        SystemClock.sleep(50)
        touch(down, MotionEvent.ACTION_POINTER_UP, shift, other)
        SystemClock.sleep(hold)
        // What is left is the finger with id 1.
        val properties = arrayOf(MotionEvent.PointerProperties().apply { id = 1; toolType = MotionEvent.TOOL_TYPE_FINGER })
        val coords = arrayOf(
            MotionEvent.PointerCoords().apply { x = other.exactCenterX(); y = other.exactCenterY(); pressure = 1f; size = 1f },
        )
        val up = MotionEvent.obtain(
            down, SystemClock.uptimeMillis(), MotionEvent.ACTION_UP, 1, properties, coords, 0, 0, 1f, 1f, 0, 0,
            InputDevice.SOURCE_TOUCHSCREEN, 0,
        )
        assertTrue(automation.injectInputEvent(up, true))
        up.recycle()
        SystemClock.sleep(400)
    }

    @Test
    fun selectKeyLetGoAfterTheModifierTypesNothing() {
        set("hallo welt")
        instrumentation.runOnMainSync { first.setSelection(0, 5) }
        SystemClock.sleep(300)
        modifierLetGoFirst("选择", 100)
        assertEquals("hallo welt", text(first))
        assertEquals(0 to 5, selection())
        modifierLetGoFirst("选择", 900)  // long enough for a long press
        assertEquals("hallo welt", text(first))
        assertEquals(0 to 5, selection())
    }

    @Test
    fun shortcutLetGoAfterTheModifierStillWorks() {
        copy("ab")
        set("x")
        modifierLetGoFirst("粘贴", 100)
        expect("xab")
    }

    @Test
    fun letterPressedBeforeTheModifierIsTyped() {
        set("")
        val letter = find("v")
        val shift = find("修饰键")
        val down = SystemClock.uptimeMillis()
        touch(down, MotionEvent.ACTION_DOWN, letter)
        SystemClock.sleep(50)
        touch(down, MotionEvent.ACTION_POINTER_DOWN or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), letter, shift)
        SystemClock.sleep(50)
        touch(down, MotionEvent.ACTION_POINTER_UP or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), letter, shift)
        SystemClock.sleep(50)
        touch(down, MotionEvent.ACTION_UP, letter)
        SystemClock.sleep(300)
        assertEquals("v", text(first).lowercase())
    }

    @Test
    fun modifierCursorStaysInTheField() {
        // Arrow keys on the last line would move the focus to the field below.
        set("eins\nzwei")
        val stepY = first.lineHeight + 2
        val shift = find("修饰键").let { Rect(it.left + 2, it.top + 4, it.left + 2, it.top + 4) }
        val down = SystemClock.uptimeMillis()
        touch(down, MotionEvent.ACTION_DOWN, shift)
        SystemClock.sleep(400)
        var y = shift.top
        fun moveTo(ny: Int) {
            val dir = if (ny > y) 1 else -1
            while (y != ny) {
                y = if (dir > 0) minOf(ny, y + 10) else maxOf(ny, y - 10)
                touch(down, MotionEvent.ACTION_MOVE, Rect(shift.left, y, shift.left, y))
                SystemClock.sleep(10)
            }
        }
        try {
            moveTo(shift.top - 20)  // out of the key: only starts
            moveTo(shift.top - 20 - stepY)  // one line up: "eins" at the same column
            waitFor("one line up") { selection() == 4 to 4 }
            moveTo(shift.top - 20 + 3 * stepY)  // far down: the end, not the next field
            // Same column of the last line, not its end, and not the next field.
            waitFor("last line") { selection().first >= 5 }
            SystemClock.sleep(500)
            assertTrue("in the last line: ${selection()}", selection().first in 5..9)
        } finally {
            touch(down, MotionEvent.ACTION_UP, Rect(shift.left, y, shift.left, y))
        }
        SystemClock.sleep(300)
        var focused = false
        instrumentation.runOnMainSync { focused = first.hasFocus() }
        assertTrue("still in the first field", focused)
        assertEquals("eins\nzwei", text(first))
    }

    @Test
    fun modifierFollowsWrappedLines() {
        // One paragraph that the field wraps: up and down go along the lines on the screen.
        val words = "wort ".repeat(60)
        set(words)
        var starts = listOf<Int>()
        fun lineOf(p: Int) = starts.indexOfLast { it <= p }
        instrumentation.runOnMainSync {
            val layout = first.layout
            starts = (0 until layout.lineCount).map { layout.getLineStart(it) }
            first.setSelection(layout.getLineStart(3) + 10)
        }
        assertTrue("wrapped: $starts", starts.size >= 5)
        val column = 10
        val from = starts[3] + column
        waitFor("placed") { selection() == from to from }
        val step = first.lineHeight
        val key = find("修饰键").let { Rect(it.left + 2, it.top + 4, it.left + 2, it.top + 4) }
        var y = key.top
        val down = SystemClock.uptimeMillis()
        fun moveBy(d: Int, vararg others: Rect) {
            val to = y + d
            while (y != to) {
                y = if (to > y) minOf(to, y + 12) else maxOf(to, y - 12)
                touch(down, MotionEvent.ACTION_MOVE, Rect(key.left, y, key.left, y), *others)
                SystemClock.sleep(8)
            }
            SystemClock.sleep(500)
        }
        touch(down, MotionEvent.ACTION_DOWN, key)
        SystemClock.sleep(400)
        try {
            moveBy(-20)
            moveBy(-step + 20)  // the way out of the key counts
            assertEquals("one line up of $starts from $from: ${selection()}", 2, lineOf(selection().first))
            assertTrue("column kept", kotlin.math.abs(selection().first - starts[2] - column) <= 2)
            moveBy(-step)
            assertEquals(1, lineOf(selection().first))
            moveBy(-4 * step)  // past the first line: it stays there, not at the start of the text
            assertEquals(0, lineOf(selection().first))
            assertTrue("column kept: ${selection()}", kotlin.math.abs(selection().first - column) <= 3)
            moveBy(2 * step + step / 2)  // the target waited half a line above the first one
            assertEquals(2, lineOf(selection().first))
            // Selecting goes along the lines too.
            val anchor = selection().first
            val select = find("选择")
            val here = Rect(key.left, y, key.left, y)
            touch(down, MotionEvent.ACTION_POINTER_DOWN or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), here, select)
            SystemClock.sleep(50)
            touch(down, MotionEvent.ACTION_POINTER_UP or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), here, select)
            SystemClock.sleep(200)
            moveBy(-step)
            val (a, b) = selection()
            assertEquals(anchor, maxOf(a, b))
            assertEquals(1, lineOf(minOf(a, b)))
        } finally {
            touch(down, MotionEvent.ACTION_UP, Rect(key.left, y, key.left, y))
        }
        assertEquals(words, text(first))
    }

    private fun slideFromModifier(dx: Int, dy: Int, rest: Long = 600) {
        val density = activity.resources.displayMetrics.density
        // From the middle of the key, where a thumb rests.
        val key = find("修饰键").let { Rect(it.centerX(), it.centerY(), it.centerX(), it.centerY()) }
        val down = SystemClock.uptimeMillis()
        fun at(share: Float): Rect {
            val x = key.left + (dx * density * share).toInt()
            val y = key.top + (dy * density * share).toInt()
            return Rect(x, y, x, y)
        }
        touch(down, MotionEvent.ACTION_DOWN, key)
        SystemClock.sleep(300)
        try {
            for (i in 1..30) {
                touch(down, MotionEvent.ACTION_MOVE, at(i / 30f))
                SystemClock.sleep(16)
            }
            SystemClock.sleep(rest)
        } finally {
            touch(down, MotionEvent.ACTION_UP, at(1f))
        }
    }

    /** Slides from the modifier key by [dx], [dy] dp in a straight line, in a wrapped text; returns the lines passed. */
    private fun slideInWrappedText(dx: Int, dy: Int): Int {
        // As on a phone: the finger has touched the screen, so the window is in touch mode.
        instrumentation.setInTouchMode(true)
        set("wort ".repeat(60))
        var starts = listOf<Int>()
        instrumentation.runOnMainSync {
            val layout = first.layout
            starts = (0 until layout.lineCount).map { layout.getLineStart(it) }
            first.setSelection(starts[3] + 25)
        }
        SystemClock.sleep(200)
        assertTrue("touch mode", first.isInTouchMode)
        slideFromModifier(dx, dy)
        val line = starts.indexOfLast { it <= selection().first }
        return line - 3
    }

    /** The middle of the cursor on the screen. */
    private fun caret(): PointF {
        val at = PointF()
        instrumentation.runOnMainSync {
            val layout = first.layout
            val line = layout.getLineForOffset(first.selectionStart)
            val origin = IntArray(2)
            first.getLocationOnScreen(origin)
            at.x = origin[0] + first.totalPaddingLeft - first.scrollX + layout.getPrimaryHorizontal(first.selectionStart)
            at.y = origin[1] + first.totalPaddingTop - first.scrollY + (layout.getLineTop(line) + layout.getLineBottom(line)) / 2f
        }
        return at
    }

    @Test
    fun cursorGoesAsFarAsTheFinger() {
        // Wide and narrow characters, and lines of the field's own making.
        val words = "今天天气好 schön, 出来喝咖啡吗 illi WWW mmm 😊 ".repeat(9)
        set(words)
        instrumentation.runOnMainSync { first.setSelection(first.layout.getLineStart(4) + 12) }
        SystemClock.sleep(300)
        val height = first.lineHeight
        val key = find("修饰键")
        val down = SystemClock.uptimeMillis()
        var x = key.centerX()
        var y = key.centerY()
        fun slide(dx: Int, dy: Int): PointF {
            val from = caret()
            val (x0, y0) = x to y
            for (i in 1..20) {
                x = x0 + dx * i / 20
                y = y0 + dy * i / 20
                touch(down, MotionEvent.ACTION_MOVE, Rect(x, y, x, y))
                SystemClock.sleep(16)
            }
            SystemClock.sleep(400)
            val to = caret()
            return PointF(to.x - from.x - dx, to.y - from.y - dy)
        }
        touch(down, MotionEvent.ACTION_DOWN, Rect(x, y, x, y))
        SystemClock.sleep(300)
        try {
            slide(0, -key.height())  // out of the key
            for ((dx, dy) in listOf(-200 to 0, 150 to 0, 0 to -height, -130 to 2 * height, 90 to -height, -60 to -height, 40 to 0)) {
                val off = slide(dx, dy)
                // Half a character at both ends; the widest here is an em.
                assertTrue("sideways $dx,$dy: $off", kotlin.math.abs(off.x) <= first.textSize * 1.3f)
                assertTrue("lines $dx,$dy: $off", kotlin.math.abs(off.y) <= height * 0.7f)
            }
        } finally {
            touch(down, MotionEvent.ACTION_UP, Rect(x, y, x, y))
        }
        assertEquals(words, text(first))
    }

    /** Holds the modifier, taps the select key; the slides in [then] (in dp) select. */
    private fun selecting(then: (slide: (Int, Int) -> Unit) -> Unit) {
        val key = find("修饰键")
        val density = activity.resources.displayMetrics.density
        val down = SystemClock.uptimeMillis()
        var x = key.centerX()
        var y = key.centerY()
        fun here() = Rect(x, y, x, y)
        fun move(dx: Int, dy: Int) {
            val (x0, y0) = x to y
            for (i in 1..20) {
                x = x0 + dx * i / 20
                y = y0 + dy * i / 20
                touch(down, MotionEvent.ACTION_MOVE, here())
                SystemClock.sleep(16)
            }
            SystemClock.sleep(500)
        }
        touch(down, MotionEvent.ACTION_DOWN, here())
        SystemClock.sleep(300)
        try {
            val select = find("选择")
            touch(down, MotionEvent.ACTION_POINTER_DOWN or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), here(), select)
            SystemClock.sleep(50)
            touch(down, MotionEvent.ACTION_POINTER_UP or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT), here(), select)
            SystemClock.sleep(200)
            move(-key.width() / 2 - 4, 0)  // out of the key
            then { dx, dy -> move((dx * density).toInt(), (dy * density).toInt()) }
        } finally {
            touch(down, MotionEvent.ACTION_UP, here())
        }
        SystemClock.sleep(400)
    }

    @Test
    fun cursorGoesOnWhereTheFieldScrolls() {
        // Three lines are shown of many: a target above them scrolls the text.
        instrumentation.runOnMainSync { first.maxLines = 3 }
        val words = "wort ".repeat(120)
        set(words)
        SystemClock.sleep(300)
        var line = 0
        fun look() = instrumentation.runOnMainSync { line = first.layout.getLineForOffset(first.selectionStart) }
        look()
        val last = line
        slideFromModifier(0, -160)
        look()
        assertTrue("from line $last to $line", last - line >= 5)
        assertEquals(words, text(first))

        // One long line that scrolls sideways.
        useField(InputType.TYPE_CLASS_TEXT)
        set(words)
        SystemClock.sleep(300)
        slideFromModifier(-305, 0, rest = 3000)  // to the left edge, resting there
        val at = selection().first
        assertTrue("far to the left: $at", at < words.length - 60 && at > 0)
        assertEquals(words, text(first))
    }

    @Test
    fun modifierSlidesStraightUp() = assertEquals(-1, slideInWrappedText(0, -24))

    @Test
    fun modifierSlidesStraightDown() = assertEquals(1, slideInWrappedText(0, 26))

    @Test
    fun modifierTremblesInItsKey() = assertEquals(0, slideInWrappedText(0, 15))

    @Test
    fun modifierSlidesUpAtAnAngle() {
        // A thumb goes up in an arc: more to the side than up still goes up.
        val lines = slideInWrappedText(-70, -62)
        assertTrue("lines $lines", lines in -3..-2)
    }

    @Test
    fun modifierSlidesDownAndRestsAtTheBottom() {
        assertTrue("goes on at the bottom edge", slideInWrappedText(0, 90) >= 2)
    }

    @Test
    fun modifierSlidesInAFieldNotMarkedAsMultiLine() {
        instrumentation.runOnMainSync {
            first.setRawInputType(InputType.TYPE_CLASS_TEXT)
            activity.getSystemService(InputMethodManager::class.java).restartInput(first)
        }
        SystemClock.sleep(300)
        assertEquals(-1, slideInWrappedText(0, -24))
    }

    @Test
    fun modifierSlidesWhereTheCursorIsNotTold() {
        // The finger's way is counted in steps there: 12 dp a character, 24 dp a line.
        openWebField("silent")
        waitFor("page") { state().isNotEmpty() }
        SystemClock.sleep(1000)
        tap(Rect(300, 520, 300, 520))
        waitFor("keyboard") { key("空格") != null }
        SystemClock.sleep(700)
        fun at() = state().split(' ')[2].toInt()
        try {
            val from = at()
            val keyHalf = find("修饰键").width() / 2 / activity.resources.displayMetrics.density
            slideFromModifier(-(keyHalf + 62).toInt(), 0)
            SystemClock.sleep(300)
            val left = at()
            assertTrue("five to the left: $left of $from", from - left in 4..6)
            slideFromModifier(0, 30)
            SystemClock.sleep(300)
            assertTrue("one line down: ${at()} from $left", at() - left in 40..60)
        } finally {
            shell("am force-stop ${instrumentation.context.packageName}")
        }
    }

    private fun openWebField(kind: String = "web") {
        val intent = Intent().setClassName(instrumentation.context.packageName, "io.github.ccjake.morekeyboard.WebFieldActivity")
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK).putExtra(kind, true)
        instrumentation.context.startActivity(intent)
    }

    private fun state(): String = automation.windows.mapNotNull { it.root }
        .flatMap { it.findAccessibilityNodeInfosByText("web ") }
        .firstNotNullOfOrNull { it.text?.toString()?.takeIf { t -> t.startsWith("web ") } } ?: ""

    @Test
    fun modifierSlidesInAWebPage() {
        // Another editor than EditText, in another process: as in browsers and many apps.
        openWebField()
        waitFor("page") { state().isNotEmpty() }
        SystemClock.sleep(1000)
        val spot = Rect(200, 700, 200, 700)
        tap(spot)
        waitFor("text area") { state() == "web t 68 68" }
        waitFor("keyboard") { key("空格") != null }
        SystemClock.sleep(700)
        fun slide(dp: Int, sideways: Int = 0): Int {
            slideFromModifier(sideways, dp)
            SystemClock.sleep(300)
            return state().split(' ')[2].toInt()
        }
        try {
            val up = slide(-24)
            assertTrue("one line up: $up", up in 44..52)
            val top = slide(-150)
            assertTrue("stays in the first line, not its start: $top", top in 4..12)
            val down = slide(30)
            assertTrue("one line down again: $down", down in 24..32)
            // 12 px a character on the page: 60 dp from the edge of the key are five.
            val keyHalf = find("修饰键").width() / 2 / activity.resources.displayMetrics.density
            val left = slide(0, -(keyHalf + 60).toInt())
            assertTrue("five to the left: $left of $down", down - left in 4..6)
            // Selecting, over two lines and back past where it began.
            fun ends() = state().split(' ').let { it[2].toInt() to it[3].toInt() }
            selecting { slide ->
                slide(-40, 0)
                val (a, b) = ends()
                assertTrue("selected to the left: $a..$b of $left", b == left && b - a in 2..4)
                slide(120, 26)
                val (c, d) = ends()
                assertTrue("selected down to the right: $c..$d", c == left && d - c in 25..30)
            }
            assertTrue("still selected ${state()}", ends().first == left && ends().second > left)
        } finally {
            shell("am force-stop ${instrumentation.context.packageName}")
        }
    }

    @Test
    fun modifierFinishesTheComposition() {
        type("ni")
        expect("ni")
        withModifier("全选")
        expect("ni")
        assertEquals(0 to 2, selection())
        assertEquals(null, candidate("你"))
    }

    @Test
    fun modifierTypesNothingElse() {
        set("x")
        withModifier("b")
        expect("x")
        // Only held: a tap leaves nothing behind, the next key types.
        tap("修饰键")
        assertEquals(null, key("全选"))
        type("p")
        expect("xp")
        // The shift key is only a shift key again, also when held.
        tap("大写", hold = 800)
        assertEquals(null, key("全选"))
        tap("H")
        expect("xpH")
    }

    @Test
    fun shortcutKeysCanBeChanged() {
        val context = instrumentation.targetContext
        KeyboardPrefs.setModifierAction(context, 'q', ModifierAction.Command(Shortcut.SelectAll))
        KeyboardPrefs.setModifierAction(context, 'x', ModifierAction.Command(Shortcut.Cut))
        KeyboardPrefs.setModifierAction(context, 'e', ModifierAction.Emoji("👍"))
        focus(second)  // the keyboard reads the settings when it starts on a field
        first = second
        set("abc")
        withModifier("全选") { assertEquals(null, key("q")); assertNotNull(key("剪切")); assertNotNull(key("👍")) }
        assertEquals(0 to 3, selection())
        withModifier("剪切")
        expect("")
        assertEquals("abc", clipboard())
        // An emoji on a key: the modifier and that key type it.
        type("ni")
        withModifier("👍")
        expect("ni👍")
    }

    @Test
    fun emojiPage() {
        KeyboardPrefs.clearRecentEmoji(instrumentation.targetContext)
        tap("表情")
        // All emoji are on one scrolling page: the smileys show right away, below the recent ones.
        find("😀")  // waits for the page
        find("😂")
        // A tab scrolls to its category.
        tap("动物")
        tap("🐶")
        expect("🐶")
        tap("删除")
        tap("笑脸")
        tap("😀")
        expect("😀")
        tap("😀")
        expect("😀😀")
        tap("删除")
        expect("😀")
        tap("字母")
        // Used ones come first next time.
        tap("表情")
        assertNotNull(key("最近"))
        find("😀")  // waits for the page
        tap("字母")
        type("a")
        expect("😀a")
    }

    @Test
    fun keyboardHeight() {
        val before = find("q").height()
        KeyboardPrefs.setKeyHeightPercent(instrumentation.targetContext, 130)
        focus(second)
        first = second
        waitFor("taller keys") { (key("q")?.height() ?: 0) > before * 1.2 }
        val after = find("q").height()
        assertTrue("$before -> $after", after < before * 1.4)
        type("a")
        expect("a")
    }

    @Test
    fun phrasesComeFirst() {
        val words = Words.get(instrumentation.targetContext)
        val address = "上海市浦东新区世纪大道 100 号，靠近地铁二号线的那栋楼，十二层"
        assertTrue(words.pin(Phrase("dz", address).key))
        assertTrue(words.pin(Phrase("mfg", "Mit freundlichen Grüßen").key))
        type("dz")
        waitFor("phrase") { candidateTexts().firstOrNull() == address }
        val width = instrumentation.targetContext.resources.displayMetrics.widthPixels
        assertTrue("room for others", candidate(address)!!.width() < width)
        tap(candidate(address)!!)
        expect(address)
        set("")
        type("mfg ")
        expect("Mit freundlichen Grüßen")  // as it is, without a space
        set("")
        type("dz")
        waitFor("phrase again") { candidateTexts().firstOrNull() == address }
        tap(candidate(address)!!, hold = 800)
        tap("删除选词")
        waitFor("removed") { candidate(address) == null }
        assertEquals(listOf("mfg"), words.phrases().map { it.code })
    }

    @Test
    fun digitsInTheCodeOfAPhrase() {
        val words = Words.get(instrumentation.targetContext)
        assertTrue(words.pin(Phrase("dz1", "上海市").key))
        type("nihao")
        tap("数字")
        tap("1")  // no such code: the word is finished and the digit written, as ever
        expect("你好1")
        tap("字母")
        type("dz")
        tap("数字")
        tap("1")
        waitFor("phrase") { candidateTexts().firstOrNull() == "上海市" }
        assertEquals("你好1dz1", text(first))
        tap(candidate("上海市")!!)
        expect("你好1上海市")
    }

    @Test
    fun codeOfDigits() {
        val words = Words.get(instrumentation.targetContext)
        assertTrue(words.pin(Phrase("778", "上海市").key))
        assertTrue(words.pin(Phrase("7ni", "北京市").key))
        tap("数字")
        tap("7")
        tap("7")
        tap("8")
        waitFor("phrase") { candidateTexts() == listOf("上海市") }
        assertEquals("778", text(first))  // written like other digits
        tap("空格")
        expect("778 ")
        assertEquals(emptyList<String>(), candidateTexts())
        tap("7")
        tap("7")
        tap("8")
        waitFor("phrase again") { candidateTexts() == listOf("上海市") }
        tap("1")  // a longer number
        expect("778 7781")
        assertEquals(emptyList<String>(), candidateTexts())
        tap("空格")
        tap("7")
        tap("7")
        tap("8")
        waitFor("phrase to tap") { candidateTexts() == listOf("上海市") }
        tap(candidate("上海市")!!)
        expect("778 7781 上海市")
        assertEquals(emptyList<String>(), candidateTexts())
        tap("7")
        tap("字母")
        type("ni")
        waitFor("letters after the digit") { candidateTexts().firstOrNull() == "北京市" }
        tap("空格")
        expect("778 7781 上海市北京市")
    }

    @Test
    fun candidatePutFirst() {
        type("dan")
        find("但")
        assertTrue(candidateTexts().indexOf("单") > 0)
        tap(candidate("单")!!, hold = 800)
        screenshot("pin")
        tap("放到首位")
        waitFor("first") { candidateTexts().firstOrNull() == "单" }
        assertEquals("dan", text(first))  // the input stays
        tap("空格")
        expect("单")
        type("dan")
        waitFor("still first") { candidateTexts().firstOrNull() == "单" }
        tap(candidate("单")!!, hold = 800)
        tap("删除选词")
        waitFor("back in place") { candidateTexts().firstOrNull() == "但" }
        // The letters as typed can go first, though there is nothing to remove.
        set("")
        type("vvq")
        find("vvq")
        tap(candidate("vvq")!!, hold = 800)
        find("放到首位")
        assertEquals(null, key("删除选词"))
        tap("放到首位")
        waitFor("letters first") { candidateTexts().firstOrNull() == "vvq" }
        tap(candidate("vvq")!!, hold = 800)
        tap("删除选词")
        waitFor("not kept") { Words.get(instrumentation.targetContext).phrases().isEmpty() }
    }

    @Test
    fun numberRow() {
        assertEquals(null, key("1"))
        val height = find("空格").bottom - find("q").top
        KeyboardPrefs.setNumberRow(instrumentation.targetContext, true)
        focus(second)
        first = second
        waitFor("digits") { key("1") != null }
        SystemClock.sleep(500)
        val one = find("1")
        val q = find("q")
        assertTrue("$one above $q", one.bottom <= q.top && one.left == q.left && one.height() < q.height())
        "1234567890".forEach { tap(it.toString()) }
        expect("1234567890")
        set("")
        tap("n"); tap("i")
        find("你")
        tap("2")  // as on the page with the digits: finishes the word
        expect("你2")
        screenshot("numbers")
        val top = find("1").top
        val bottom = find("空格").bottom
        assertTrue(bottom - top > height)
        tap("数字")
        waitFor("digit page") { key("q") == null }
        assertTrue("no jump: ${find("+").top} $top", kotlin.math.abs(find("+").top - top) <= 2)
        assertTrue(kotlin.math.abs(find("空格").bottom - bottom) <= 2)
        tap("符号")
        assertTrue(kotlin.math.abs(find("@").top - find("1").bottom) <= 2)
    }

    @Test
    fun noGermanLettersWithoutGerman() {
        fun secondSymbols() {
            tap("数字"); tap("符号"); tap("更多符号")
            find("„")
        }
        secondSymbols()
        assertNotNull(key("ß"))
        tap("字母")
        KeyboardPrefs.setLanguage(instrumentation.targetContext, CandidateLanguage.German, false)
        focus(second)
        first = second
        SystemClock.sleep(500)
        tap("s", hold = 800)
        expect("/")
        tap("a", hold = 800)
        expect("/-")
        screenshot("no_german")
        secondSymbols()
        for (letter in listOf("ß", "ä", "ö", "ü")) assertEquals(null, key(letter))
        tap("×")
        expect("/-×")
        tap("字母")
        KeyboardPrefs.setLanguage(instrumentation.targetContext, CandidateLanguage.German, true)
        instrumentation.runOnMainSync {
            activity.getSystemService(InputMethodManager::class.java).restartInput(first)
        }
        SystemClock.sleep(500)
        tap("s", hold = 800)
        tap("回车")
        expect("/-×ß")
    }

    private fun screenshot(name: String) {
        SystemClock.sleep(300)
        File(instrumentation.targetContext.cacheDir, "$name.png").outputStream().use {
            automation.takeScreenshot().compress(Bitmap.CompressFormat.PNG, 100, it)
        }
    }

    private fun swipeUp(description: String) {
        // From the top edge of the key, clear of the system's gesture area at the bottom.
        val from = find(description).let { Rect(it.left, it.top + 4, it.right, it.top + 4) }
        val down = SystemClock.uptimeMillis()
        touch(down, MotionEvent.ACTION_DOWN, from)
        for (step in 1..8) {
            SystemClock.sleep(16)
            touch(down, MotionEvent.ACTION_MOVE, Rect(from).apply { offset(0, -25 * step) })
        }
        touch(down, MotionEvent.ACTION_UP, Rect(from).apply { offset(0, -200) })
        SystemClock.sleep(300)
    }

    @Test
    fun swipeUpOnBackspace() {
        set("abc def")
        type("nihao")
        expect("abc defnihao")
        swipeUp("删除")
        expect("abc def")  // only the input
        assertEquals(null, candidate("你好"))
        swipeUp("删除")
        expect("")  // then all text before the cursor
        set("abcdef")
        instrumentation.runOnMainSync { first.setSelection(3) }
        SystemClock.sleep(200)
        swipeUp("删除")
        expect("def")
        assertEquals(0 to 0, selection())
    }

    @Test
    fun undoAfterSwipeUpOnBackspace() {
        val long = "Zeile eins 😊\n" + "wort ".repeat(5000) + "ende"  // more than is read at once
        set(long)
        assertEquals(null, key("撤销删除"))
        swipeUp("删除")
        expect("")
        val emoji = find("表情")
        val undo = find("撤销删除")
        assertTrue("right of the emoji button", undo.left >= emoji.right)
        automation.takeScreenshot().let { shot ->
            File(instrumentation.targetContext.cacheDir, "undo.png").outputStream().use {
                shot.compress(Bitmap.CompressFormat.PNG, 100, it)
            }
        }
        swipeUp("删除")  // nothing left to delete: the text can still come back
        tap("撤销删除")
        expect(long)
        assertEquals(long.length to long.length, selection())
        waitFor("button gone") { key("撤销删除") == null }

        // Only what stood before the cursor goes, with the selection; it comes back in its place.
        set("abcdef")
        instrumentation.runOnMainSync { first.setSelection(2, 4) }
        SystemClock.sleep(200)
        swipeUp("删除")
        expect("ef")
        instrumentation.runOnMainSync { first.setSelection(2) }  // the cursor was moved since
        SystemClock.sleep(200)
        tap("撤销删除")
        expect("abcdef")

        // Typing ends the offer. The cursor stands after what came back.
        swipeUp("删除")
        expect("ef")
        waitFor("button") { key("撤销删除") != null }
        tap("空格")
        waitFor("button gone after typing") { key("撤销删除") == null }
        expect(" ef")

        // Another field never gets the text.
        swipeUp("删除")
        waitFor("button again") { key("撤销删除") != null }
        focus(second)
        waitFor("button gone in the next field") { key("撤销删除") == null }
    }

    /** Plays a recording as fast as somebody speaks. */
    private class Recording(wav: File) : VoiceInput.Samples {
        private val data = wav.readBytes()
        private var at = 44
        override fun read(into: ShortArray): Int {
            SystemClock.sleep(into.size * 1000L / VoiceInput.RATE)
            for (i in into.indices) {
                into[i] = if (at + 1 >= data.size) 0 else {
                    ((data[at].toInt() and 0xFF) or (data[at + 1].toInt() shl 8)).toShort()
                }
                at += 2
            }
            return into.size
        }
        override fun close() = Unit
    }

    private fun allowMicrophone() =
        shell("pm grant ${instrumentation.targetContext.packageName} android.permission.RECORD_AUDIO")

    /**
     * Needs the model and the recordings of its archive: download the model in the settings, and copy
     * test_wavs to files/voice-test. Skipped without them.
     */
    @Test
    fun voiceInput() {
        val context = instrumentation.targetContext
        val wav = File(context.filesDir, "voice-test/1.wav")
        assumeTrue(VoiceModel.LIVE.installed(context) && wav.exists())
        allowMicrophone()
        VoiceInput.microphone = { Recording(wav) }
        try {
            for (round in 0..1) {
                set("前")
                SystemClock.sleep(300)
                val button = find("空格")
                val down = SystemClock.uptimeMillis()
                touch(down, MotionEvent.ACTION_DOWN, button)
                waitFor("listening") { candidate("正在听，松开结束") != null }
                Log.i("KeyboardTest", "listening after ${SystemClock.uptimeMillis() - down} ms")
                waitFor("words while speaking") { text(first).startsWith("前这是第一种") }
                Log.i("KeyboardTest", "first words after ${SystemClock.uptimeMillis() - down} ms")
                if (round == 0) screenshot("voice")
                SystemClock.sleep(maxOf(0, 6500 - (SystemClock.uptimeMillis() - down)))
                val up = SystemClock.uptimeMillis()
                touch(down, MotionEvent.ACTION_UP, button)
                waitFor("end") { key("设置") != null }
                Log.i("KeyboardTest", "done ${SystemClock.uptimeMillis() - up} ms after the release")
                val said = text(first)
                Log.i("KeyboardTest", "recognised $said")
                assertTrue(said, said.startsWith("前这是第一种，第二种叫") && said.trimEnd('？').endsWith("什么意思啊"))
                // The first model does not notice the question.
                val again = VoiceModel.WHOLE.installed(context) && VoiceInput.canHearAgain(context)
                assertEquals(said, again || VoiceModel.MARKS.installed(context), said.endsWith("？"))
            }
            // A key ends it at once, and typing goes on behind the words.
            set("")
            SystemClock.sleep(300)
            val button = find("空格")
            val n = find("n")
            val down = SystemClock.uptimeMillis()
            touch(down, MotionEvent.ACTION_DOWN, button)
            waitFor("words") { text(first).isNotEmpty() }
            touch(down, MotionEvent.ACTION_UP, button)
            tap(n)
            val typed = text(first)
            assertTrue(typed, typed.length > 1 && typed.endsWith("n"))
            SystemClock.sleep(1500)
            expect(typed)
        } finally {
            VoiceInput.microphone = VoiceInput::openMicrophone
        }
    }

    /** The system gives silence to apps that it takes to be in the background. */
    @Test
    fun microphoneWorksInTheKeyboard() {
        val context = instrumentation.targetContext
        assumeTrue(VoiceModel.LIVE.installed(context))
        allowMicrophone()
        val audio = context.getSystemService(android.media.AudioManager::class.java)
        val button = find("空格")
        val down = SystemClock.uptimeMillis()
        touch(down, MotionEvent.ACTION_DOWN, button)
        try {
            waitFor("recording") { audio.activeRecordingConfigurations.isNotEmpty() }
            SystemClock.sleep(500)
            assertTrue(audio.activeRecordingConfigurations.none { it.isClientSilenced })
        } finally {
            touch(down, MotionEvent.ACTION_UP, button)
        }
        waitFor("recording ends") { audio.activeRecordingConfigurations.isEmpty() }
    }

    /** Holding Enter is Enter; so is Space a space when it is tapped. */
    @Test
    fun onlyHoldingSpaceSpeaks() {
        type("ni")
        waitFor("candidates") { candidate("你") != null }
        tap("回车", hold = 900)
        expect("ni")
        assertEquals(null, candidate("正在听，松开结束"))
        tap("空格")
        expect("ni ")
    }

    @Test
    fun settingsButtonWithoutCandidates() {
        assertNotNull(key("设置"))
        type("ni")
        waitFor("candidates") { candidate("你") != null }
        assertEquals(null, key("设置"))
        tap("删除"); tap("删除")
        waitFor("settings button") { key("设置") != null }
        tap("设置")
        waitFor("settings") {
            var open = false
            instrumentation.runOnMainSync {
                open = ActivityLifecycleMonitorRegistry.getInstance().getActivitiesInStage(Stage.RESUMED)
                    .any { it is SettingsActivity }
            }
            open
        }
        instrumentation.runOnMainSync {
            ActivityLifecycleMonitorRegistry.getInstance().getActivitiesInStage(Stage.RESUMED)
                .filterIsInstance<SettingsActivity>().forEach { it.finish() }
        }
    }

    @Test
    fun symbolsAboveTheLetters() {
        swipeUp("q")
        expect("1")
        swipeUp("p")
        expect("10")
        tap("g", hold = 800)
        expect("10(")
        swipeUp("k")
        expect("10(“")
        swipeUp("z")
        expect("10(“@")
        // a, o, u and s keep their German letter on a long press; the symbol is a swipe away.
        swipeUp("a")
        expect("10(“@-")
        tap("a", hold = 800)
        expect("10(“@-ä")
    }

    @Test
    fun spaceBesideTheSecondRow() {
        // The second row is half a key narrower on each side; a touch there goes to a or l.
        val q = find("q")
        val p = find("p")
        val row = find("a").centerY()
        val left = q.left + q.width() / 5
        val right = p.right - p.width() / 5
        tap(Rect(left, row, left, row))
        tap(Rect(right, row, right, row))
        expect("al")
    }

    @Test
    fun numberPad() {
        tap("数字")
        "123456789".forEach { tap(it.toString()) }
        tap("0")
        tap("+"); tap("-"); tap("*"); tap("."); tap("@")
        expect("1234567890+-*.@")
        tap("字母")
        type("a")
        expect("1234567890+-*.@a")
    }

    @Test
    fun numberFieldShowsDigits() {
        useField(InputType.TYPE_CLASS_NUMBER)
        tap("1")
        tap("2")
        expect("12")
    }
}
