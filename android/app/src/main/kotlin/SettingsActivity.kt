package io.github.ccjake.morekeyboard

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.content.SharedPreferences
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Bundle
import android.provider.Settings
import android.text.InputType
import android.text.TextUtils
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.RadioGroup
import android.widget.ScrollView
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast

class SettingsActivity : Activity() {
    private lateinit var heightLabel: TextView
    private lateinit var preview: KeyboardPreview
    private var heightPercent = 100

    private var page = PAGE_MAIN
    private var heightEntry: LinearLayout? = null
    private var englishPunctSwitch: Switch? = null
    private var shuangpinSwitch: Switch? = null
    private var numberRowSwitch: Switch? = null
    private var phraseEntry: LinearLayout? = null
    private var phraseList: LinearLayout? = null
    private var voiceEntry: LinearLayout? = null
    private var voiceModelRow: LinearLayout? = null
    private var voicePermissionRow: LinearLayout? = null
    private var langZh: CheckBox? = null
    private var langDe: CheckBox? = null
    private var langEn: CheckBox? = null
    private var refreshingLangs = false
    private var previewReady = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        page = intent.getStringExtra(EXTRA_PAGE) ?: PAGE_MAIN
        val pad = pad()
        val root = LinearLayout(this)
        root.orientation = LinearLayout.VERTICAL
        root.setPadding(pad, pad, pad, pad)
        if (page == PAGE_HEIGHT) {
            buildHeightPage(root)
            val frame = android.widget.FrameLayout(this)
            frame.fitsSystemWindows = true
            frame.addView(root)
            refreshFromPrefs()
            setContentView(frame)
            return
        }
        root.setPadding(ui.dp(16), ui.dp(8), ui.dp(16), ui.dp(24))
        when (page) {
            PAGE_MODIFIER -> buildModifierPage(root)
            PAGE_LANGUAGES -> buildLanguagePage(root)
            PAGE_LAYOUT -> buildLayoutPage(root)
            PAGE_PHRASES -> buildPhrasePage(root)
            PAGE_VOICE -> buildVoicePage(root)
            else -> buildMainPage(root)
        }
        val scroll = ScrollView(this)
        scroll.fitsSystemWindows = true
        scroll.addView(root)
        refreshFromPrefs()
        setContentView(scroll)
    }

    private val ui by lazy { SettingsUi(this) }
    private var layoutEntry: LinearLayout? = null
    private var languageEntry: LinearLayout? = null

    private fun buildMainPage(root: LinearLayout) {
        root.addView(ui.section(getString(R.string.settings_keyboard)))
        val keyboard = ui.card()
        val height = ui.row(getString(R.string.settings_height_title), null) { open(PAGE_HEIGHT) }
        heightEntry = height
        val layout = ui.row(getString(R.string.setup_layout), null) { open(PAGE_LAYOUT) }
        layoutEntry = layout
        ui.addRows(
            keyboard,
            height,
            layout,
            numberRowRow(),
            ui.row(getString(R.string.settings_modifier_title), null) { open(PAGE_MODIFIER) },
            vibrationRow(),
        )
        root.addView(keyboard)

        root.addView(ui.section(getString(R.string.settings_typing)))
        val typing = ui.card()
        val languages = ui.row(getString(R.string.settings_candidate_languages), null) { open(PAGE_LANGUAGES) }
        languageEntry = languages
        val toggle = Switch(this)
        toggle.isChecked = KeyboardPrefs.englishPunct(this)
        englishPunctSwitch = toggle
        val punct = ui.switchRow(
            getString(R.string.settings_english_punct),
            getString(R.string.settings_english_punct_note),
            toggle,
        ) {
            val on = !KeyboardPrefs.englishPunct(this)
            KeyboardPrefs.setEnglishPunct(this, on)
            toggle.isChecked = on
        }
        val doublePinyin = Switch(this)
        doublePinyin.isChecked = KeyboardPrefs.shuangpin(this)
        shuangpinSwitch = doublePinyin
        val shuangpin = ui.switchRow(
            getString(R.string.settings_shuangpin),
            getString(R.string.settings_shuangpin_note),
            doublePinyin,
        ) {
            val on = !KeyboardPrefs.shuangpin(this)
            KeyboardPrefs.setShuangpin(this, on)
            doublePinyin.isChecked = on
            Dictionaries.applyLanguages(this)
        }
        val phrases = ui.row(getString(R.string.settings_phrases), null) { open(PAGE_PHRASES) }
        phraseEntry = phrases
        val voice = ui.row(getString(R.string.settings_voice), null) { open(PAGE_VOICE) }
        voiceEntry = voice
        val forget = ui.row(getString(R.string.settings_forget), null) { askToForget() }
        ui.addRows(typing, languages, shuangpin, phrases, forget, voice, punct)
        root.addView(typing)

        root.addView(ui.section(getString(R.string.settings_group)))
        val group = ui.card()
        ui.addRows(
            group,
            ui.row(getString(R.string.settings_group_open), null) {
                startActivity(Intent(this, SyncActivity::class.java))
            },
        )
        root.addView(group)

        root.addView(ui.section(getString(R.string.settings_about)))
        @Suppress("DEPRECATION")
        val versionName = packageManager.getPackageInfo(packageName, 0).versionName ?: ""
        val about = ui.card()
        val version = ui.row(getString(R.string.settings_version, versionName), getString(R.string.update_check)) {
            checkForUpdate(versionName)
        }
        val line = ui.note(getString(R.string.settings_about_line))
        line.setPadding(ui.dp(16), ui.dp(12), ui.dp(16), ui.dp(12))
        ui.addRows(about, version, line)
        root.addView(about)
    }

    private fun numberRowRow(): LinearLayout {
        val toggle = Switch(this)
        toggle.isChecked = KeyboardPrefs.numberRow(this)
        numberRowSwitch = toggle
        return ui.switchRow(
            getString(R.string.settings_number_row),
            getString(R.string.settings_number_row_note),
            toggle,
        ) {
            val on = !KeyboardPrefs.numberRow(this)
            KeyboardPrefs.setNumberRow(this, on)
            toggle.isChecked = on
        }
    }

    private fun ask(message: String, action: Int, run: () -> Unit) {
        AlertDialog.Builder(this)
            .setMessage(message)
            .setPositiveButton(action) { _, _ -> run() }
            .setNegativeButton(R.string.sync_cancel, null)
            .show()
    }

    private fun askToForget() = ask(getString(R.string.settings_forget_ask), R.string.settings_forget_do) {
        val changed = Words.get(this).forgetLearned()
        val message = if (changed) R.string.settings_forget_done else R.string.settings_forget_nothing
        Toast.makeText(this, message, Toast.LENGTH_LONG).show()
    }

    /** The user's own words: a code of letters and digits, and the text it gives. */
    private fun buildPhrasePage(root: LinearLayout) {
        title = getString(R.string.settings_phrases)
        root.addView(ui.section(getString(R.string.settings_phrases_note)))
        val add = ui.card()
        ui.addRows(add, ui.row(getString(R.string.phrase_add), null) { editPhrase(null) })
        root.addView(add)
        val list = LinearLayout(this)
        list.orientation = LinearLayout.VERTICAL
        phraseList = list
        root.addView(list)
    }

    private fun refreshPhrases() {
        val list = phraseList ?: return
        list.removeAllViews()
        val phrases = Words.get(this).phrases()
        if (phrases.isEmpty()) return
        val clear = ui.card()
        ui.addRows(
            clear,
            ui.row(getString(R.string.phrase_clear), null) {
                ask(getString(R.string.phrase_clear_ask), R.string.phrase_clear_do) {
                    Words.get(this).removeAllPhrases()
                    refreshPhrases()
                }
            },
        )
        list.addView(clear)
        list.addView(ui.section(getString(R.string.phrase_list)))
        val card = ui.card()
        val rows = phrases.map { phrase ->
            val row = ui.row("${phrase.code}  →  ${phrase.text}", null) { editPhrase(phrase) }
            (row.getChildAt(0) as TextView).apply {
                maxLines = 2
                ellipsize = TextUtils.TruncateAt.END
            }
            row
        }
        ui.addRows(card, *rows.toTypedArray())
        list.addView(card)
    }

    private fun editPhrase(old: Phrase?) {
        val box = LinearLayout(this)
        box.orientation = LinearLayout.VERTICAL
        box.setPadding(ui.dp(24), ui.dp(8), ui.dp(24), 0)
        fun field(label: Int, type: Int, value: String?): EditText {
            val field = EditText(this)
            field.inputType = type
            field.setText(value ?: "")
            field.setSelection(field.text.length)
            val name = ui.note(getString(label))
            name.id = View.generateViewId()
            field.id = View.generateViewId()
            name.labelFor = field.id
            box.addView(name)
            box.addView(field)
            return field
        }
        // As a visible password the letters arrive as they are, without candidates.
        val code = field(
            R.string.phrase_code,
            InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD or
                InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS,
            old?.code,
        )
        val text = field(R.string.phrase_text, InputType.TYPE_CLASS_TEXT, old?.text)
        val builder = AlertDialog.Builder(this)
            .setTitle(if (old == null) R.string.phrase_add else R.string.phrase_edit)
            .setView(box)
            .setPositiveButton(R.string.phrase_save, null)
            .setNegativeButton(R.string.sync_cancel, null)
        if (old != null) {
            builder.setNeutralButton(R.string.phrase_delete) { _, _ ->
                Words.get(this).remove(old.key)
                refreshPhrases()
            }
        }
        val dialog = builder.create()
        dialog.window?.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_VISIBLE)
        dialog.show()
        dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
            if (savePhrase(old, code, text)) {
                dialog.dismiss()
                refreshPhrases()
            }
        }
        code.requestFocus()
    }

    private fun savePhrase(old: Phrase?, codeField: EditText, textField: EditText): Boolean {
        val code = Phrase.codeOf(codeField.text.toString().trim())
        val text = textField.text.toString().trim()
        if (code == null) {
            codeField.error = getString(R.string.phrase_bad_code)
            codeField.requestFocus()
            return false
        }
        if (!Phrase.validText(text)) {
            textField.error = getString(if (text.isEmpty()) R.string.phrase_no_text else R.string.phrase_bad_text)
            textField.requestFocus()
            return false
        }
        val phrase = Phrase(code, text)
        if (phrase == old) return true
        val words = Words.get(this)
        if (old != null) words.remove(old.key)
        if (words.pin(phrase.key)) return true
        Toast.makeText(this, R.string.phrase_too_many, Toast.LENGTH_LONG).show()
        return false
    }

    private fun buildVoicePage(root: LinearLayout) {
        title = getString(R.string.settings_voice)
        root.addView(ui.section(getString(R.string.settings_voice_note)))
        val card = ui.card()
        val model = ui.row(getString(R.string.voice_model), null) { tapVoiceModel() }
        voiceModelRow = model
        val permission = ui.row(getString(R.string.voice_permission), null) { askForMicrophone() }
        voicePermissionRow = permission
        ui.addRows(card, model, permission)
        root.addView(card)
        root.addView(ui.section(getString(R.string.settings_voice_credit)))
    }

    private fun microphoneAllowed() =
        checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED

    private fun askForMicrophone() {
        if (!microphoneAllowed()) requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), REQUEST_MICROPHONE)
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, results: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, results)
        refreshVoice()
        if (requestCode != REQUEST_MICROPHONE || results.isEmpty() || microphoneAllowed()) return
        // Refused for good: the system does not ask again, only its settings help.
        if (!shouldShowRequestPermissionRationale(Manifest.permission.RECORD_AUDIO)) {
            startActivity(
                Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", packageName, null)),
            )
        }
    }

    private fun tapVoiceModel() {
        fun download() {
            VoiceModels.download(this)
            askForMicrophone()
        }
        val missing = VoiceModels.missing(this)
        val size = megabytes(missing.sumOf { it.size })
        when (VoiceModels.state(this)) {
            VoiceModels.State.Missing -> {
                val unpacked = megabytes(missing.sumOf { it.unpacked })
                val question = getString(R.string.voice_model_ask, size, unpacked)
                val without = if (VoiceInput.canHearAgain(this)) "" else "\n\n" + getString(R.string.voice_model_little_memory)
                ask(question + without, R.string.voice_model_download) { download() }
            }
            VoiceModels.State.Partial -> AlertDialog.Builder(this)
                .setMessage(getString(R.string.voice_model_partial_ask, size))
                .setPositiveButton(R.string.voice_model_download) { _, _ -> download() }
                .setNeutralButton(R.string.voice_model_delete) { _, _ -> askToDeleteVoiceModel() }
                .setNegativeButton(R.string.sync_cancel, null)
                .show()
            VoiceModels.State.Ready -> askToDeleteVoiceModel()
            else -> ask(getString(R.string.voice_model_stop_ask), R.string.voice_model_stop) { VoiceModels.cancel() }
        }
    }

    private fun askToDeleteVoiceModel() =
        ask(getString(R.string.voice_model_delete_ask), R.string.voice_model_delete) { VoiceModels.delete(this) }

    private fun megabytes(bytes: Long) = (bytes / 1_000_000).toInt()

    private fun refreshVoice() {
        val shown = when (val state = VoiceModels.state(this)) {
            VoiceModels.State.Missing -> getString(R.string.voice_model_missing)
            VoiceModels.State.Partial -> getString(R.string.voice_model_partial)
            VoiceModels.State.Ready -> getString(R.string.voice_model_ready)
            is VoiceModels.State.Unpacking -> getString(R.string.voice_model_unpacking, state.percent)
            is VoiceModels.State.Downloading -> getString(R.string.voice_model_downloading, state.percent)
        }
        voiceEntry?.let { ui.setValue(it, shown) }
        voiceModelRow?.let { ui.setValue(it, shown) }
        voicePermissionRow?.let {
            val text = if (microphoneAllowed()) R.string.voice_permission_on else R.string.voice_permission_off
            ui.setValue(it, getString(text))
        }
    }

    private fun onVoiceModelChange(failure: VoiceModels.Failure?) {
        refreshVoice()
        val message = when (failure) {
            VoiceModels.Failure.NoSpace ->
                getString(R.string.voice_model_no_space, megabytes(VoiceModels.spaceFor(VoiceModels.missing(this))))
            VoiceModels.Failure.Download -> getString(R.string.voice_model_failed)
            VoiceModels.Failure.Cancelled, null -> return
        }
        Toast.makeText(this, message, Toast.LENGTH_LONG).show()
    }

    override fun onPause() {
        VoiceModels.onChange = null
        super.onPause()
    }

    private fun vibrationRow(): LinearLayout {
        fun shown(strength: Int) = if (strength == 0) getString(R.string.settings_vibration_off) else "$strength%"
        val haptics = Haptics(this)
        val strength = KeyboardPrefs.vibration(this)
        val slider = ui.sliderRow(
            getString(R.string.settings_vibration),
            getString(R.string.settings_vibration_note),
            strength,
            ::shown,
        ) {
            KeyboardPrefs.setVibration(this, it)
            haptics.strength = it
            haptics.tick()
        }
        return slider
    }

    private fun open(target: String) {
        startActivity(Intent(this, SettingsActivity::class.java).putExtra(EXTRA_PAGE, target))
    }

    /** Candidate languages: three boxes in a card, and a note. */
    private fun buildLanguagePage(root: LinearLayout) {
        title = getString(R.string.settings_candidate_languages)
        root.addView(ui.section(getString(R.string.settings_candidate_languages_note)))
        val card = ui.card()
        langZh = languageBox(R.string.settings_lang_zh, CandidateLanguage.Chinese)
        langDe = languageBox(R.string.settings_lang_de, CandidateLanguage.German)
        langEn = languageBox(R.string.settings_lang_en, CandidateLanguage.English)
        ui.addRows(card, langZh!!, langDe!!, langEn!!)
        root.addView(card)
        refreshLanguageBoxes()
    }

    private fun buildLayoutPage(root: LinearLayout) {
        title = getString(R.string.setup_layout)
        root.addView(ui.section(getString(R.string.settings_layout_note)))
        val stored = KeyboardPrefs.prefs(this)
        val group = RadioGroup(this)
        group.background = ui.card().background
        val qwerty = ui.choice(RadioButton(this), getString(R.string.setup_qwerty))
        qwerty.id = ID_QWERTY
        val qwertz = ui.choice(RadioButton(this), getString(R.string.setup_qwertz))
        qwertz.id = ID_QWERTZ
        group.addView(qwerty)
        group.addView(qwertz)
        val qwertzOn = stored.getString(KeyboardPrefs.KEY_LAYOUT, KeyboardPrefs.LAYOUT_QWERTY) ==
            KeyboardPrefs.LAYOUT_QWERTZ
        if (qwertzOn) qwertz.isChecked = true else qwerty.isChecked = true
        group.setOnCheckedChangeListener { _, checkedId ->
            val value = if (checkedId == ID_QWERTZ) KeyboardPrefs.LAYOUT_QWERTZ else KeyboardPrefs.LAYOUT_QWERTY
            stored.edit().putString(KeyboardPrefs.KEY_LAYOUT, value).apply()
        }
        root.addView(group)
    }

    private fun languageBox(label: Int, language: CandidateLanguage): CheckBox {
        val box = ui.choice(CheckBox(this), getString(label))
        box.setOnCheckedChangeListener { _, on ->
            if (refreshingLangs) return@setOnCheckedChangeListener
            if (!KeyboardPrefs.setLanguage(this, language, on)) {
                refreshingLangs = true
                box.isChecked = true
                refreshingLangs = false
                Toast.makeText(this, R.string.settings_lang_need_one, Toast.LENGTH_SHORT).show()
                return@setOnCheckedChangeListener
            }
            Dictionaries.applyLanguages(this)
        }
        return box
    }

    private fun refreshLanguageBoxes() {
        refreshingLangs = true
        val langs = KeyboardPrefs.languages(this)
        langZh?.isChecked = CandidateLanguage.Chinese in langs
        langDe?.isChecked = CandidateLanguage.German in langs
        langEn?.isChecked = CandidateLanguage.English in langs
        refreshingLangs = false
    }

    private fun languageSummary(): String {
        val langs = KeyboardPrefs.languages(this)
        val names = ArrayList<String>()
        if (CandidateLanguage.Chinese in langs) names.add(getString(R.string.settings_lang_zh))
        if (CandidateLanguage.German in langs) names.add(getString(R.string.settings_lang_de))
        if (CandidateLanguage.English in langs) names.add(getString(R.string.settings_lang_en))
        return names.joinToString("、")
    }

    private fun layoutSummary(): String =
        if (KeyboardPrefs.prefs(this).getString(KeyboardPrefs.KEY_LAYOUT, KeyboardPrefs.LAYOUT_QWERTY) ==
            KeyboardPrefs.LAYOUT_QWERTZ
        ) {
            getString(R.string.setup_qwertz)
        } else {
            getString(R.string.setup_qwerty)
        }

    private fun checkForUpdate(current: String) {
        val waiting = AlertDialog.Builder(this).setMessage(R.string.update_checking).setCancelable(true).show()
        Thread {
            val result = runCatching { Updater.fetchLatest() }
            runOnUiThread {
                if (isFinishing || isDestroyed) return@runOnUiThread
                waiting.dismiss()
                val release = result.getOrNull()
                when {
                    result.isFailure -> Toast.makeText(this, R.string.update_failed, Toast.LENGTH_LONG).show()
                    release == null || !Updater.isNewer(release.version, current) ->
                        Toast.makeText(this, R.string.update_latest, Toast.LENGTH_LONG).show()
                    else -> offerUpdate(release)
                }
            }
        }.start()
    }

    private fun offerUpdate(release: Updater.Release) {
        val size = String.format(java.util.Locale.ROOT, "%.1f", release.size / 1048576.0)
        val notes = release.notes.lines().filter { it.isNotBlank() }.take(8).joinToString("\n")
        AlertDialog.Builder(this)
            .setTitle(getString(R.string.update_found, release.version, size))
            .setMessage(notes)
            .setPositiveButton(R.string.update_download) { _, _ -> downloadUpdate(release) }
            .setNegativeButton(R.string.update_later, null)
            .show()
    }

    private fun downloadUpdate(release: Updater.Release) {
        val progress = AlertDialog.Builder(this)
            .setMessage(getString(R.string.update_downloading, 0))
            .setCancelable(false)
            .show()
        val folder = java.io.File(cacheDir, "update")
        folder.listFiles()?.forEach { it.delete() }  // an older download
        val target = java.io.File(folder, "more_keyboard-${release.version}.apk")
        Thread {
            var shown = -1
            val result = runCatching {
                Updater.download(release, target) { share ->
                    val percent = (share * 100).toInt()
                    if (percent != shown) {
                        shown = percent
                        runOnUiThread { progress.setMessage(getString(R.string.update_downloading, percent)) }
                    }
                }
                Updater.install(this, target) { message ->
                    runOnUiThread {
                        Toast.makeText(this, getString(R.string.update_install_failed, message), Toast.LENGTH_LONG).show()
                    }
                }
            }
            runOnUiThread {
                if (!isDestroyed) progress.dismiss()
                if (result.isFailure) Toast.makeText(this, R.string.update_failed, Toast.LENGTH_LONG).show()
            }
        }.start()
    }

    private var heightField: EditText? = null
    private val heightListener = SharedPreferences.OnSharedPreferenceChangeListener { _, key ->
        if (key == KeyboardPrefs.KEY_HEIGHT) refreshFromPrefs()
    }

    /**
     * The real keyboard, at the bottom where it always is: the field below asks it for the
     * bar above its keys, and dragging that bar changes the height.
     */
    private fun buildHeightPage(root: LinearLayout) {
        title = getString(R.string.settings_height_title)
        root.addView(note(R.string.settings_height_note))
        val heightRow = LinearLayout(this)
        heightRow.orientation = LinearLayout.HORIZONTAL
        heightRow.gravity = Gravity.CENTER_VERTICAL
        heightLabel = TextView(this)
        heightLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18f)
        heightLabel.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        val resetHeight = Button(this)
        resetHeight.text = getString(R.string.settings_reset)
        resetHeight.setOnClickListener {
            KeyboardPrefs.setKeyHeightPercent(this, 100)
            heightField?.let { field -> getSystemService(InputMethodManager::class.java).restartInput(field) }
        }
        heightRow.addView(heightLabel)
        heightRow.addView(resetHeight)
        root.addView(heightRow)

        root.addView(View(this), LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))
        val field = EditText(this)
        field.hint = getString(R.string.settings_height_field)
        field.privateImeOptions = KeyboardPrefs.RESIZE_FIELD
        field.layoutParams = LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,
        )
        root.addView(field)
        heightField = field
        window.setSoftInputMode(
            WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE or
                WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE,
        )
        field.requestFocus()
        KeyboardPrefs.prefs(this).registerOnSharedPreferenceChangeListener(heightListener)
    }

    override fun onDestroy() {
        KeyboardPrefs.prefs(this).unregisterOnSharedPreferenceChangeListener(heightListener)
        super.onDestroy()
    }

    private fun buildModifierPage(root: LinearLayout) {
        title = getString(R.string.settings_modifier_title)
        root.addView(note(R.string.settings_modifier_page_note))
        addPreview(root, clickable = true)
        val resetActions = Button(this)
        resetActions.text = getString(R.string.settings_reset)
        resetActions.setOnClickListener {
            KeyboardPrefs.resetModifierActions(this)
            preview.setActions(KeyboardPrefs.modifierActions(this))
        }
        root.addView(resetActions)
    }

    private fun addPreview(root: LinearLayout, clickable: Boolean) {
        preview = KeyboardPreview(this)
        preview.showActions = clickable
        if (clickable) preview.onLetterClick = { pickAction(it) }
        preview.layoutParams = LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,
        )
        root.addView(preview)
        previewReady = true
    }

    private fun note(text: Int): TextView {
        val view = TextView(this)
        view.text = getString(text)
        view.setPadding(0, 0, 0, pad() / 2)
        return view
    }

    override fun onResume() {
        super.onResume()
        VoiceModels.onChange = ::onVoiceModelChange
        refreshFromPrefs()
    }

    private fun refreshFromPrefs() {
        heightPercent = KeyboardPrefs.keyHeightPercent(this)
        heightEntry?.let { ui.setValue(it, "$heightPercent%") }
        layoutEntry?.let { ui.setValue(it, layoutSummary()) }
        languageEntry?.let { ui.setValue(it, languageSummary()) }
        englishPunctSwitch?.isChecked = KeyboardPrefs.englishPunct(this)
        shuangpinSwitch?.isChecked = KeyboardPrefs.shuangpin(this)
        numberRowSwitch?.isChecked = KeyboardPrefs.numberRow(this)
        phraseEntry?.let { entry ->
            val count = Words.get(this).phrases().size
            ui.setValue(entry, if (count == 0) null else getString(R.string.phrase_count, count))
        }
        refreshPhrases()
        refreshVoice()
        refreshLanguageBoxes()
        if (::heightLabel.isInitialized) {
            val text = getString(R.string.settings_key_height_value, heightPercent)
            heightLabel.text = text
            heightLabel.contentDescription = text
        }
        if (!previewReady) return
        preview.setKeyHeightPercent(heightPercent)
        preview.setQwertz(
            KeyboardPrefs.prefs(this).getString(KeyboardPrefs.KEY_LAYOUT, KeyboardPrefs.LAYOUT_QWERTY) ==
                KeyboardPrefs.LAYOUT_QWERTZ,
        )
        preview.setActions(KeyboardPrefs.modifierActions(this))
    }

    private fun pickAction(letter: Char) {
        val items = arrayOf(
            getString(R.string.settings_unset),
            getString(R.string.shortcut_select_all),
            getString(R.string.shortcut_copy),
            getString(R.string.shortcut_paste),
            getString(R.string.shortcut_cut),
            getString(R.string.shortcut_undo),
            getString(R.string.shortcut_redo),
            getString(R.string.shortcut_select),
            getString(R.string.settings_emoji),
        )
        AlertDialog.Builder(this)
            .setItems(items) { _, which ->
                when (which) {
                    0 -> KeyboardPrefs.setModifierAction(this, letter, null)
                    1 -> KeyboardPrefs.setModifierAction(this, letter, ModifierAction.Command(Shortcut.SelectAll))
                    2 -> KeyboardPrefs.setModifierAction(this, letter, ModifierAction.Command(Shortcut.Copy))
                    3 -> KeyboardPrefs.setModifierAction(this, letter, ModifierAction.Command(Shortcut.Paste))
                    4 -> KeyboardPrefs.setModifierAction(this, letter, ModifierAction.Command(Shortcut.Cut))
                    5 -> KeyboardPrefs.setModifierAction(this, letter, ModifierAction.Command(Shortcut.Undo))
                    6 -> KeyboardPrefs.setModifierAction(this, letter, ModifierAction.Command(Shortcut.Redo))
                    7 -> KeyboardPrefs.setModifierAction(this, letter, ModifierAction.Command(Shortcut.Select))
                    8 -> pickEmoji(letter)
                }
                if (which != 8) preview.setActions(KeyboardPrefs.modifierActions(this))
            }
            .show()
    }

    private fun pickEmoji(letter: Char) {
        val pad = pad()
        val grid = LinearLayout(this)
        grid.orientation = LinearLayout.VERTICAL
        grid.setPadding(pad, pad, pad, pad)
        val emoji = EmojiData.allEmoji()
        var index = 0
        val dialog = AlertDialog.Builder(this).create()
        while (index < emoji.size) {
            val row = LinearLayout(this)
            row.orientation = LinearLayout.HORIZONTAL
            val end = (index + 8).coerceAtMost(emoji.size)
            for (i in index until end) {
                val item = emoji[i]
                val cell = TextView(this)
                cell.text = item
                cell.contentDescription = item
                cell.gravity = Gravity.CENTER
                cell.setTextSize(TypedValue.COMPLEX_UNIT_SP, 22f)
                cell.setPadding(0, pad / 2, 0, pad / 2)
                cell.isClickable = true
                cell.isFocusable = true
                cell.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
                cell.setOnClickListener {
                    KeyboardPrefs.setModifierAction(this, letter, ModifierAction.Emoji(item))
                    preview.setActions(KeyboardPrefs.modifierActions(this))
                    dialog.dismiss()
                }
                row.addView(cell)
            }
            for (i in end until index + 8) {
                val spacer = TextView(this)
                spacer.layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
                row.addView(spacer)
            }
            grid.addView(row)
            index += 8
        }
        val scroll = ScrollView(this)
        scroll.addView(grid)
        dialog.setView(scroll)
        dialog.show()
    }

    private fun pad(): Int = (16 * resources.displayMetrics.density).toInt()

    companion object {
        const val EXTRA_PAGE = "page"
        const val PAGE_MAIN = "main"
        const val PAGE_HEIGHT = "height"
        const val PAGE_MODIFIER = "modifier"
        const val PAGE_LANGUAGES = "languages"
        const val PAGE_LAYOUT = "layout"
        const val PAGE_PHRASES = "phrases"
        const val PAGE_VOICE = "voice"
        private const val REQUEST_MICROPHONE = 1
        private const val ID_QWERTY = 1
        private const val ID_QWERTZ = 2
    }
}
