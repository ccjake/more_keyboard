package io.github.ccjake.morekeyboard

import android.app.Activity
import android.content.Intent
import android.os.Bundle
import android.provider.Settings
import android.view.ViewGroup
import android.view.inputmethod.InputMethodManager
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView

class SetupActivity : Activity() {
    private lateinit var enableRow: LinearLayout
    private lateinit var chooseRow: LinearLayout

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val ui = SettingsUi(this)
        val root = ui.page()
        root.addView(ui.section(getString(R.string.setup_steps)))
        val steps = ui.card()
        enableRow = ui.row(getString(R.string.setup_enable), null) {
            startActivity(Intent(Settings.ACTION_INPUT_METHOD_SETTINGS))
        }
        chooseRow = ui.row(getString(R.string.setup_choose), null) {
            val imm = getSystemService(INPUT_METHOD_SERVICE) as InputMethodManager
            imm.showInputMethodPicker()
        }
        ui.addRows(steps, enableRow, chooseRow)
        root.addView(steps)

        root.addView(ui.section(getString(R.string.setup_try_title)))
        val tryCard = ui.card()
        val tryField = EditText(this)
        tryField.hint = getString(R.string.setup_try)
        tryField.background = null
        tryField.minHeight = ui.dp(56)
        tryField.setPadding(ui.dp(16), ui.dp(8), ui.dp(16), ui.dp(8))
        tryField.layoutParams = LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,
        )
        tryCard.addView(tryField)
        root.addView(tryCard)

        root.addView(ui.section(""))
        val more = ui.card()
        ui.addRows(
            more,
            ui.row(getString(R.string.setup_settings), null) {
                startActivity(Intent(this, SettingsActivity::class.java))
            },
        )
        root.addView(more)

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
        if (!::enableRow.isInitialized) return
        val ui = SettingsUi(this)
        ui.setValue(enableRow, getString(if (isEnabled()) R.string.setup_done else R.string.setup_todo))
        ui.setValue(chooseRow, getString(if (isChosen()) R.string.setup_done else R.string.setup_todo))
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
}
