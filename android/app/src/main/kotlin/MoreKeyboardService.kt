package io.github.ccjake.morekeyboard

import android.Manifest
import android.content.ClipDescription
import android.content.ClipboardManager
import android.content.Intent
import android.content.pm.PackageManager
import android.content.res.Configuration
import android.net.Uri
import android.inputmethodservice.InputMethodService
import android.os.Build
import android.os.SystemClock
import android.text.InputType
import android.view.KeyCharacterMap
import android.view.KeyEvent
import android.view.View
import android.view.inputmethod.CursorAnchorInfo
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import android.view.inputmethod.InputContentInfo
import android.view.inputmethod.InputMethodManager
import android.widget.Toast

class MoreKeyboardService : InputMethodService(), KeyboardView.Listener, VoiceInput.Listener {
    private var session: TypingSession? = null
    private var keyboard: KeyboardView? = null
    private var direct = false
    // Web addresses and email: a dot, slash or @ keeps the letters as typed (no "百度.com").
    private var literalPunct = false
    private var typeNull = false
    private var noPersonalizedLearning = false
    private var composingActive = false
    private var lastComposing = ""
    private var clipboardManager: ClipboardManager? = null
    private var clipOffer: String? = null
    private var clipOfferImage: Uri? = null  // an image from another device; then clipOffer is its address
    private var clipOfferSeen = 0L
    private var clipOfferShown = false
    private var clipOfferDone: String? = null
    private var inputViewShown = false
    private val voice by lazy { VoiceInput(this, this) }
    private var voiceOn = false  // what is recognised so far is the composing text of the editor

    private val clipListener = ClipboardManager.OnPrimaryClipChangedListener {
        onPrimaryClipChanged()
    }

    override fun onCreate() {
        super.onCreate()
        ClipboardSync.start(this)
        session = TypingSession()
        Dictionaries.load(this) { loaded ->
            if (loaded != 0L) session?.setEngine(loaded)
        }
        startClipboardWatch()
    }

    override fun onDestroy() {
        endVoice()
        stopClipboardWatch()
        clearClipOffer()
        clipOfferDone = null
        session?.close()
        session = null
        super.onDestroy()
    }

    override fun onCreateInputView(): View {
        val view = KeyboardView(this)
        view.listener = this
        view.setUndoDelete(deleted != null)
        keyboard = view
        applyKeyboardPrefs()
        return view
    }

    override fun onStartInput(info: EditorInfo?, restarting: Boolean) {
        super.onStartInput(info, restarting)
        cursor.cancel()
        // Some editors restart the input when they become empty: the text can still come back.
        if (!restarting) forgetDeleted()
        selStart = info?.initialSelStart ?: -1
        selEnd = info?.initialSelEnd ?: -1
        abandonComposition()  // also after a restart: the app has replaced the text
        readField(info)
    }

    override fun onStartInputView(info: EditorInfo?, restarting: Boolean) {
        super.onStartInputView(info, restarting)
        readField(info)
        applyKeyboardPrefs()
        keyboard?.setResizeMode(
            info?.packageName == packageName && info.privateImeOptions == KeyboardPrefs.RESIZE_FIELD,
        )
        // Some editors restart the input after a paste: a held modifier must survive that.
        if (!(restarting && keyboard?.isModifierHold() == true)) {
            if (opensOnNumbers(info)) keyboard?.showNumbers() else keyboard?.showLetters()
        }
        inputViewShown = true
        refreshCandidates()
    }

    override fun onFinishInputView(finishingInput: Boolean) {
        inputViewShown = false
        abandonComposition()
        super.onFinishInputView(finishingInput)
    }

    override fun onFinishInput() {
        forgetDeleted()
        abandonComposition()
        super.onFinishInput()
    }

