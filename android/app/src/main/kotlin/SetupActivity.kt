package io.github.ccjake.morekeyboard

import android.app.Activity
import android.content.Intent
import android.os.Bundle
import android.provider.Settings
import android.view.ViewGroup
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.RadioGroup
import android.widget.ScrollView
import android.widget.TextView

class SetupActivity : Activity() {
    private lateinit var enableStatus: TextView
    private lateinit var chooseStatus: TextView

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val pad = (16 * resources.displayMetrics.density).toInt()
        val root = LinearLayout(this)
        root.orientation = LinearLayout.VERTICAL
        root.setPadding(pad, pad, pad, pad)

        enableStatus = statusView()
        chooseStatus = statusView()
        root.addView(stepButton(R.string.setup_enable) {
            startActivity(Intent(Settings.ACTION_INPUT_METHOD_SETTINGS))
        })
        root.addView(enableStatus)
        root.addView(stepButton(R.string.setup_choose) {
            val imm = getSystemService(INPUT_METHOD_SERVICE) as InputMethodManager
            imm.showInputMethodPicker()
        })
        root.addView(chooseStatus)

        val tryField = EditText(this)
        tryField.hint = getString(R.string.setup_try)
        tryField.layoutParams = LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,
        )
        root.addView(tryField)

        val layoutTitle = TextView(this)
        layoutTitle.text = getString(R.string.setup_layout)
        layoutTitle.setPadding(0, pad, 0, 0)
        root.addView(layoutTitle)

        val prefs = getSharedPreferences(PREFS, MODE_PRIVATE)
        val group = RadioGroup(this)
        val qwerty = RadioButton(this)
        qwerty.id = ID_QWERTY
        qwerty.text = getString(R.string.setup_qwerty)
        val qwertz = RadioButton(this)
        qwertz.id = ID_QWERTZ
        qwertz.text = getString(R.string.setup_qwertz)
        group.addView(qwerty)
        group.addView(qwertz)
        if (prefs.getString(KEY_LAYOUT, LAYOUT_QWERTY) == LAYOUT_QWERTZ) {
            qwertz.isChecked = true
        } else {
            qwerty.isChecked = true
        }
        group.setOnCheckedChangeListener { _, checkedId ->
            val value = if (checkedId == ID_QWERTZ) LAYOUT_QWERTZ else LAYOUT_QWERTY
            prefs.edit().putString(KEY_LAYOUT, value).apply()
        }
        root.addView(group)

        root.addView(stepButton(R.string.setup_sync) {
            startActivity(Intent(this, SyncActivity::class.java))
        })

        val scroll = ScrollView(this)
        scroll.fitsSystemWindows = true  // edge to edge since Android 15
        scroll.addView(root)
        setContentView(scroll)
        refreshStatus()
    }

    override fun onResume() {
        super.onResume()
        refreshStatus()
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        refreshStatus()
    }

    private fun refreshStatus() {
        if (!::enableStatus.isInitialized) return
        enableStatus.text = getString(if (isEnabled()) R.string.setup_done else R.string.setup_todo)
        chooseStatus.text = getString(if (isChosen()) R.string.setup_done else R.string.setup_todo)
    }

    private fun isEnabled(): Boolean {
        val imm = getSystemService(INPUT_METHOD_SERVICE) as InputMethodManager
        val enabled = imm.enabledInputMethodList
        for (info in enabled) {
            if (info.packageName == packageName && info.serviceName == MoreKeyboardService::class.java.name) {
                return true
            }
        }
        return false
    }

    private fun isChosen(): Boolean {
        val current = Settings.Secure.getString(contentResolver, Settings.Secure.DEFAULT_INPUT_METHOD)
        return current != null && current.startsWith("$packageName/")
    }

    private fun stepButton(label: Int, click: () -> Unit): Button {
        val button = Button(this)
        button.text = getString(label)
        button.setOnClickListener { click() }
        return button
    }

    private fun statusView(): TextView {
        val view = TextView(this)
        val pad = (8 * resources.displayMetrics.density).toInt()
        view.setPadding(0, 0, 0, pad)
        return view
    }

    private companion object {
        const val PREFS = "keyboard"
        const val KEY_LAYOUT = "layout"
        const val LAYOUT_QWERTY = "qwerty"
        const val LAYOUT_QWERTZ = "qwertz"
        const val ID_QWERTY = 1
        const val ID_QWERTZ = 2
    }
}
