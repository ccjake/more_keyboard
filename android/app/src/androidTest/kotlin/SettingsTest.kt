package io.github.ccjake.morekeyboard

import android.app.Instrumentation
import android.content.Intent
import android.graphics.Rect
import android.os.ParcelFileDescriptor
import android.os.SystemClock
import android.view.InputDevice
import android.view.accessibility.AccessibilityWindowInfo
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
        val id = "${context.packageName}/.MoreKeyboardService"
        shell("ime enable $id")
        shell("ime set $id")
        // A test that failed mid-drag may have left a finger down.
        val now = SystemClock.uptimeMillis()
        inject(now, MotionEvent.ACTION_CANCEL, 0f, 0f, check = false)
    }

    private fun shell(command: String): String =
        ParcelFileDescriptor.AutoCloseInputStream(instrumentation.uiAutomation.executeShellCommand(command)).use {
            String(it.readBytes())
        }

    /** A real finger tap in the middle of [v], as the user does it (not performClick). */
    private fun tapView(v: View) {
        val at = IntArray(2)
        instrumentation.runOnMainSync { v.getLocationOnScreen(at) }
        val x = at[0] + v.width / 2f
        val y = at[1] + v.height / 2f
        val down = SystemClock.uptimeMillis()
        inject(down, MotionEvent.ACTION_DOWN, x, y)
        inject(down, MotionEvent.ACTION_UP, x, y)
        instrumentation.waitForIdleSync()
    }

    /** Bounds of a view in the keyboard window, by its description. */
    private fun keyboardNode(description: String): Rect? {
        var found: Rect? = null
        fun visit(node: AccessibilityNodeInfo?) {
            if (node == null || found != null) return
            if (node.isVisibleToUser && node.contentDescription?.toString() == description) {
                node.refresh()
                found = Rect().also(node::getBoundsInScreen)
                return
            }
            for (i in 0 until node.childCount) visit(node.getChild(i))
        }
        instrumentation.uiAutomation.windows
            .filter { it.type == AccessibilityWindowInfo.TYPE_INPUT_METHOD }
            .forEach { visit(it.root) }
        return found
    }

    private fun inject(down: Long, action: Int, x: Float, y: Float, check: Boolean = true) {
        val props = arrayOf(MotionEvent.PointerProperties().apply { id = 0; toolType = MotionEvent.TOOL_TYPE_FINGER })
        val coords = arrayOf(MotionEvent.PointerCoords().apply { this.x = x; this.y = y; pressure = 1f; size = 1f })
        val e = MotionEvent.obtain(
            down, SystemClock.uptimeMillis(), action, 1, props, coords, 0, 0, 1f, 1f, 0, 0,
            InputDevice.SOURCE_TOUCHSCREEN, 0,
        )
        val ok = instrumentation.uiAutomation.injectInputEvent(e, false)
        if (check) assertTrue(ok)
        SystemClock.sleep(10)
        e.recycle()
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
    fun shuangpinSwitch() {
        KeyboardPrefs.setShuangpin(context, false)
        openPage(SettingsActivity.PAGE_MAIN)
        val entry = waitView("小鹤双拼")
        try {
            instrumentation.runOnMainSync { (entry.parent as View).performClick() }
            instrumentation.waitForIdleSync()
            assertEquals(true, KeyboardPrefs.shuangpin(context))
            instrumentation.runOnMainSync { (entry.parent as View).performClick() }
            instrumentation.waitForIdleSync()
            assertEquals(false, KeyboardPrefs.shuangpin(context))
        } finally {
            KeyboardPrefs.setShuangpin(context, false)
            Dictionaries.applyLanguages(context)
        }
    }

    @Test
    fun englishPunctuationSwitch() {
        KeyboardPrefs.setEnglishPunct(context, false)
        openPage(SettingsActivity.PAGE_MAIN)
        val entry = waitView("只用英语标点")
        assertEquals(false, KeyboardPrefs.englishPunct(context))
        instrumentation.runOnMainSync { (entry.parent as View).performClick() }
        instrumentation.waitForIdleSync()
        assertEquals(true, KeyboardPrefs.englishPunct(context))
        instrumentation.runOnMainSync { (entry.parent as View).performClick() }
        instrumentation.waitForIdleSync()
        assertEquals(false, KeyboardPrefs.englishPunct(context))
    }

    @Test
    fun numberRowSwitch() {
        KeyboardPrefs.setNumberRow(context, false)
        openPage(SettingsActivity.PAGE_MAIN)
        val entry = waitView("数字行")
        instrumentation.runOnMainSync { (entry.parent as View).performClick() }
        assertEquals(true, KeyboardPrefs.numberRow(context))
        instrumentation.runOnMainSync { (entry.parent as View).performClick() }
        assertEquals(false, KeyboardPrefs.numberRow(context))
    }

    @Test
    fun phrases() {
        Words.resetForTests(context)
        val words = Words.get(context)
        fun fill(code: String?, text: String?) {
            val automation = instrumentation.uiAutomation
            waitFor("fields") {
                val fields = ArrayList<AccessibilityNodeInfo>()
                fun visit(node: AccessibilityNodeInfo?) {
                    if (node == null) return
                    if (node.className == "android.widget.EditText") fields += node
                    for (i in 0 until node.childCount) visit(node.getChild(i))
                }
                automation.windows.filter { it.type == AccessibilityWindowInfo.TYPE_APPLICATION }.forEach { visit(it.root) }
                fun put(node: AccessibilityNodeInfo, value: String) = node.performAction(
                    AccessibilityNodeInfo.ACTION_SET_TEXT,
                    android.os.Bundle().apply {
                        putCharSequence(AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE, value)
                    },
                )
                fields.size == 2 && (code == null || put(fields[0], code)) && (text == null || put(fields[1], text))
            }
            instrumentation.waitForIdleSync()
        }
        try {
            openPage(SettingsActivity.PAGE_PHRASES)
            clickText("添加自造词")
            fill("1 d", "上海")
            clickText("保存")
            SystemClock.sleep(300)
            assertEquals("no blank in a code", emptyList<Phrase>(), words.phrases())
            fill("DZ", " 上海市 ")
            clickText("保存")
            waitView("dz  →  上海市")
            assertEquals(listOf(Phrase("dz", "上海市")), words.phrases())
            clickText("dz  →  上海市")
            fill(null, "北京市")
            clickText("保存")
            waitView("dz  →  北京市")
            assertEquals(listOf(Phrase("dz", "北京市")), words.phrases())
            clickText("dz  →  北京市")
            clickText("删除")
            waitFor("empty") { words.phrases().isEmpty() }
            clickText("添加自造词")
            fill("2DZ", "南京市")
            clickText("保存")
            waitView("2dz  →  南京市")
            words.pin(Phrase("a", "b").key)
            words.learn(listOf(WordKey(1, "tang ping", "躺平")))
            openPage(SettingsActivity.PAGE_MAIN)
            waitView("2 条")
            clickText("初始化词库")
            clickText("取消")
            assertEquals(1, words.liveTexts().size)
            clickText("初始化词库")
            clickText("初始化")
            waitFor("forgotten") { words.liveTexts().isEmpty() }
            assertEquals("phrases stay", 2, words.phrases().size)
            words.learn(listOf(WordKey(1, "tang ping", "躺平")))
            openPage(SettingsActivity.PAGE_PHRASES)
            clickText("清空自造词")
            clickText("清空")
            waitFor("cleared") { words.phrases().isEmpty() }
            assertEquals("learned words stay", 1, words.liveTexts().size)
        } finally {
            Words.resetForTests(context)
        }
    }

    @Test
    fun languagesAndVersion() {
        KeyboardPrefs.setLanguage(context, CandidateLanguage.Chinese, true)
        KeyboardPrefs.setLanguage(context, CandidateLanguage.German, true)
        KeyboardPrefs.setLanguage(context, CandidateLanguage.English, false)
        openPage(SettingsActivity.PAGE_MAIN)
        waitView("中文、德语")
        openPage(SettingsActivity.PAGE_LANGUAGES)
        fun box(text: String) = waitView(text) as android.widget.CheckBox
        fun click(text: String) {
            val b = box(text)
            instrumentation.runOnMainSync { b.performClick() }
            instrumentation.waitForIdleSync()
        }
        try {
            assertEquals(listOf(true, true, false), listOf("中文", "德语", "英语").map { box(it).isChecked })
            click("英语")
            assertEquals(CandidateLanguage.entries.toSet(), KeyboardPrefs.languages(context))
            click("中文")
            click("德语")
            click("英语")  // the last one stays on
            assertEquals(setOf(CandidateLanguage.English), KeyboardPrefs.languages(context))
            assertEquals(true, box("英语").isChecked)
        } finally {
            KeyboardPrefs.setLanguage(context, CandidateLanguage.Chinese, true)
            KeyboardPrefs.setLanguage(context, CandidateLanguage.German, true)
            KeyboardPrefs.setLanguage(context, CandidateLanguage.English, false)
            Dictionaries.applyLanguages(context)
        }
        val version = context.packageManager.getPackageInfo(context.packageName, 0).versionName
        openPage(SettingsActivity.PAGE_MAIN)
        waitView("版本 $version")
        waitView("检查更新")
    }

    @Test
    fun vibrationSlider() {
        KeyboardPrefs.setVibration(context, 40)
        try {
            openPage(SettingsActivity.PAGE_MAIN)
            waitView("40%")
            val slider = view("按键震动") as android.widget.SeekBar
            scrollTo(slider)
            val at = IntArray(2)
            instrumentation.runOnMainSync { slider.getLocationOnScreen(at) }
            val y = at[1] + slider.height / 2f
            val down = SystemClock.uptimeMillis()
            inject(down, MotionEvent.ACTION_DOWN, at[0] + slider.width * 0.4f, y)
            for (i in 1..10) inject(down, MotionEvent.ACTION_MOVE, at[0] + slider.width * (0.4f + 0.06f * i), y)
            inject(down, MotionEvent.ACTION_UP, at[0] + slider.width.toFloat() - 1, y)
            instrumentation.waitForIdleSync()
            assertEquals(100, KeyboardPrefs.vibration(context))
            waitView("100%")
        } finally {
            KeyboardPrefs.setVibration(context, KeyboardPrefs.DEFAULT_VIBRATION)
        }
    }

    @Test
    fun layoutPage() {
        val stored = KeyboardPrefs.prefs(context)
        stored.edit().putString(KeyboardPrefs.KEY_LAYOUT, KeyboardPrefs.LAYOUT_QWERTY).commit()
        try {
            openPage(SettingsActivity.PAGE_MAIN)
            waitView("QWERTY")
            val monitor = instrumentation.addMonitor(SettingsActivity::class.java.name, null, false)
            val entry = waitView("键盘布局")
            instrumentation.runOnMainSync { (entry.parent as View).performClick() }
            val page = instrumentation.waitForMonitorWithTimeout(monitor, 5000) as SettingsActivity
            instrumentation.removeMonitor(monitor)
            assertEquals(SettingsActivity.PAGE_LAYOUT, page.intent.getStringExtra(SettingsActivity.EXTRA_PAGE))
            instrumentation.runOnMainSync { page.finish() }
            openPage(SettingsActivity.PAGE_LAYOUT)
            val qwertz = waitView("QWERTZ")
            instrumentation.runOnMainSync { qwertz.performClick() }
            instrumentation.waitForIdleSync()
            assertEquals(KeyboardPrefs.LAYOUT_QWERTZ, stored.getString(KeyboardPrefs.KEY_LAYOUT, null))
        } finally {
            stored.edit().putString(KeyboardPrefs.KEY_LAYOUT, KeyboardPrefs.LAYOUT_QWERTY).commit()
        }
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
        waitView("100%")
        val entry = waitView("键盘高度")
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
        assertNotNull(view("A：全选"))
        assertNotNull(view("C：复制"))
        val w = view("W：未设置")
        assertNotNull(w)
        scrollTo(w!!)
        tapView(w)
        clickText("剪切")
        waitFor("w is cut") { KeyboardPrefs.modifierActions(context)['w'] == ModifierAction.Command(Shortcut.Cut) }
        waitFor("key label") { view("W：剪切") != null }
        // Taking it away again.
        tapView(view("W：剪切")!!)
        clickText("未设置")
        waitFor("w is free") { KeyboardPrefs.modifierActions(context)['w'] == null }
    }

    @Test
    fun dragTheRealKeyboard() {
        openPage(SettingsActivity.PAGE_HEIGHT)
        // The page opens the keyboard at the bottom, with the bar above its keys.
        // Wait until the keyboard has slid in: the bar stays put, right above the keys.
        var last: Rect? = null
        waitFor("resize bar") {
            val now = keyboardNode("拖动调节键盘高度")
            val q = keyboardNode("q")
            val settled = now != null && q != null && now == last && now.bottom <= q.top
            last = now
            if (!settled) SystemClock.sleep(200)
            settled
        }
        val bar = last!!
        val before = keyboardNode("q")!!.height()
        val x = bar.exactCenterX()
        val y = bar.exactCenterY()
        val down = SystemClock.uptimeMillis()
        inject(down, MotionEvent.ACTION_DOWN, x, y)
        try {
            // Drag up: the keys grow while the finger moves.
            for (step in 1..10) {
                inject(down, MotionEvent.ACTION_MOVE, x, y - 15f * step)
                SystemClock.sleep(20)
            }
            waitFor("keys grow") { (keyboardNode("q")?.height() ?: 0) > before }
        } finally {
            inject(down, MotionEvent.ACTION_UP, x, y - 150f, check = false)
        }
        waitFor("saved") { KeyboardPrefs.keyHeightPercent(context) > 100 }
        val percent = KeyboardPrefs.keyHeightPercent(context)
        assertTrue("$percent", percent <= KeyboardPrefs.MAX_KEY_HEIGHT && percent % 5 == 0)
        waitFor("label") { view("键盘高度 $percent%") != null }
        // Back to the default: the keyboard follows.
        clickText("恢复默认")
        waitFor("reset") { KeyboardPrefs.keyHeightPercent(context) == 100 }
        waitFor("keys back") { keyboardNode("q")?.height() == before }
    }
}