    override fun onEvaluateFullscreenMode(): Boolean = false

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        keyboard?.applyAppearance()
    }

    override fun onUpdateSelection(
        oldSelStart: Int,
        oldSelEnd: Int,
        newSelStart: Int,
        newSelEnd: Int,
        candidatesStart: Int,
        candidatesEnd: Int,
    ) {
        super.onUpdateSelection(
            oldSelStart,
            oldSelEnd,
            newSelStart,
            newSelEnd,
            candidatesStart,
            candidatesEnd,
        )
        selStart = newSelStart
        selEnd = newSelEnd
        if (!composingActive) return
        val current = session ?: return
        if (!current.isComposing()) {
            composingActive = false
            return
        }
        val cursor = newSelStart == newSelEnd
        // Also true for late reports of own edits during fast typing.
        if (cursor && candidatesEnd >= 0 && newSelStart == candidatesEnd) return
        if (cursor && candidatesEnd < 0) {
            // The report of an earlier commit, or an editor that does not report compositions.
            val input = current.input
            val before = currentInputConnection?.getTextBeforeCursor(input.length, 0)
            if (before?.toString() == input) return
        }
        abandonComposition()
    }

    override fun onCodePoint(codePoint: Int) {
        forgetDeleted()
        dropSuggestions()
        dismissOfferIfShown()
        if (direct) {
            sendDirect(codePoint)
            return
        }
        val current = session ?: return
        if (current.takesDigit(codePoint)) {
            applySessionResult(current.character(codePoint), codePoint)
            return
        }
        if (literalPunct && current.isComposing() && !isLetter(codePoint)) {
            val finished = current.enter()
            commitRaw(finished, codePoint, current.lastDeleteBefore)
            return
        }
        if (isLetter(codePoint) && !current.isComposing()) {
            current.setBefore(currentInputConnection?.getTextBeforeCursor(CONTEXT_CHARS, 0)?.toString() ?: "")
        }
        if (isLetter(codePoint) || (codePoint == '\''.code && current.isComposing()) || isSessionPunct(codePoint)) {
            applySessionResult(current.character(codePoint), codePoint)
            return
        }
        val finished = current.finish()
        val deleteBefore = current.lastDeleteBefore
        learnFromLastKey()
        val deleteText = if (deleteBefore > 0) current.lastDeleteText else ""
        current.character(codePoint)  // a full stop after a digit stays a full stop
        commitRaw(finished, codePoint, deleteBefore, deleteText)
        if (codePoint in '0'.code..'9'.code) suggestForDigits(current)
    }

    /** Digits are written at once. If they are the whole code of a phrase, it can be tapped instead. */
    private fun suggestForDigits(current: TypingSession) {
        val before = currentInputConnection?.getTextBeforeCursor(CONTEXT_CHARS, 0) ?: return
        val texts = current.suggest(before.toString())
        if (texts.isEmpty()) return
        suggesting = true
        keyboard?.setCandidates(texts, BooleanArray(texts.size))
    }

    private var suggesting = false

    private fun dropSuggestions() {
        if (!suggesting) return
        suggesting = false
        refreshCandidates()
    }

    private fun takeSuggestion(index: Int) {
        val current = session ?: return
        val commit = current.takeSuggestion(index)
        val typed = current.lastDeleteText
        dropSuggestions()
        val ic = currentInputConnection ?: return
        if (commit == null) return
        ic.beginBatchEdit()
        // Elsewhere by now: then the digits are not there to be replaced.
        if (deleteTyped(ic, typed)) ic.commitText(commit, 1)
        ic.endBatchEdit()
    }

    override fun onBackspace() {
        dropSuggestions()
        dismissOfferIfShown()
        if (direct) {
            deleteInEditor()
            return
        }
        val current = session ?: return
        val commit = current.backspace()
        if (commit != null) {
            applyCommit(commit)
        } else {
            deleteInEditor()
        }
    }

    override fun onSpace() {
        forgetDeleted()
        dropSuggestions()
        if (direct) {
            sendDirect(' '.code)
            return
        }
        if (offerVisible() && clipOfferImage == null) {  // an image needs a tap: some apps send it at once
            pasteOffer()
            return
        }
        dismissOfferIfShown()
        if (clipOfferShown) {
            clipOfferShown = false
            refreshCandidates()
        }
        val current = session ?: return
        val commit = current.space()
        if (commit != null) applyCommit(commit) else commitText(" ")
    }

    override fun onEnter() {
        forgetDeleted()
        dropSuggestions()
        dismissOfferIfShown()
        if (direct) {
            sendEnter()
            return
        }
        val current = session ?: return
        val commit = current.enter()
        if (commit != null) applyCommit(commit) else sendEnter()
    }

    override fun onCandidate(index: Int) {
        forgetDeleted()
        if (direct) return
        if (suggesting) {
            takeSuggestion(index)
            return
        }
        if (offerVisible() && index == 0) {
            pasteOffer()
            return
        }
        val current = session ?: return
        val commit = current.choose(index) ?: return
        applyCommit(commit)
    }

    override fun onRemoveCandidate(index: Int) {
        if (direct) return
        val current = session ?: return
        if (current.isRawCandidate(index)) return
        val key = current.keyOf(index)
        // Put first by the user: that goes too.
        current.pinKey(index)?.let { Words.get(this).remove(it) }
        Words.get(this).remove(key)
        current.requery()
        refreshCandidates()
    }

    override fun onPinCandidate(index: Int) {
        if (direct) return
        val current = session ?: return
        val key = current.pinKey(index) ?: return
        Words.get(this).pin(key)
        current.requery()
        refreshCandidates()
    }

    override fun onShowInputMethodPicker() {
        dismissOfferIfShown()
        val imm = getSystemService(INPUT_METHOD_SERVICE) as InputMethodManager
        imm.showInputMethodPicker()
    }

    override fun onShortcut(shortcut: Shortcut) {
        if (shortcut == Shortcut.Select) return  // the keyboard keeps that state itself
        forgetDeleted()
        dropSuggestions()
        dismissOfferIfShown()
        finishCompositionLikeEnter()
        val action = when (shortcut) {
            Shortcut.SelectAll -> android.R.id.selectAll
            Shortcut.Copy -> android.R.id.copy
            Shortcut.Paste -> android.R.id.paste
            Shortcut.Cut -> android.R.id.cut
            Shortcut.Undo -> android.R.id.undo
            Shortcut.Redo -> android.R.id.redo
            Shortcut.Select -> return
        }
        val handled = currentInputConnection?.performContextMenuAction(action) == true
        if (!handled && (shortcut == Shortcut.Undo || shortcut == Shortcut.Redo)) {
            sendUndoRedo(shortcut == Shortcut.Redo)
        }
    }

    override fun onEmoji(text: String) {
        forgetDeleted()
        dropSuggestions()
        dismissOfferIfShown()
        if (typeNull || text.isEmpty()) return
        if (!direct) {
            val current = session
            if (current != null && current.isComposing()) {
                // Close the composition first, then commit the emoji. Enter keeps the typed letters.
                val finished = current.enter()
                commitRawText(finished, text, current.lastDeleteBefore)
                return
            }
        }
        commitText(text)
    }

    override fun onResize(percent: Int, done: Boolean) {
        if (done || percent != KeyboardPrefs.keyHeightPercent(this)) {
            KeyboardPrefs.setKeyHeightPercent(this, percent)
        }
    }

    override fun onDeleteBefore() {
        dropSuggestions()
        dismissOfferIfShown()
        if (typeNull) return
        val current = session
        if (current != null && (current.isComposing() || composingActive)) {
            clearCompositionOnly()
            return
        }
        val ic = currentInputConnection ?: return
        ic.beginBatchEdit()
        val selected = ic.getSelectedText(0)
        if (!selected.isNullOrEmpty()) ic.commitText("", 1)
        val taken = ArrayList<CharSequence>()  // from the cursor backwards
        if (!selected.isNullOrEmpty()) taken.add(selected)
        var empty = false
        var rounds = 0
        while (rounds < DELETE_BEFORE_ROUNDS) {
            val before = ic.getTextBeforeCursor(DELETE_BEFORE_CHUNK, 0) ?: break
            if (before.isEmpty()) {
                empty = true
                break
            }
            // A short piece was all there is; there again, the editor does not delete.
            if (rounds > 0 && before.length < DELETE_BEFORE_CHUNK && before.toString() == taken.last().toString()) {
                taken.clear()
                break
            }
            ic.deleteSurroundingText(before.length, 0)
            taken.add(before)
            rounds++
        }
        ic.endBatchEdit()
        if (taken.isEmpty()) return  // a second swipe in the empty field keeps what the first one took
        deleted = taken.asReversed().joinToString("")
        deletedAll = empty
        keyboard?.setUndoDelete(true)
    }

    override fun onUndoDelete() {
        val text = deleted ?: return
        val ic = currentInputConnection ?: return
        forgetDeleted()
        ic.beginBatchEdit()
        // It stood at the start of the field, wherever the cursor is by now.
        if (deletedAll && !ic.getTextBeforeCursor(1, 0).isNullOrEmpty()) ic.setSelection(0, 0)
        var from = 0
        while (from < text.length) {
            var to = minOf(from + DELETE_BEFORE_CHUNK, text.length)
            if (to < text.length && Character.isLowSurrogate(text[to])) to--
            ic.commitText(text.substring(from, to), 1)
            from = to
        }
        ic.endBatchEdit()
    }

    private fun forgetDeleted() {
        if (deleted == null) return
        deleted = null
        keyboard?.setUndoDelete(false)
    }

    override fun onOpenSettings() {
        openSettings(SettingsActivity.PAGE_MAIN)
    }

    private fun openSettings(page: String) {
        requestHideSelf(0)
        startActivity(
            Intent(this, SettingsActivity::class.java)
                .putExtra(SettingsActivity.EXTRA_PAGE, page)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
        )
    }

    override fun clipboardText(): String? = if (offerVisible() && clipOfferImage == null) clipOffer else null

    override fun onPasteClipboardPieces(text: String) {
        if (text.isNotEmpty()) forgetDeleted()
        val offer = clipOffer
        if (offer != null) clipOfferDone = offer
        clearClipOffer()
        if (text.isNotEmpty()) commitText(text)
        refreshCandidates()
    }

    override fun onClipPiecesClosed() {
        refreshCandidates()
    }

    override fun onVoiceStart() {
        if (direct) return
        endVoice()  // the last words may still be on their way: the new ones matter more
        val allowed = checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED
        if (!allowed || !VoiceModel.LIVE.installed(this)) {
            openSettings(SettingsActivity.PAGE_VOICE)
            return
        }
        forgetDeleted()
        dismissOfferIfShown()
        dropSuggestions()
        finishCompositionLikeEnter()
        voiceOn = true
        keyboard?.setVoiceStatus(getString(R.string.voice_loading))
        voice.start()
    }

    override fun onVoiceReady() {
        if (voiceOn) keyboard?.setVoiceStatus(getString(R.string.voice_listening))
    }

    override fun onVoiceStop(cancel: Boolean) {
        if (!voiceOn) return
        if (cancel) {
            currentInputConnection?.setComposingText("", 1)
            endVoice()
            Toast.makeText(this, R.string.voice_hold, Toast.LENGTH_SHORT).show()
            return
        }
        voice.stop()
        keyboard?.setVoiceStatus(getString(R.string.voice_finishing))
    }

    override fun onVoiceText(text: String, done: Boolean) {
        if (!voiceOn) return
        var shown = VoiceInput.tidy(text, KeyboardPrefs.englishPunct(this))
        val action = (currentInputEditorInfo?.imeOptions ?: 0) and EditorInfo.IME_MASK_ACTION
        if (action == EditorInfo.IME_ACTION_SEARCH || action == EditorInfo.IME_ACTION_GO) shown = shown.trimEnd('。', '.')
        currentInputConnection?.setComposingText(shown, 1)
        if (done) endVoice()
    }

    override fun onVoiceFailed(microphone: Boolean) {
        if (!voiceOn) return
        endVoice()
        val message = if (microphone) R.string.voice_no_microphone else R.string.voice_no_model
        Toast.makeText(this, message, Toast.LENGTH_LONG).show()
    }

    /** Typing goes on after what was recognised up to now. */
    override fun onAnyKey() = endVoice()

    private fun endVoice() {
        if (!voiceOn) return
        voiceOn = false
        voice.cancel()
        currentInputConnection?.finishComposingText()
        keyboard?.setVoiceStatus(null)
    }

    private fun applySessionResult(commit: String?, codePoint: Int) {
        if (commit != null) {
            applyCommit(commit)
        } else {
            commitCodePoint(codePoint)
        }
    }

    /** Deletes the [count] spaces before the cursor. False if there is other text: then nothing is deleted. */
    private fun deleteSpaces(ic: InputConnection, count: Int): Boolean {
        val before = ic.getTextBeforeCursor(count, 0) ?: return false
        if (before.length != count || before.any { it != ' ' }) return false
        return ic.deleteSurroundingText(count, 0)
    }

    /** Deletes [typed] before the cursor. False if something else is there: then nothing is deleted. */
    private fun deleteTyped(ic: InputConnection, typed: String): Boolean {
        if (typed.isEmpty() || ic.getTextBeforeCursor(typed.length, 0)?.toString() != typed) return false
        return ic.deleteSurroundingText(typed.length, 0)
    }

    private fun applyCommit(wanted: String) {
        val ic = currentInputConnection ?: return
        var commit = wanted
        val current = session ?: return
        val remaining = current.input
        val deleteBefore = current.lastDeleteBefore
        val deleteText = if (deleteBefore > 0) current.lastDeleteText else ""
        ic.beginBatchEdit()
        if (deleteText.isNotEmpty()) {
            ic.commitText("", 1)  // the letters after these digits, which are composed
            deleteTyped(ic, deleteText)
        } else if (deleteBefore > 0 && !deleteSpaces(ic, deleteBefore) && commit.length > 1) {
            commit = commit.removeSuffix(" ")  // the space that should move is not there: only the mark
        }
        if (commit.isNotEmpty()) ic.commitText(commit, 1)
        if (remaining.isNotEmpty()) {
            ic.setComposingText(remaining, 1)
            composingActive = true
            lastComposing = remaining
        } else {
            if (commit.isEmpty() && deleteBefore == 0) ic.commitText("", 1)
            ic.finishComposingText()
            composingActive = false
            lastComposing = ""
        }
        ic.endBatchEdit()
        learnFromLastKey()
        refreshCandidates()
    }

    private fun commitRaw(finished: String?, codePoint: Int, deleteBefore: Int = 0, deleteText: String = "") {
        commitRawText(finished, String(Character.toChars(codePoint)), deleteBefore, deleteText)
    }

    private fun commitRawText(finished: String?, extra: String, deleteBefore: Int = 0, deleteText: String = "") {
        val ic = currentInputConnection ?: return
        val text = (finished ?: "") + extra
        ic.beginBatchEdit()
        if (deleteText.isNotEmpty()) {
            ic.commitText("", 1)
            deleteTyped(ic, deleteText)
        } else if (deleteBefore > 0) {
            ic.deleteSurroundingText(deleteBefore, 0)
        }
        ic.commitText(text, 1)
        ic.finishComposingText()
        ic.endBatchEdit()
        composingActive = false
        lastComposing = ""
        learnFromLastKey()
        refreshCandidates()
    }

    /** What the last swipe up on the delete key took away; only in memory, until something is typed. */
    private var deleted: String? = null
    private var deletedAll = false  // nothing was left before the cursor
    private var selStart = -1
    private var selEnd = -1
    private val cursor = CursorDriver({ currentInputConnection }, { selStart to selEnd }, { resources.displayMetrics })

    override fun onCursorMoveStart() {
        if (typeNull) return
        dropSuggestions()
        dismissOfferIfShown()
        val current = session
        if (current != null && (current.isComposing() || composingActive)) finishCompositionLikeEnter()
        // Not every app marks its long fields as multi-line, so only search and address fields are
        // left out: there the arrow keys would go through the suggestions.
        val info = currentInputEditorInfo
        val type = info?.inputType ?: 0
        val multiLine = type and (InputType.TYPE_TEXT_FLAG_MULTI_LINE or InputType.TYPE_TEXT_FLAG_IME_MULTI_LINE) != 0
        val action = (info?.imeOptions ?: 0) and EditorInfo.IME_MASK_ACTION
        val search = action == EditorInfo.IME_ACTION_SEARCH || action == EditorInfo.IME_ACTION_GO
        cursor.start(type and InputType.TYPE_MASK_CLASS == InputType.TYPE_CLASS_TEXT && (multiLine || !search))
    }

    override fun onMoveCursor(dx: Float, dy: Float, select: Boolean) {
        if (!typeNull) cursor.move(dx, dy, select)
    }

    override fun onCursorMoveEnd() = cursor.stop()

    override fun onUpdateCursorAnchorInfo(info: CursorAnchorInfo?) {
        super.onUpdateCursorAnchorInfo(info)
        if (info != null) cursor.onAnchorInfo(info)
    }

    private fun sendUndoRedo(redo: Boolean) {
        val ic = currentInputConnection ?: return
        var meta = KeyEvent.META_CTRL_ON
        if (redo) meta = meta or KeyEvent.META_SHIFT_ON
        val now = SystemClock.uptimeMillis()
        ic.sendKeyEvent(KeyEvent(now, now, KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_Z, 0, meta))
        ic.sendKeyEvent(KeyEvent(now, SystemClock.uptimeMillis(), KeyEvent.ACTION_UP, KeyEvent.KEYCODE_Z, 0, meta))
    }

    private fun commitText(text: String) {
        val ic = currentInputConnection ?: return
        ic.commitText(text, 1)
    }

    private fun commitCodePoint(codePoint: Int) {
        commitText(String(Character.toChars(codePoint)))
    }

    private fun sendDirect(codePoint: Int) {
        if (typeNull) {
            sendNullCharacter(codePoint)
        } else {
            commitCodePoint(codePoint)
        }
    }

    private fun sendNullCharacter(codePoint: Int) {
        val ic = currentInputConnection ?: return
        if (codePoint == ' '.code) {
            sendDownUpKeyEvents(KeyEvent.KEYCODE_SPACE)
            return
        }
        val chars = Character.toChars(codePoint)
        val events = KeyCharacterMap.load(KeyCharacterMap.VIRTUAL_KEYBOARD).getEvents(chars)
        if (events != null) {
            for (event in events) ic.sendKeyEvent(event)
        } else {
            ic.commitText(String(chars), 1)
        }
    }

    private fun sendEnter() {
        if (typeNull) {
            sendDownUpKeyEvents(KeyEvent.KEYCODE_ENTER)
            return
        }
        if (!sendDefaultEditorAction(true)) {
            val ic = currentInputConnection ?: return
            ic.commitText("\n", 1)
        }
    }

    private fun deleteInEditor() {
        if (typeNull) {
            sendDownUpKeyEvents(KeyEvent.KEYCODE_DEL)
            return
        }
        val ic = currentInputConnection ?: return
        val selected = ic.getSelectedText(0)
        if (selected == null) {
            val before = ic.getTextBeforeCursor(1, 0)
            if (before == null) {
                sendDownUpKeyEvents(KeyEvent.KEYCODE_DEL)
            } else {
                    ic.deleteSurroundingTextInCodePoints(1, 0)
            }
            return
        }
        if (selected.isNotEmpty()) {
            ic.commitText("", 1)
        } else {
            ic.deleteSurroundingTextInCodePoints(1, 0)
        }
    }

    private fun finishCompositionLikeEnter() {
        if (direct) return
        val current = session ?: return
        if (!current.isComposing()) return
        val commit = current.enter()
        if (commit != null) applyCommit(commit)
    }

    private fun clearCompositionOnly() {
        val ic = currentInputConnection
        ic?.beginBatchEdit()
        ic?.commitText("", 1)
        ic?.finishComposingText()
        ic?.endBatchEdit()
        session?.reset()
        composingActive = false
        lastComposing = ""
        refreshCandidates()
    }

    private fun abandonComposition() {
        endVoice()
        val ic = currentInputConnection
        if (composingActive || lastComposing.isNotEmpty()) {
            ic?.finishComposingText()
        }
        session?.reset()
        composingActive = false
        lastComposing = ""
        keyboard?.setCandidates(emptyList())
    }

    private fun refreshCandidates() {
        suggesting = false
        val current = session
        keyboard?.setVoiceOffered(!direct && current?.isComposing() != true && VoiceModel.LIVE.installed(this))
        if (!direct && current != null && current.isComposing()) {
            clipOfferShown = false
            val texts = current.candidates
            val removable = BooleanArray(texts.size) { index -> !current.isRawCandidate(index) }
            keyboard?.setCandidates(texts, removable, pinnable = Phrase.codeOf(current.input) != null)
            return
        }
        if (offerVisible()) {
            val offer = clipOffer
            if (offer != null) {
                clipOfferShown = true
                if (clipOfferImage != null) {
                    keyboard?.setCandidates(listOf(getString(R.string.clip_image)), booleanArrayOf(false))
                    return
                }
                val short = shortClip(offer)
                keyboard?.setCandidates(
                    listOf("📋 $short"),
                    booleanArrayOf(false),
                    clipboardOffer = short,
                )
                return
            }
        }
        clipOfferShown = false
        keyboard?.setCandidates(emptyList())
    }

    private fun startClipboardWatch() {
        try {
            val manager = getSystemService(CLIPBOARD_SERVICE) as ClipboardManager
            clipboardManager = manager
            manager.addPrimaryClipChangedListener(clipListener)
        } catch (_: Exception) {
            clipboardManager = null
        }
    }

    private fun stopClipboardWatch() {
        try {
            clipboardManager?.removePrimaryClipChangedListener(clipListener)
        } catch (_: Exception) {
        }
        clipboardManager = null
    }

    private fun onPrimaryClipChanged() {
        try {
            val manager = clipboardManager ?: return
            val clip = try {
                manager.primaryClip
            } catch (_: Exception) {
                return
            }
            if (clip == null || clip.itemCount <= 0) {
                dropClipOffer()
                refreshCandidates()
                return
            }
            val desc = try {
                clip.description
            } catch (_: Exception) {
                return
            } ?: return
            val image = clip.getItemAt(0)?.uri?.takeIf { ClipImages.isOwn(this, it) }
            if (image != null) {
                offerImage(image)
                return
            }
            val plain = desc.hasMimeType(ClipDescription.MIMETYPE_TEXT_PLAIN)
            val html = desc.hasMimeType(ClipDescription.MIMETYPE_TEXT_HTML)
            if ((!plain && !html) || sensitiveClip(desc)) {
                dropClipOffer()
                refreshCandidates()
                return
            }
            val item = clip.getItemAt(0)
            val text = try {
                item?.text?.toString() ?: item?.coerceToText(this)?.toString()
            } catch (_: Exception) {
                return
            }
            if (text == null || text.trim().isEmpty() ||
                text.toByteArray(Charsets.UTF_8).size > CLIP_MAX_BYTES
            ) {
                dropClipOffer()
                refreshCandidates()
                return
            }
            if (composingActive || session?.isComposing() == true) {
                // A copy made while typing is never offered, also not after the composition ends.
                dropClipOffer()
                clipOfferDone = text
                refreshCandidates()
                return
            }
            if (text == clipOfferDone) {
                // The system may report a clip twice; a used or dismissed text stays gone.
                if (clipOffer != null && clipOffer != text) dropClipOffer()
                refreshCandidates()
                return
            }
            clipOfferDone = null
            clipOfferImage = null
            clipOffer = text
            clipOfferSeen = SystemClock.elapsedRealtime()
            refreshCandidates()
        } catch (_: Exception) {
        }
    }

    private fun offerImage(image: Uri) {
        val address = image.toString()
        if (composingActive || session?.isComposing() == true) {
            dropClipOffer()
            clipOfferDone = address
        } else if (address != clipOfferDone) {
            clipOfferDone = null
            clipOffer = address
            clipOfferImage = image
            clipOfferSeen = SystemClock.elapsedRealtime()
        }
        refreshCandidates()
    }

    /** Hands the image to the app: directly if the field takes images, else with its own paste. */
    private fun pasteImage(image: Uri) {
        val connection = currentInputConnection ?: return
        val type = contentResolver.getType(image) ?: return
        val accepted = currentInputEditorInfo?.contentMimeTypes ?: emptyArray()
        if (accepted.any { ClipDescription.compareMimeTypes(type, it) }) {
            val content = InputContentInfo(image, ClipDescription("more_keyboard", arrayOf(type)))
            if (connection.commitContent(content, InputConnection.INPUT_CONTENT_GRANT_READ_URI_PERMISSION, null)) return
        }
        connection.performContextMenuAction(android.R.id.paste)
        // A field for text only takes the address of the image instead: that is of no use.
        val address = image.toString()
        val view = keyboard ?: return
        view.postDelayed({
            val now = currentInputConnection
            if (now?.getTextBeforeCursor(address.length, 0)?.toString() == address) {
                now.deleteSurroundingText(address.length, 0)
                Toast.makeText(this, R.string.clip_image_refused, Toast.LENGTH_SHORT).show()
            }
        }, PASTE_CHECK_MS)
    }

    private fun offerVisible(): Boolean {
        val offer = clipOffer ?: return false
        if (keyboard == null || !inputViewShown) return false
        if (direct) return false
        if (composingActive || session?.isComposing() == true) return false
        if (offer == clipOfferDone) return false
        if (SystemClock.elapsedRealtime() - clipOfferSeen >= OFFER_MS) {
            clearClipOffer()
            return false
        }
        return true
    }

    private fun shortClip(text: String): String {
        val collapsed = StringBuilder()
        var pendingSpace = false
        var i = 0
        while (i < text.length) {
            val cp = text.codePointAt(i)
            i += Character.charCount(cp)
            if (Character.isWhitespace(cp) || Character.isSpaceChar(cp)) {
                pendingSpace = collapsed.isNotEmpty()
            } else {
                if (pendingSpace) {
                    collapsed.append(' ')
                    pendingSpace = false
                }
                collapsed.appendCodePoint(cp)
            }
        }
        val flat = collapsed.toString()
        val count = flat.codePointCount(0, flat.length)
        if (count <= 20) return flat
        val end = flat.offsetByCodePoints(0, 19)
        return flat.substring(0, end).trimEnd() + "…"
    }

    private fun pasteOffer() {
        val text = clipOffer ?: return
        val image = clipOfferImage
        clipOfferDone = text
        clearClipOffer()
        if (image != null) pasteImage(image) else commitText(text)
        refreshCandidates()
    }

    private fun dismissOfferIfShown() {
        if (direct) return
        if (!clipOfferShown && !offerVisible()) return
        val text = clipOffer
        if (text != null) clipOfferDone = text
        clearClipOffer()
        refreshCandidates()
    }

    private fun dropClipOffer() {
        clearClipOffer()
    }

    private fun clearClipOffer() {
        clipOffer = null
        clipOfferImage = null
        clipOfferSeen = 0L
        clipOfferShown = false
    }

    private fun sensitiveClip(desc: ClipDescription): Boolean {
        val extras = desc.extras ?: return false
        if (Build.VERSION.SDK_INT >= 33 && extras.getBoolean(ClipDescription.EXTRA_IS_SENSITIVE, false)) {
            return true
        }
        return extras.getBoolean(SENSITIVE_EXTRA, false)
    }

    private fun learnFromLastKey() {
        if (direct || literalPunct || noPersonalizedLearning) return
        val current = session ?: return
        val learned = current.learned()
        if (learned.isNotEmpty()) Words.get(this).learn(learned)
    }

    private fun applyKeyboardPrefs() {
        val prefs = KeyboardPrefs.prefs(this)
        keyboard?.setQwertz(
            prefs.getString(KeyboardPrefs.KEY_LAYOUT, KeyboardPrefs.LAYOUT_QWERTY) ==
                KeyboardPrefs.LAYOUT_QWERTZ,
        )
        keyboard?.setNumberRow(KeyboardPrefs.numberRow(this))
        keyboard?.setUmlauts(CandidateLanguage.German in KeyboardPrefs.languages(this))
        keyboard?.setModifierActions(KeyboardPrefs.modifierActions(this))
        keyboard?.setVibration(KeyboardPrefs.vibration(this))
        keyboard?.setKeyHeightPercent(KeyboardPrefs.keyHeightPercent(this))
        session?.setEnglishPunct(KeyboardPrefs.englishPunct(this))
        Dictionaries.applyLanguages(this)
        keyboard?.applyAppearance()
    }

    private fun readField(info: EditorInfo?) {
        val type = info?.inputType ?: InputType.TYPE_NULL
        typeNull = type == InputType.TYPE_NULL
        direct = typeNull || isDirectType(type)
        literalPunct = (type and InputType.TYPE_MASK_CLASS) == InputType.TYPE_CLASS_TEXT &&
            (type and InputType.TYPE_MASK_VARIATION) in LITERAL_VARIATIONS
        noPersonalizedLearning =
            ((info?.imeOptions ?: 0) and EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING) != 0
        if (direct) {
            session?.reset()
            composingActive = false
            lastComposing = ""
            keyboard?.setCandidates(emptyList())
        }
    }

    private fun isDirectType(type: Int): Boolean {
        val cls = type and InputType.TYPE_MASK_CLASS
        val variation = type and InputType.TYPE_MASK_VARIATION
        if (cls == InputType.TYPE_CLASS_TEXT) {
            // Only password fields type letters straight away. Browsers mark their address bar
            // as URI and many web search boxes as "no suggestions", but pinyin still needs the
            // candidate row there to type Chinese at all.
            when (variation) {
                InputType.TYPE_TEXT_VARIATION_PASSWORD,
                InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD,
                InputType.TYPE_TEXT_VARIATION_WEB_PASSWORD,
                -> return true
            }
        }
        return cls != InputType.TYPE_CLASS_TEXT  // numbers, phone numbers, dates
    }

    private fun opensOnNumbers(info: EditorInfo?): Boolean {
        val type = info?.inputType ?: return false
        return when (type and InputType.TYPE_MASK_CLASS) {
            InputType.TYPE_CLASS_NUMBER,
            InputType.TYPE_CLASS_PHONE,
            InputType.TYPE_CLASS_DATETIME,
            -> true
            else -> false
        }
    }

    private fun TypingSession.isComposing(): Boolean = input.isNotEmpty()

    private companion object {
        const val CONTEXT_CHARS = 80  // enough to tell the language
        const val DELETE_BEFORE_CHUNK = 10_000
        const val DELETE_BEFORE_ROUNDS = 64
        const val OFFER_MS = 180_000L
        private const val PASTE_CHECK_MS = 300L
        const val CLIP_MAX_BYTES = 256 * 1024
        const val SENSITIVE_EXTRA = "android.content.extra.IS_SENSITIVE"

        fun isLetter(codePoint: Int): Boolean {
            if (codePoint in 'A'.code..'Z'.code || codePoint in 'a'.code..'z'.code) return true
            return codePoint == 0x00E4 || codePoint == 0x00F6 || codePoint == 0x00FC ||
                codePoint == 0x00DF || codePoint == 0x00C4 || codePoint == 0x00D6 ||
                codePoint == 0x00DC
        }

        val LITERAL_VARIATIONS = setOf(
            InputType.TYPE_TEXT_VARIATION_URI,
            InputType.TYPE_TEXT_VARIATION_EMAIL_ADDRESS,
            InputType.TYPE_TEXT_VARIATION_WEB_EMAIL_ADDRESS,
        )

        fun isSessionPunct(codePoint: Int): Boolean {
            return codePoint == ','.code || codePoint == '.'.code || codePoint == '?'.code ||
                codePoint == '!'.code || codePoint == ':'.code || codePoint == ';'.code ||
                codePoint == '('.code || codePoint == ')'.code
        }
    }
}
