package io.github.ccjake.morekeyboard

import android.content.Context
import android.content.res.Configuration
import android.graphics.Canvas
import android.graphics.Insets
import android.graphics.Paint
import android.graphics.RectF
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.text.TextUtils
import android.util.TypedValue
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.ViewConfiguration
import android.view.ViewGroup
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.widget.HorizontalScrollView
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView

/** Soft keyboard and candidate strip. Reports keys; it does not know the session. */
internal class KeyboardView(context: Context) : LinearLayout(context) {
    interface Listener {
        fun onCodePoint(codePoint: Int)
        fun onBackspace()
        fun onSpace()
        fun onEnter()
        fun onCandidate(index: Int)
        fun onRemoveCandidate(index: Int) {}
        /** Make it the first candidate whenever the same is typed. */
        fun onPinCandidate(index: Int) {}
        fun onShowInputMethodPicker()
        fun onShortcut(shortcut: Shortcut)
        fun onEmoji(text: String)
        fun onDeleteBefore()
        /** Bring back what [onDeleteBefore] deleted. */
        fun onUndoDelete() {}
        fun onOpenSettings()
        /** The modifier finger moved outside its key, in pixels: move the cursor (selecting with the select key). */
        fun onMoveCursor(dx: Float, dy: Float, select: Boolean) {}
        /** The modifier finger just left its key: moving the cursor starts. */
        fun onCursorMoveStart() {}
        /** The modifier was released, or another key is used while it is held. */
        fun onCursorMoveEnd() {}
        /** The bar above the keys was dragged; [done] once the finger lifts. */
        fun onResize(percent: Int, done: Boolean) {}
        /** The current clipboard offer, or null. The view does not log it. */
        fun clipboardText(): String? = null
        fun onPasteClipboardPieces(text: String) {}
        fun onClipPiecesClosed() {}
        /** Space is held: speech goes to the editor until [onVoiceStop]. */
        fun onVoiceStart() {}
        /** [cancel]: let go too soon to have said anything. */
        fun onVoiceStop(cancel: Boolean) {}
        /** A key goes down, before anything it does. */
        fun onAnyKey() {}
    }

    var listener: Listener? = null

    private val candidateBar = LinearLayout(context)
    private val candidateScroll = HorizontalScrollView(context)
    private val candidateRow = LinearLayout(context)
    private val candidateViews = ArrayList<TextView>(CANDIDATE_POOL)
    private val settingsButton = TextView(context)
    private val emojiButton = TextView(context)
    private val undoButton = ImageView(context)
    private var undoOffered = false
    private val voiceStatusView = TextView(context)
    private var voiceOffered = false
    private var voiceStatus: String? = null  // not null while listening
    private var voiceKey: KeyView? = null  // held to speak
    private var voiceSince = 0L
    private val clipExpandButton = TextView(context)
    private val removeAsk = TextView(context)
    private val removePin = TextView(context)
    private val removeConfirm = TextView(context)
    private val removeCancel = TextView(context)
    private val candidateHandler = Handler(Looper.getMainLooper())
    private val longPressTimeout = ViewConfiguration.getLongPressTimeout().toLong()
    private val touchSlop = ViewConfiguration.get(context).scaledTouchSlop
    private val letterPage = LinearLayout(context)
    private val numberRow = LinearLayout(context)  // above the letters, if the user wants it
    private val symbolPage1 = LinearLayout(context)
    private val symbolPage2 = LinearLayout(context)
    private val numberPage = LinearLayout(context)
    private val emojiPage = LinearLayout(context)
    private val emojiTabs = LinearLayout(context)
    private val emojiGrid = LinearLayout(context)
    private val emojiGridScroll = ScrollView(context)
    private val emojiBottom = LinearLayout(context)
    private val clipPage = LinearLayout(context)
    private val clipGrid = LinearLayout(context)
    private val clipGridScroll = ScrollView(context)
    private val clipBottom = LinearLayout(context)
    private val clipBack = TextView(context)
    private val clipSelectAll = TextView(context)
    private val clipPaste = TextView(context)
    private val clipChips = ArrayList<TextView>()
    private val clipTokens = ArrayList<ClipTokens.Token>()
    private val clipSelected = ArrayList<Boolean>()
    private val letterKeys = ArrayList<KeyView>()
    private val emojiTabViews = ArrayList<TextView>()
    private val emojiSections = ArrayList<EmojiSection>()
    private val insetPad = View(context)
    private val resizeBar = ResizeBar(context)
    private var modifierKey: KeyView? = null

    private val umlautKeys = ArrayList<KeyView>()  // on the second symbol page
    private var umlauts = true
    private var numberRowOn = false
    private var qwertz = false
    private var shift = Shift.Off
    private var lastShiftTap = 0L
    private var page = Page.Letters
    private var night = false
    private var keyHeight = dp(52)
    private val numberRowHeight: Int get() = if (numberRowOn) keyHeight / 5 * 4 else 0
    /** The other pages are as high as the letters: with the row of digits their four rows grow. */
    private val pageRowHeight: Int get() = keyHeight + numberRowHeight / 4
    private var keyHeightPercent = 100
    private var touched: KeyView? = null  // pressed last, not released yet
    private var navBottom = 0
    private var navLeft = 0
    private var navRight = 0
    private var actionsByLetter: Map<Char, ModifierAction> = KeyboardPrefs.DEFAULT_ACTIONS
    private val haptics = Haptics(context)
    private var modifierHold = false
    private var cursorMode = false
    private var cursorX = 0f
    private var cursorY = 0f
    private var selectKey: KeyView? = null
    private var selectLatched = false
    private var selectMoved = false
    private var modifierHighlighted = false
    private var emojiCategory = 0  // 0 = recent, 1.. = EmojiData.CATEGORIES
    private var recentEmoji: List<String> = emptyList()
    private var shownCandidates: List<String> = emptyList()
    private var clipboardOffer: String? = null
    private var clipSource = ""
    private var clipDragStart = -1
    private var clipDragNow = -1
    private var clipDragSelecting = true
    private var clipDragMoved = false
    private var clipBeforeDrag = BooleanArray(0)
    private var clipDownX = 0f
    private var clipDownY = 0f
    private var removableCandidates: BooleanArray = BooleanArray(0)
    private var pinnableCandidates = false
    private var confirmIndex = -1
    private var candidateDownIndex = -1
    private var candidateLongFired = false
    private var candidateDownX = 0f
    private var candidateDownY = 0f
    private val candidateLongPress = Runnable {
        val index = candidateDownIndex
        if (index < 0 || confirmIndex >= 0) return@Runnable
        if (!pinnableCandidates && !isRemovable(index)) return@Runnable
        candidateLongFired = true
        showRemoveConfirm(index)
    }

    init {
        orientation = VERTICAL
        isMotionEventSplittingEnabled = true
        buildCandidates()
        buildLetterPage()
        buildSymbolPage(symbolPage1, SYMBOLS_1)
        buildSymbolPage(symbolPage2, SYMBOLS_2)
        buildNumberPage()
        buildEmojiPage()
        buildClipPage()
        resizeBar.contentDescription = context.getString(R.string.settings_height_handle)
        resizeBar.visibility = GONE
        addView(resizeBar, LayoutParams(LayoutParams.MATCH_PARENT, dp(RESIZE_BAR_DP)))
        addView(candidateBar, LayoutParams(LayoutParams.MATCH_PARENT, dp(44)))
        addView(letterPage, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT))
        addView(symbolPage1, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT))
        addView(symbolPage2, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT))
        addView(numberPage, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT))
        addView(emojiPage, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT))
        addView(clipPage, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT))
        addView(insetPad, LayoutParams(LayoutParams.MATCH_PARENT, 0))
        symbolPage1.visibility = GONE
        symbolPage2.visibility = GONE
        numberPage.visibility = GONE
        emojiPage.visibility = GONE
        clipPage.visibility = GONE
        applyAppearance()
        setOnApplyWindowInsetsListener { _, insets ->
            readInsets(insets)
            insets
        }
    }

    fun setQwertz(enabled: Boolean) {
        if (qwertz == enabled) return
        qwertz = enabled
        refreshLetterLabels()
    }

    /** Call [applyAppearance] afterwards: the heights change. */
    fun setNumberRow(on: Boolean) {
        numberRowOn = on
        numberRow.visibility = if (on) VISIBLE else GONE
    }

    /** Off when German is not typed: other symbols take the place of ä ö ü ß. */
    fun setUmlauts(on: Boolean) {
        if (umlauts == on) return
        umlauts = on
        for ((i, key) in umlautKeys.withIndex()) {
            key.codePoint = (if (on) UMLAUTS else UMLAUTS_REPLACED)[i].code
            refreshKey(key)
        }
        for (key in letterKeys) refreshKey(key)
    }

    fun setModifierActions(map: Map<Char, ModifierAction>) {
        actionsByLetter = map.mapKeys { it.key.lowercaseChar() }
        if (modifierHighlighted) {
            for (key in letterKeys) refreshKey(key)
        }
    }

    fun setKeyHeightPercent(percent: Int) {
        keyHeightPercent = percent.coerceIn(KeyboardPrefs.MIN_KEY_HEIGHT, KeyboardPrefs.MAX_KEY_HEIGHT)
    }

    /** Only in the height settings: a bar above the keys that changes their height. */
    fun setResizeMode(enabled: Boolean) {
        resizeBar.visibility = if (enabled) VISIBLE else GONE
    }

    private fun resizeTo(percent: Int, done: Boolean) {
        val clamped = percent.coerceIn(KeyboardPrefs.MIN_KEY_HEIGHT, KeyboardPrefs.MAX_KEY_HEIGHT)
        if (clamped != keyHeightPercent) {
            keyHeightPercent = clamped
            applyAppearance()
        }
        listener?.onResize(keyHeightPercent, done)
    }

    private inner class ResizeBar(context: Context) : View(context) {
        private val fill = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG)
        private val grip = android.graphics.RectF()
        private var startY = 0f
        private var startPercent = 100

        init {
            isClickable = true
            importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_YES
        }

        override fun onDraw(canvas: android.graphics.Canvas) {
            fill.color = Theme.of(night).functionKey
            canvas.drawRect(0f, 0f, width.toFloat(), height.toFloat(), fill)
            val w = dp(40).toFloat()
            val h = dp(4).toFloat()
            grip.set((width - w) / 2f, (height - h) / 2f, (width + w) / 2f, (height + h) / 2f)
            fill.color = Theme.of(night).secondary
            canvas.drawRoundRect(grip, h / 2f, h / 2f, fill)
        }

        override fun onTouchEvent(event: MotionEvent): Boolean {
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    startY = event.rawY
                    startPercent = keyHeightPercent
                }
                MotionEvent.ACTION_MOVE, MotionEvent.ACTION_UP -> {
                    // All key rows follow the finger: moving it by their height doubles them.
                    val span = (if (numberRowOn) 4.8f else 4f) * dp(52)
                    val raw = startPercent - (event.rawY - startY) / span * 100f
                    val stepped = Math.round(raw / RESIZE_STEP) * RESIZE_STEP
                    resizeTo(stepped, event.actionMasked == MotionEvent.ACTION_UP)
                }
                MotionEvent.ACTION_CANCEL -> resizeTo(startPercent, true)
            }
            return true
        }
    }

    fun showLetters() {
        closeClipPage()
        page = Page.Letters
        clearModifier()
        showPage()
        showCandidateRow()
    }

    fun showSymbols() {
        closeClipPage()
        page = Page.Symbols1
        clearModifier()
        showPage()
    }

    fun showNumbers() {
        closeClipPage()
        page = Page.Numbers
        clearModifier()
        showPage()
    }

    fun showEmoji() {
        closeClipPage()
        recentEmoji = KeyboardPrefs.recentEmoji(context)
        emojiCategory = if (recentEmoji.isNotEmpty()) 0 else 1
        rebuildEmojiGrid()
        styleEmojiTabs()
        page = Page.Emoji
        clearModifier()
        showPage()
        emojiGridScroll.scrollTo(0, 0)
    }

    fun setCandidates(
        candidates: List<String>,
        removable: BooleanArray = BooleanArray(candidates.size) { true },
        clipboardOffer: String? = null,
        pinnable: Boolean = false,
    ) {
        this.clipboardOffer = clipboardOffer
        shownCandidates = candidates
        removableCandidates = BooleanArray(candidates.size) { i ->
            i < removable.size && removable[i]
        }
        pinnableCandidates = pinnable
        endRemoveConfirm()
        if (page == Page.Clip) {
            val current = listener?.clipboardText()
            if (clipboardOffer == null || current == null || current != clipSource) {
                closeClipPage()
                page = Page.Letters
                showPage()
            } else {
                showCandidateRow()
                return
            }
        }
        showCandidateRow()
    }

    /** Shows the button that brings the deleted text back, right of the emoji button. */
    fun setUndoDelete(offered: Boolean) {
        if (undoOffered == offered) return
        undoOffered = offered
        if (confirmIndex < 0) showCandidateRow()
    }

    /** Whether holding Space starts the voice input; otherwise it offers the other keyboards. */
    fun setVoiceOffered(offered: Boolean) {
        if (voiceOffered == offered) return
        voiceOffered = offered
        refreshKeyLooks(this)
    }

    /** What the voice input is doing, in place of the candidates; null when it is over. */
    fun setVoiceStatus(status: String?) {
        if (voiceStatus == status) return
        voiceStatus = status
        showCandidateRow()
        refreshKeyLooks(this)
    }

    private fun showVoice() {
        val status = voiceStatus
        voiceStatusView.visibility = if (status != null) VISIBLE else GONE
        if (status == null) return
        voiceStatusView.text = status
        voiceStatusView.contentDescription = status
        for (view in candidateViews) view.visibility = GONE
        settingsButton.visibility = GONE
        emojiButton.visibility = GONE
        undoButton.visibility = GONE
        clipExpandButton.visibility = GONE
    }

    private fun styleVoice() {
        voiceStatusView.setTextColor(Theme.of(night).secondary)
    }

    /** Space is held: true if that starts the voice input. */
    private fun holdForVoice(key: KeyView): Boolean {
        if (!voiceOffered) return false
        haptics.tick()
        voiceKey = key
        voiceSince = SystemClock.uptimeMillis()
        listener?.onVoiceStart()
        return true
    }

    /** The finger left [key], wherever it is by now. */
    internal fun endVoiceHold(key: KeyView) {
        if (voiceKey !== key) return
        voiceKey = null
        listener?.onVoiceStop(cancel = SystemClock.uptimeMillis() - voiceSince < VOICE_LEAST_MS)
    }

    internal fun isListening(): Boolean = voiceStatus != null
    internal fun isVoiceOffered(): Boolean = voiceOffered

    private fun showCandidateRow() {
        showCandidateViews()
        showVoice()
    }

    private fun showCandidateViews() {
        if (page == Page.Clip) {
            for (view in candidateViews) view.visibility = GONE
            settingsButton.visibility = GONE
            emojiButton.visibility = GONE
            undoButton.visibility = GONE
            clipExpandButton.visibility = GONE
            removeAsk.visibility = GONE
            removePin.visibility = GONE
            removeConfirm.visibility = GONE
            removeCancel.visibility = GONE
            candidateScroll.scrollTo(0, 0)
            return
        }
        val candidates = shownCandidates
        val count = candidates.size.coerceAtMost(candidateViews.size)
        val offer = clipboardOffer
        for (i in candidateViews.indices) {
            val view = candidateViews[i]
            if (i < count) {
                val text = candidates[i]
                if (view.text.toString() != text) view.text = text
                view.contentDescription = if (i == 0 && offer != null) "剪贴板：$offer" else text
                view.visibility = VISIBLE
                styleCandidate(view, i == 0)
            } else {
                view.visibility = GONE
            }
        }
        val extras = if (count == 0) VISIBLE else GONE
        settingsButton.visibility = extras
        emojiButton.visibility = extras
        undoButton.visibility = if (undoOffered) extras else GONE
        clipExpandButton.visibility = if (offer != null) VISIBLE else GONE
        removeAsk.visibility = GONE
        removePin.visibility = GONE
        removeConfirm.visibility = GONE
        removeCancel.visibility = GONE
        candidateScroll.scrollTo(0, 0)
    }

    private fun showRemoveConfirm(index: Int) {
        if (index < 0 || index >= shownCandidates.size) return
        confirmIndex = index
        val text = shownCandidates[index]
        for (view in candidateViews) view.visibility = GONE
        settingsButton.visibility = GONE
        emojiButton.visibility = GONE
        undoButton.visibility = GONE
        clipExpandButton.visibility = GONE
        removeAsk.text = text
        removeAsk.contentDescription = context.getString(R.string.candidate_ask, text)
        removeAsk.visibility = VISIBLE
        removePin.visibility = if (pinnableCandidates) VISIBLE else GONE
        removeConfirm.visibility = if (isRemovable(index)) VISIBLE else GONE
        removeCancel.visibility = VISIBLE
        styleRemoveConfirm()
        candidateScroll.scrollTo(0, 0)
        haptics.tick()
    }

    private fun isRemovable(index: Int) = index < removableCandidates.size && removableCandidates[index]

    private fun endRemoveConfirm() {
        confirmIndex = -1
        candidateHandler.removeCallbacks(candidateLongPress)
        candidateDownIndex = -1
        candidateLongFired = false
    }

    private fun cancelRemoveConfirm() {
        if (confirmIndex < 0) return
        endRemoveConfirm()
        showCandidateRow()
    }

    private fun confirmRemoveCandidate() {
        val index = confirmIndex
        endRemoveConfirm()
        if (index >= 0) listener?.onRemoveCandidate(index)
    }

    private fun pinCandidate() {
        val index = confirmIndex
        endRemoveConfirm()
        if (index >= 0) listener?.onPinCandidate(index)
    }

    fun applyAppearance() {
        night = (resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK) ==
            Configuration.UI_MODE_NIGHT_YES
        val landscape = resources.configuration.orientation == Configuration.ORIENTATION_LANDSCAPE
        val base = if (landscape) 40 else 52
        keyHeight = dp(base) * keyHeightPercent / 100
        val theme = Theme.of(night)
        setBackgroundColor(theme.keyboard)
        candidateScroll.setBackgroundColor(theme.keyboard)
        candidateBar.setBackgroundColor(theme.keyboard)
        insetPad.setBackgroundColor(theme.keyboard)
        resizeBar.invalidate()
        updateKeyHeights(letterPage, keyHeight)
        updateRowHeight(numberRow, numberRowHeight)
        updateKeyHeights(symbolPage1, pageRowHeight)
        updateKeyHeights(symbolPage2, pageRowHeight)
        updateKeyHeights(numberPage, pageRowHeight)
        updateEmojiPageHeight()
        updateClipPageHeight()
        refreshLetterLabels()
        refreshKeyLooks(letterPage)
        refreshKeyLooks(symbolPage1)
        refreshKeyLooks(symbolPage2)
        refreshKeyLooks(numberPage)
        refreshKeyLooks(emojiPage)
        styleEmojiHeaders()
        styleEmojiTabs()
        styleClipPage()
        if (page == Page.Clip) rebuildClipChips()
        for (i in candidateViews.indices) {
            if (candidateViews[i].visibility == VISIBLE) styleCandidate(candidateViews[i], i == 0)
        }
        styleSettingsButton()
        styleEmojiButton()
        styleClipExpandButton()
        styleVoice()
        styleRemoveConfirm()
        matchSystemButtons()
        requestLayout()
    }

    /** The system draws its own buttons below the keyboard. */
    private fun matchSystemButtons() {
        if (android.os.Build.VERSION.SDK_INT < 30) return
        val light = WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS
        windowInsetsController?.setSystemBarsAppearance(if (night) 0 else light, light)
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        matchSystemButtons()
        requestApplyInsets()
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        applyAppearance()
    }

    private fun buildCandidates() {
        candidateBar.orientation = HORIZONTAL
        candidateBar.gravity = Gravity.CENTER_VERTICAL
        candidateScroll.isHorizontalScrollBarEnabled = false
        candidateScroll.isFillViewport = true
        candidateRow.orientation = HORIZONTAL
        candidateRow.gravity = Gravity.CENTER_VERTICAL
        candidateScroll.addView(
            candidateRow,
            ViewGroup.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT),
        )
        candidateBar.addView(
            candidateScroll,
            LinearLayout.LayoutParams(0, LayoutParams.MATCH_PARENT, 1f),
        )
        clipExpandButton.gravity = Gravity.CENTER
        clipExpandButton.text = "▾"
        clipExpandButton.contentDescription = context.getString(R.string.clip_expand)
        clipExpandButton.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20f)
        clipExpandButton.setPadding(dp(12), 0, dp(12), 0)
        clipExpandButton.isClickable = true
        clipExpandButton.isFocusable = true
        clipExpandButton.importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_YES
        clipExpandButton.visibility = GONE
        clipExpandButton.setOnClickListener { openClipPage() }
        candidateBar.addView(
            clipExpandButton,
            LinearLayout.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT),
        )
        voiceStatusView.gravity = Gravity.CENTER_VERTICAL
        voiceStatusView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f)
        voiceStatusView.setPadding(dp(12), 0, dp(12), 0)
        voiceStatusView.visibility = GONE
        candidateRow.addView(
            voiceStatusView,
            LinearLayout.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT),
        )
        settingsButton.gravity = Gravity.CENTER
        settingsButton.text = context.getString(R.string.key_settings_icon)
        settingsButton.contentDescription = context.getString(R.string.key_settings)
        settingsButton.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20f)
        settingsButton.setPadding(dp(12), 0, dp(12), 0)
        settingsButton.isClickable = true
        settingsButton.isFocusable = true
        settingsButton.importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_YES
        settingsButton.setOnClickListener { listener?.onOpenSettings() }
        candidateRow.addView(
            settingsButton,
            LinearLayout.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT),
        )
        emojiButton.gravity = Gravity.CENTER
        emojiButton.text = context.getString(R.string.key_emoji_icon)
        emojiButton.contentDescription = context.getString(R.string.key_emoji)
        emojiButton.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20f)
        emojiButton.setPadding(dp(12), 0, dp(12), 0)
        emojiButton.isClickable = true
        emojiButton.isFocusable = true
        emojiButton.importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_YES
        emojiButton.setOnClickListener { showEmoji() }
        candidateRow.addView(
            emojiButton,
            LinearLayout.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT),
        )
        undoButton.scaleType = ImageView.ScaleType.CENTER
        undoButton.setImageResource(R.drawable.ic_undo)
        undoButton.contentDescription = context.getString(R.string.key_undo_delete)
        undoButton.setPadding(dp(12), 0, dp(12), 0)
        undoButton.isClickable = true
        undoButton.isFocusable = true
        undoButton.importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_YES
        undoButton.visibility = GONE
        undoButton.setOnClickListener { listener?.onUndoDelete() }
        candidateRow.addView(
            undoButton,
            LinearLayout.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT),
        )
        for (i in 0 until CANDIDATE_POOL) {
            val view = TextView(context)
            view.gravity = Gravity.CENTER
            view.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18f)
            view.setPadding(dp(12), 0, dp(12), 0)
            view.isSingleLine = true
            view.ellipsize = TextUtils.TruncateAt.END
            view.maxWidth = dp(CANDIDATE_MAX_DP)
            view.visibility = GONE
            view.isClickable = true
            view.isFocusable = true
            view.importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_YES
            val index = i
            view.setOnClickListener {
                if (candidateLongFired) {
                    candidateLongFired = false
                    return@setOnClickListener
                }
                listener?.onCandidate(index)
            }
            view.setOnTouchListener { _, event -> onCandidateTouch(index, event) }
            val params = LinearLayout.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT)
            params.setMargins(dp(2), dp(5), dp(2), dp(5))
            candidateRow.addView(view, params)
            candidateViews.add(view)
        }
        addRemoveConfirmViews()
    }

    private fun addRemoveConfirmViews() {
        fun styleButton(view: TextView, text: String) {
            view.gravity = Gravity.CENTER
            view.text = text
            view.contentDescription = text
            view.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f)
            view.setPadding(dp(12), 0, dp(12), 0)
            view.isClickable = true
            view.isFocusable = true
            view.importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_YES
            view.visibility = GONE
        }
        removeAsk.gravity = Gravity.CENTER_VERTICAL
        removeAsk.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f)
        removeAsk.setPadding(dp(12), 0, dp(12), 0)
        removeAsk.isSingleLine = true
        removeAsk.ellipsize = TextUtils.TruncateAt.END
        removeAsk.maxWidth = dp(REMOVE_ASK_MAX_DP)
        removeAsk.visibility = GONE
        removeAsk.importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_YES
        styleButton(removePin, context.getString(R.string.candidate_pin))
        styleButton(removeConfirm, context.getString(R.string.candidate_remove))
        styleButton(removeCancel, context.getString(R.string.candidate_remove_cancel))
        removePin.setOnClickListener { pinCandidate() }
        removeConfirm.setOnClickListener { confirmRemoveCandidate() }
        removeCancel.setOnClickListener { cancelRemoveConfirm() }
        candidateRow.addView(
            removeAsk,
            LinearLayout.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT),
        )
        for (button in listOf(removePin, removeConfirm)) {
            val params = LinearLayout.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT)
            params.setMargins(dp(2), dp(5), dp(2), dp(5))
            candidateRow.addView(button, params)
        }
        candidateRow.addView(
            removeCancel,
            LinearLayout.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.MATCH_PARENT),
        )
    }

    private fun onCandidateTouch(index: Int, event: MotionEvent): Boolean {
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                candidateHandler.removeCallbacks(candidateLongPress)
                candidateDownIndex = index
                candidateLongFired = false
                candidateDownX = event.x
                candidateDownY = event.y
                if (pinnableCandidates || isRemovable(index)) {
                    candidateHandler.postDelayed(candidateLongPress, longPressTimeout)
                }
            }
            MotionEvent.ACTION_MOVE -> {
                val dx = event.x - candidateDownX
                val dy = event.y - candidateDownY
                if (dx * dx + dy * dy > touchSlop * touchSlop) {
                    candidateHandler.removeCallbacks(candidateLongPress)
                }
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                candidateHandler.removeCallbacks(candidateLongPress)
                candidateDownIndex = -1
            }
        }
        return false
    }

    private fun buildLetterPage() {
        letterPage.orientation = VERTICAL
        numberRow.orientation = HORIZONTAL
        numberRow.isMotionEventSplittingEnabled = true
        numberRow.visibility = GONE
        for (digit in ROW1_SYMBOLS) addChar(numberRow, digit[0].code, 1f)
        letterPage.addView(numberRow, LayoutParams(LayoutParams.MATCH_PARENT, 0))
        addLetterRow(letterPage, ROW1_QWERTY, ROW1_SYMBOLS, insetEnds = false)
        addLetterRow(letterPage, ROW2, ROW2_SYMBOLS, insetEnds = true)
        val row3 = row(letterPage)
        addSpecial(row3, Special.Shift, 1.5f)
        addLetterRowKeys(row3, ROW3, ROW3_SYMBOLS, insetEnds = false)
        addSpecial(row3, Special.Backspace, 1.5f)
        val row4 = row(letterPage)
        addSpecial(row4, Special.Numbers, 1.4f)
        addChar(row4, ','.code, 1f, ".")
        addSpecial(row4, Special.Space, 3.6f)
        modifierKey = addSpecial(row4, Special.Modifier, 1.2f)
        addSpecial(row4, Special.Enter, 1.4f)
    }

    private fun buildSymbolPage(pageView: LinearLayout, rows: Array<String>) {
        pageView.orientation = VERTICAL
        for (r in rows.indices) {
            val row = row(pageView)
            val text = rows[r]
            var i = 0
            while (i < text.length) {
                val cp = text.codePointAt(i)
                val key = addChar(row, cp, 1f)
                if (cp < 0x10000 && cp.toChar() in UMLAUTS) umlautKeys.add(key)
                i += Character.charCount(cp)
            }
            if (r == rows.lastIndex) addSpecial(row, Special.Backspace, 1.5f)
        }
        val bottom = row(pageView)
        addSpecial(bottom, Special.MoreSymbols, 1.6f)
        addSpecial(bottom, Special.Letters, 1.4f)
        addSpecial(bottom, Special.Space, 3.6f)
        addSpecial(bottom, Special.Enter, 1.4f)
    }

    private fun buildNumberPage() {
        numberPage.orientation = VERTICAL
        addNumberRow(charKey('+'), charKey('1'), charKey('2'), charKey('3'), specialKey(Special.Backspace))
        addNumberRow(charKey('-'), charKey('4'), charKey('5'), charKey('6'), charKey('.'))
        addNumberRow(charKey('*'), charKey('7'), charKey('8'), charKey('9'), charKey('@'))
        addNumberRow(
            specialKey(Special.Letters, numberPad = true),
            specialKey(Special.Symbols, numberPad = true),
            charKey('0'),
            specialKey(Special.Space),
            specialKey(Special.Enter),
        )
    }

    private fun buildEmojiPage() {
        emojiPage.orientation = VERTICAL
        emojiTabs.orientation = HORIZONTAL
        emojiTabs.gravity = Gravity.CENTER_VERTICAL
        addEmojiTab(EmojiData.RECENT_ICON, R.string.emoji_recent, 0)
        for (i in EmojiData.CATEGORIES.indices) {
            addEmojiTab(EmojiData.CATEGORIES[i].icon, CATEGORY_NAMES[i], i + 1)
        }
        emojiGrid.orientation = VERTICAL
        emojiGridScroll.isFillViewport = true
        emojiGridScroll.addView(
            emojiGrid,
            ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT),
        )
        emojiGridScroll.setOnScrollChangeListener { _, _, scrollY, _, _ ->
            markEmojiTabForScroll(scrollY)
        }
        emojiBottom.orientation = HORIZONTAL
        emojiBottom.isMotionEventSplittingEnabled = true
        val lettersKey = addSpecial(emojiBottom, Special.Letters, 1.4f)
        lettersKey.numberPad = true
        refreshKey(lettersKey)
        addSpecial(emojiBottom, Special.Space, 3.6f)
        addSpecial(emojiBottom, Special.Backspace, 1.4f)
        emojiPage.addView(emojiTabs, LayoutParams(LayoutParams.MATCH_PARENT, keyHeight))
        emojiPage.addView(emojiGridScroll, LayoutParams(LayoutParams.MATCH_PARENT, 0, 1f))
        emojiPage.addView(emojiBottom, LayoutParams(LayoutParams.MATCH_PARENT, keyHeight))
    }

    private fun buildClipPage() {
        clipPage.orientation = VERTICAL
        clipGrid.orientation = VERTICAL
        clipGridScroll.isFillViewport = true
        clipGridScroll.addView(
            clipGrid,
            ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT),
        )
        clipBottom.orientation = HORIZONTAL
        clipBottom.isMotionEventSplittingEnabled = true
        styleClipAction(clipBack, context.getString(R.string.clip_back))
        styleClipAction(clipSelectAll, context.getString(R.string.shortcut_select_all))
        styleClipAction(clipPaste, context.getString(R.string.clip_paste_selected))
        clipBack.setOnClickListener {
            closeClipPage()
            page = Page.Letters
            showPage()
            listener?.onClipPiecesClosed()
        }
        clipSelectAll.setOnClickListener { toggleClipSelectAll() }
        clipPaste.setOnClickListener { pasteClipSelection() }
        clipBottom.addView(clipBack, LinearLayout.LayoutParams(0, LayoutParams.MATCH_PARENT, 1f))
        clipBottom.addView(clipSelectAll, LinearLayout.LayoutParams(0, LayoutParams.MATCH_PARENT, 1f))
        clipBottom.addView(clipPaste, LinearLayout.LayoutParams(0, LayoutParams.MATCH_PARENT, 1.4f))
        clipPage.addView(clipGridScroll, LayoutParams(LayoutParams.MATCH_PARENT, 0, 1f))
        clipPage.addView(clipBottom, LayoutParams(LayoutParams.MATCH_PARENT, keyHeight))
    }

    private fun styleClipAction(view: TextView, text: String) {
        view.gravity = Gravity.CENTER
        view.text = text
        view.contentDescription = text
        view.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f)
        view.isClickable = true
        view.isFocusable = true
        view.importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_YES
    }

    private fun openClipPage() {
        val text = listener?.clipboardText() ?: return
        if (text.isEmpty()) return
        clipSource = text
        clipTokens.clear()
        clipSelected.clear()
        val split = ClipTokens.split(text)
        val limit = split.size.coerceAtMost(MAX_CLIP_CHIPS)
        for (i in 0 until limit) {
            clipTokens.add(split[i])
            clipSelected.add(false)
        }
        page = Page.Clip
        clearModifier()
        showPage()
        showCandidateRow()
        clipGridScroll.scrollTo(0, 0)
        rebuildClipChips()
    }

    private fun closeClipPage() {
        if (page != Page.Clip && clipTokens.isEmpty() && clipChips.isEmpty()) return
        clipSource = ""
        clipTokens.clear()
        clipSelected.clear()
        clipChips.clear()
        clipGrid.removeAllViews()
        clipDragStart = -1
        clipDragNow = -1
        clipDragMoved = false
    }

    private fun rebuildClipChips() {
        val width = clipGridScroll.width - clipGridScroll.paddingLeft - clipGridScroll.paddingRight
        if (width <= 0) {
            clipGridScroll.post { if (page == Page.Clip) rebuildClipChips() }
            return
        }
        clipGrid.removeAllViews()
        clipChips.clear()
        var row = clipRow()
        var used = 0
        val gap = dp(4)
        for (i in clipTokens.indices) {
            val token = clipTokens[i]
            val chip = clipChip(i, token.text)
            chip.measure(
                View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.AT_MOST),
                View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED),
            )
            val chipWidth = chip.measuredWidth.coerceAtLeast(dp(28))
            if (row.childCount > 0 && (token.newLine || used + chipWidth > width)) {
                clipGrid.addView(row, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT))
                row = clipRow()
                used = 0
            }
            val params = LinearLayout.LayoutParams(LayoutParams.WRAP_CONTENT, dp(CLIP_CHIP_DP))
            params.setMargins(gap / 2, gap / 2, gap / 2, gap / 2)
            row.addView(chip, params)
            clipChips.add(chip)
            used += chipWidth + gap
        }
        if (row.childCount > 0) {
            clipGrid.addView(row, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT))
        }
        styleClipChips()
    }

    private fun clipRow(): LinearLayout {
        val row = LinearLayout(context)
        row.orientation = HORIZONTAL
        row.gravity = Gravity.CENTER_VERTICAL
        return row
    }

    private fun clipChip(index: Int, text: String): TextView {
        val chip = TextView(context)
        chip.text = text
        chip.contentDescription = text
        chip.gravity = Gravity.CENTER
        chip.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
        chip.setPadding(dp(8), dp(4), dp(8), dp(4))
        chip.isClickable = true
        chip.isFocusable = true
        chip.importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_YES
        chip.setOnTouchListener { view, event -> onClipChipTouch(index, view, event) }
        return chip
    }

    private fun onClipChipTouch(index: Int, view: View, event: MotionEvent): Boolean {
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                clipDragStart = index
                clipDragNow = index
                clipDragMoved = false
                clipDragSelecting = index !in clipSelected.indices || !clipSelected[index]
                clipBeforeDrag = BooleanArray(clipSelected.size) { clipSelected[it] }
                clipDownX = event.rawX
                clipDownY = event.rawY
                return true
            }
            MotionEvent.ACTION_MOVE -> {
                val dx = event.rawX - clipDownX
                val dy = event.rawY - clipDownY
                if (!clipDragMoved && dx * dx + dy * dy > touchSlop * touchSlop) {
                    clipDragMoved = true
                    disallowClipScroll(view)
                }
                if (clipDragMoved) {
                    val over = clipChipAt(event.rawX, event.rawY) ?: clipDragNow
                    if (over != clipDragNow) {
                        clipDragNow = over
                        applyClipDrag()
                    } else if (clipDragStart >= 0) {
                        applyClipDrag()
                    }
                }
                return true
            }
            MotionEvent.ACTION_UP -> {
                if (clipDragMoved) {
                    applyClipDrag()
                } else if (index in clipSelected.indices) {
                    clipSelected[index] = !clipSelected[index]
                    styleClipChips()
                }
                clipDragStart = -1
                clipDragNow = -1
                clipDragMoved = false
                return true
            }
            MotionEvent.ACTION_CANCEL -> {
                restoreClipDrag()
                clipDragStart = -1
                clipDragNow = -1
                clipDragMoved = false
                return true
            }
        }
        return true
    }

    private fun disallowClipScroll(view: View) {
        var parent = view.parent
        while (parent != null) {
            parent.requestDisallowInterceptTouchEvent(true)
            parent = parent.parent
        }
    }

    private fun clipChipAt(rawX: Float, rawY: Float): Int? {
        val loc = IntArray(2)
        for (i in clipChips.indices) {
            val chip = clipChips[i]
            chip.getLocationOnScreen(loc)
            if (rawX >= loc[0] && rawX < loc[0] + chip.width &&
                rawY >= loc[1] && rawY < loc[1] + chip.height
            ) {
                return i
            }
        }
        return null
    }

    private fun applyClipDrag() {
        if (clipDragStart < 0 || clipDragNow < 0) return
        restoreClipSelection(clipBeforeDrag)
        val from = minOf(clipDragStart, clipDragNow)
        val to = maxOf(clipDragStart, clipDragNow)
        for (i in from..to) {
            if (i in clipSelected.indices) clipSelected[i] = clipDragSelecting
        }
        styleClipChips()
    }

    private fun restoreClipDrag() {
        restoreClipSelection(clipBeforeDrag)
        styleClipChips()
    }

    private fun restoreClipSelection(before: BooleanArray) {
        for (i in clipSelected.indices) {
            clipSelected[i] = i < before.size && before[i]
        }
    }

    private fun toggleClipSelectAll() {
        val all = clipSelected.isNotEmpty() && clipSelected.all { it }
        for (i in clipSelected.indices) clipSelected[i] = !all
        styleClipChips()
    }

    private fun pasteClipSelection() {
        val picked = ArrayList<Int>()
        for (i in clipSelected.indices) if (clipSelected[i]) picked.add(i)
        if (picked.isEmpty()) return
        val joined = ClipTokens.join(clipSource, clipTokens, picked)
        listener?.onPasteClipboardPieces(joined)
        closeClipPage()
        page = Page.Letters
        showPage()
    }

    private fun styleClipChips() {
        for (i in clipChips.indices) {
            val chip = clipChips[i]
            val selected = i < clipSelected.size && clipSelected[i]
            val theme = Theme.of(night)
            chip.setTextColor(if (selected) theme.onAccent else theme.text)
            chip.background = theme.round(if (selected) theme.accent else theme.surface, dp(8).toFloat())
        }
    }

    private fun styleClipPage() {
        val theme = Theme.of(night)
        val radius = dp(8).toFloat()
        clipBack.setTextColor(theme.text)
        clipSelectAll.setTextColor(theme.text)
        clipPaste.setTextColor(theme.onAccent)
        clipBack.background = theme.round(theme.functionKey, radius)
        clipSelectAll.background = theme.round(theme.functionKey, radius)
        clipPaste.background = theme.round(theme.accent, radius)
        styleClipChips()
    }

    private fun styleClipExpandButton() {
        clipExpandButton.setTextColor(Theme.of(night).text)
        clipExpandButton.setBackgroundColor(0x00000000)
    }

    private fun updateClipPageHeight() {
        val pageParams = clipPage.layoutParams
        pageParams.height = pageRowHeight * 4
        clipPage.layoutParams = pageParams
        val bottomHeight = minOf(keyHeight, dp(EMOJI_BOTTOM_DP))
        val bottomParams = clipBottom.layoutParams
        bottomParams.height = bottomHeight
        clipBottom.layoutParams = bottomParams
        for (i in 0 until clipBottom.childCount) {
            val child = clipBottom.getChildAt(i)
            val params = child.layoutParams
            params.height = bottomHeight
            child.layoutParams = params
        }
    }

    private fun addEmojiTab(icon: String, description: Int, category: Int) {
        val tab = TextView(context)
        tab.gravity = Gravity.CENTER
        tab.text = icon
        tab.contentDescription = context.getString(description)
        tab.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f)
        tab.isClickable = true
        tab.isFocusable = true
        tab.importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_YES
        tab.setOnClickListener { scrollEmojiTo(category) }
        emojiTabs.addView(tab, LinearLayout.LayoutParams(0, LayoutParams.MATCH_PARENT, 1f))
        emojiTabViews.add(tab)
    }

    private fun addNumberRow(vararg keys: KeyView) {
        val row = row(numberPage)
        for (i in keys.indices) {
            val key = keys[i]
            key.layoutParams = LayoutParams(0, keyHeight, NUMBER_WEIGHTS[i])
            bindKey(key)
            row.addView(key)
        }
    }

    private fun charKey(ch: Char): KeyView {
        val key = KeyView(context)
        key.kind = Kind.Char
        key.codePoint = ch.code
        return key
    }

    private fun specialKey(special: Special, numberPad: Boolean = false): KeyView {
        val key = KeyView(context)
        key.kind = Kind.Special
        key.special = special
        key.numberPad = numberPad
        return key
    }

    private fun addLetterRow(parent: LinearLayout, letters: String, symbols: Array<String>, insetEnds: Boolean) {
        val row = row(parent)
        addLetterRowKeys(row, letters, symbols, insetEnds)
    }

    private fun addLetterRowKeys(row: LinearLayout, letters: String, symbols: Array<String>, insetEnds: Boolean) {
        for (i in letters.indices) {
            val key = KeyView(context)
            key.kind = Kind.Letter
            key.letter = letters[i]
            key.symbol = symbols[i]
            val wide = insetEnds && (i == 0 || i == letters.lastIndex)
            key.wideLeft = insetEnds && i == 0
            key.wideRight = insetEnds && i == letters.lastIndex
            key.layoutParams = LayoutParams(0, keyHeight, if (wide) 1.5f else 1f)
            bindKey(key)
            row.addView(key)
            letterKeys.add(key)
        }
    }

    private fun addChar(row: LinearLayout, codePoint: Int, weight: Float, symbol: String = ""): KeyView {
        val key = KeyView(context)
        key.kind = Kind.Char
        key.codePoint = codePoint
        key.symbol = symbol
        key.layoutParams = LayoutParams(0, keyHeight, weight)
        bindKey(key)
        row.addView(key)
        return key
    }

    private fun addSpecial(row: LinearLayout, special: Special, weight: Float): KeyView {
        val key = KeyView(context)
        key.kind = Kind.Special
        key.special = special
        key.layoutParams = LayoutParams(0, keyHeight, weight)
        bindKey(key)
        row.addView(key)
        return key
    }

    private fun row(parent: LinearLayout): LinearLayout {
        val row = LinearLayout(context)
        row.orientation = HORIZONTAL
        row.isMotionEventSplittingEnabled = true
        parent.addView(row, LayoutParams(LayoutParams.MATCH_PARENT, keyHeight))
        return row
    }

    private fun bindKey(key: KeyView) {
        key.owner = this
        refreshKey(key)
    }

    private fun showPage() {
        letterPage.visibility = if (page == Page.Letters) VISIBLE else GONE
        symbolPage1.visibility = if (page == Page.Symbols1) VISIBLE else GONE
        symbolPage2.visibility = if (page == Page.Symbols2) VISIBLE else GONE
        numberPage.visibility = if (page == Page.Numbers) VISIBLE else GONE
        emojiPage.visibility = if (page == Page.Emoji) VISIBLE else GONE
        clipPage.visibility = if (page == Page.Clip) VISIBLE else GONE
    }

    private fun updateEmojiPageHeight() {
        val pageParams = emojiPage.layoutParams
        pageParams.height = pageRowHeight * 4
        emojiPage.layoutParams = pageParams
        // Slim tab and bottom rows leave the emoji grid as much room as possible.
        val tabParams = emojiTabs.layoutParams
        tabParams.height = dp(EMOJI_TAB_DP)
        emojiTabs.layoutParams = tabParams
        val bottomHeight = minOf(keyHeight, dp(EMOJI_BOTTOM_DP))
        val bottomParams = emojiBottom.layoutParams
        bottomParams.height = bottomHeight
        emojiBottom.layoutParams = bottomParams
        for (i in 0 until emojiBottom.childCount) {
            val child = emojiBottom.getChildAt(i)
            val params = child.layoutParams
            params.height = bottomHeight
            child.layoutParams = params
        }
    }

    private fun rebuildEmojiGrid() {
        emojiGrid.removeAllViews()
        emojiSections.clear()
        if (recentEmoji.isNotEmpty()) {
            addEmojiSection(0, context.getString(R.string.emoji_recent), recentEmoji)
        }
        for (i in EmojiData.CATEGORIES.indices) {
            addEmojiSection(i + 1, context.getString(CATEGORY_NAMES[i]), EmojiData.CATEGORIES[i].emoji.toList())
        }
        emojiGridScroll.scrollTo(0, 0)
        markEmojiTabForScroll(0)
    }

    private fun addEmojiSection(category: Int, title: String, items: List<String>) {
        val header = TextView(context)
        header.text = title
        header.gravity = Gravity.CENTER_VERTICAL
        header.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f)
        header.setPadding(dp(8), 0, 0, 0)
        header.isClickable = false
        header.isFocusable = false
        styleEmojiHeader(header)
        emojiGrid.addView(header, LayoutParams(LayoutParams.MATCH_PARENT, dp(EMOJI_HEADER_DP)))
        emojiSections.add(EmojiSection(category, header))
        val rowHeight = dp(EMOJI_ROW_DP)
        var index = 0
        while (index < items.size) {
            val row = LinearLayout(context)
            row.orientation = HORIZONTAL
            row.isMotionEventSplittingEnabled = true
            val end = (index + EMOJI_COLUMNS).coerceAtMost(items.size)
            for (i in index until end) {
                val key = KeyView(context)
                key.kind = Kind.Emoji
                key.emoji = items[i]
                key.layoutParams = LayoutParams(0, rowHeight, 1f)
                bindKey(key)
                row.addView(key)
            }
            for (i in end until index + EMOJI_COLUMNS) {
                val spacer = View(context)
                row.addView(spacer, LayoutParams(0, rowHeight, 1f))
            }
            emojiGrid.addView(row, LayoutParams(LayoutParams.MATCH_PARENT, rowHeight))
            index += EMOJI_COLUMNS
        }
    }

    private fun scrollEmojiTo(category: Int) {
        val header = emojiSections.firstOrNull { it.category == category }?.header
        if (header != null) {
            emojiCategory = category
            emojiGridScroll.scrollTo(0, header.top)
            if (header.height == 0) {
                emojiGridScroll.post { emojiGridScroll.scrollTo(0, header.top) }
            }
        } else {
            emojiGridScroll.scrollTo(0, 0)
            emojiCategory = emojiSections.firstOrNull()?.category ?: 1
        }
        styleEmojiTabs()
    }

    private fun markEmojiTabForScroll(scrollY: Int) {
        if (emojiSections.isEmpty()) return
        var selected = emojiSections[0].category
        for (section in emojiSections) {
            // Headers not laid out yet all sit at 0; they must not win at the top.
            if (section.header.height == 0) break
            if (section.header.top <= scrollY + dp(2)) selected = section.category
        }
        if (emojiCategory != selected) {
            emojiCategory = selected
            styleEmojiTabs()
        }
    }

    private fun styleEmojiHeaders() {
        for (section in emojiSections) {
            val header = section.header
            if (header is TextView) styleEmojiHeader(header)
        }
    }

    private fun styleEmojiHeader(header: TextView) {
        header.setTextColor(Theme.of(night).secondary)
    }

    private fun styleEmojiTabs() {
        for (i in emojiTabViews.indices) {
            val tab = emojiTabViews[i]
            val selected = i == emojiCategory
            val theme = Theme.of(night)
            tab.setTextColor(theme.text)
            if (selected) tab.background = theme.round(theme.accentSoft, dp(8).toFloat()) else tab.setBackgroundColor(0)
            tab.paint.isFakeBoldText = selected
        }
    }

    private fun insertEmoji(text: String) {
        KeyboardPrefs.rememberEmoji(context, text)
        recentEmoji = KeyboardPrefs.recentEmoji(context)
        listener?.onEmoji(text)
    }

    private fun refreshLetterLabels() {
        val row1 = if (qwertz) ROW1_QWERTZ else ROW1_QWERTY
        val row3 = if (qwertz) ROW3_QWERTZ else ROW3
        var index = 0
        for (ch in row1) {
            letterKeys[index].letter = ch
            index++
        }
        for (ch in ROW2) {
            letterKeys[index].letter = ch
            index++
        }
        for (ch in row3) {
            letterKeys[index].letter = ch
            index++
        }
        for (key in letterKeys) refreshKey(key)
        refreshShiftKeys(letterPage)
    }

    private fun refreshShiftKeys(group: ViewGroup) {
        for (i in 0 until group.childCount) {
            val child = group.getChildAt(i)
            if (child is KeyView && child.special == Special.Shift) refreshKey(child)
            if (child is ViewGroup) refreshShiftKeys(child)
        }
    }

    private fun refreshKeyLooks(group: ViewGroup) {
        for (i in 0 until group.childCount) {
            val child = group.getChildAt(i)
            if (child is KeyView) child.invalidate()
            if (child is ViewGroup) refreshKeyLooks(child)
        }
    }

    private fun updateRowHeight(row: LinearLayout, height: Int) {
        row.layoutParams = row.layoutParams.apply { this.height = height }
        updateKeyHeights(row, height)
    }

    private fun updateKeyHeights(group: ViewGroup, height: Int) {
        for (i in 0 until group.childCount) {
            val child = group.getChildAt(i)
            val params = child.layoutParams
            if (params != null && child is LinearLayout) {
                params.height = height
                child.layoutParams = params
            }
            if (child is KeyView) {
                val keyParams = child.layoutParams
                keyParams.height = height
                child.layoutParams = keyParams
            }
            if (child is ViewGroup) updateKeyHeights(child, height)
        }
    }

    private fun refreshKey(key: KeyView) {
        when (key.kind) {
            Kind.Letter -> {
                val action = if (modifierHighlighted) actionsByLetter[key.letter] else null
                if (action != null) {
                    val name = actionLabel(action)
                    key.label = name
                    key.contentDescription = name
                    key.hint = ""
                } else {
                    val shown = displayLetter(key.letter)
                    key.label = shown.toString()
                    key.contentDescription = shown.toString()
                    key.hint = if (modifierHighlighted) "" else letterHint(key.letter)
                }
            }
            Kind.Emoji -> {
                key.label = key.emoji
                key.contentDescription = key.emoji
                key.hint = ""
            }
            Kind.Char -> {
                val text = String(Character.toChars(key.codePoint))
                key.label = text
                key.contentDescription = text
                key.hint = ""
            }
            Kind.Special -> {
                key.hint = ""
                when (key.special) {
                    Special.Shift -> {
                        key.label = "⇧"
                        key.contentDescription = context.getString(R.string.key_shift)
                    }
                    Special.Backspace -> {
                        key.label = "⌫"
                        key.contentDescription = context.getString(R.string.key_backspace)
                    }
                    Special.Symbols -> {
                        key.label = if (key.numberPad) {
                            context.getString(R.string.key_symbols)
                        } else {
                            "?123"
                        }
                        key.contentDescription = context.getString(R.string.key_symbols)
                    }
                    Special.Letters -> {
                        key.label = if (key.numberPad) {
                            context.getString(R.string.key_letters)
                        } else {
                            "ABC"
                        }
                        key.contentDescription = context.getString(R.string.key_letters)
                    }
                    Special.Space -> {
                        key.label = ""
                        key.contentDescription = context.getString(R.string.key_space)
                    }
                    Special.Enter -> {
                        key.label = "⏎"
                        key.contentDescription = context.getString(R.string.key_enter)
                    }
                    Special.MoreSymbols -> {
                        key.label = "=\\<"
                        key.contentDescription = context.getString(R.string.key_more_symbols)
                    }
                    Special.Numbers -> {
                        key.label = context.getString(R.string.key_numbers_label)
                        key.contentDescription = context.getString(R.string.key_numbers)
                    }
                    Special.Modifier -> {
                        key.label = context.getString(R.string.key_modifier_icon)
                        key.contentDescription = context.getString(R.string.key_modifier)
                    }
                    null -> {}
                }
            }
        }
        key.invalidate()
    }

    private fun displayLetter(letter: Char): Char {
        return if (shift == Shift.Off) letter else letter.uppercaseChar()
    }

    private fun letterHint(letter: Char): String {
        if (!umlauts) return ""
        return when (letter) {
            'a' -> if (shift == Shift.Off) "ä" else "Ä"
            'o' -> if (shift == Shift.Off) "ö" else "Ö"
            'u' -> if (shift == Shift.Off) "ü" else "Ü"
            's' -> "ß"
            else -> ""
        }
    }

    /** The first candidate is a rounded accent box, as in the Windows candidate bar. */
    private fun styleCandidate(view: TextView, first: Boolean) {
        val theme = Theme.of(night)
        view.setTextColor(if (first) theme.onAccent else theme.text)
        view.paint.isFakeBoldText = false
        if (first) view.background = theme.round(theme.accent, dp(8).toFloat()) else view.setBackgroundColor(0)
    }

    private fun styleSettingsButton() {
        settingsButton.setTextColor(Theme.of(night).secondary)
        settingsButton.setBackgroundColor(0x00000000)
    }

    private fun styleEmojiButton() {
        emojiButton.setTextColor(Theme.of(night).text)
        emojiButton.setBackgroundColor(0x00000000)
        undoButton.setColorFilter(Theme.of(night).text)
        undoButton.setBackgroundColor(0x00000000)
    }

    private fun styleRemoveConfirm() {
        val theme = Theme.of(night)
        removeAsk.setTextColor(theme.text)
        removePin.setTextColor(theme.onAccent)
        removeConfirm.setTextColor(theme.text)
        removeCancel.setTextColor(theme.text)
        removeAsk.setBackgroundColor(0x00000000)
        removePin.background = theme.round(theme.accent, dp(8).toFloat())
        removeConfirm.background = theme.round(theme.functionKey, dp(8).toFloat())
        removeCancel.setBackgroundColor(0x00000000)
    }

    private fun actionLabel(action: ModifierAction): String = when (action) {
        is ModifierAction.Command -> shortcutName(action.shortcut)
        is ModifierAction.Emoji -> action.text
    }

    private fun shortcutName(shortcut: Shortcut): String = context.getString(
        when (shortcut) {
            Shortcut.SelectAll -> R.string.shortcut_select_all
            Shortcut.Copy -> R.string.shortcut_copy
            Shortcut.Paste -> R.string.shortcut_paste
            Shortcut.Cut -> R.string.shortcut_cut
            Shortcut.Undo -> R.string.shortcut_undo
            Shortcut.Redo -> R.string.shortcut_redo
            Shortcut.Select -> R.string.shortcut_select
        },
    )

    private fun readInsets(insets: WindowInsets) {
        if (android.os.Build.VERSION.SDK_INT >= 30) {
            // With gesture navigation the system draws its own buttons (hide keyboard, switch
            // keyboard) inside the keyboard window and reports them as captionBar insets, which
            // systemBars() includes. The same values the system uses for that button bar.
            val types = WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout()
            val bars = Insets.min(
                insets.getInsets(types),
                insets.getInsetsIgnoringVisibility(WindowInsets.Type.systemBars()),
            )
            navLeft = bars.left
            navRight = bars.right
            navBottom = bars.bottom
        } else {
            @Suppress("DEPRECATION")
            navLeft = insets.systemWindowInsetLeft
            @Suppress("DEPRECATION")
            navRight = insets.systemWindowInsetRight
            @Suppress("DEPRECATION")
            navBottom = insets.systemWindowInsetBottom
        }
        setPadding(navLeft, 0, navRight, 0)
        val params = insetPad.layoutParams
        params.height = navBottom
        insetPad.layoutParams = params
    }

    /** With two thumbs the next key often goes down before this one is released. */
    internal fun onKeyDown(key: KeyView) {
        listener?.onAnyKey()
        haptics.tick()
        val before = touched
        touched = key
        if (key.special == Special.Modifier) beginModifierHold()
        key.withModifier = modifierHold && key.special != Special.Modifier
        if (modifierHold && isSelectKey(key)) {
            selectKey = key
            selectMoved = false
            selectWay = 0f
            refreshKeyLooks(this)
        }
        if (before !== key) {
            val holdModifier = before?.special == Special.Modifier && modifierHold
            if (!holdModifier) before?.typeNow()
        }
    }

    internal fun onKeyReleased(key: KeyView) {
        if (touched === key) touched = null
        if (selectKey === key) {
            selectKey = null
            refreshKeyLooks(this)
        }
    }

    internal fun onModifierReleased() {
        stopEdgeRepeat()
        if (cursorMode) listener?.onCursorMoveEnd()
        modifierHold = false
        cursorMode = false
        selectLatched = false
        selectKey = null
        setModifierHighlighted(false)
    }

    private fun isSelectKey(key: KeyView): Boolean =
        key.kind == Kind.Letter && actionsByLetter[key.letter] == ModifierAction.Command(Shortcut.Select)

    /** The select key is held, or was tapped while the modifier is held. */
    internal fun isSelecting(): Boolean = modifierHold && (selectKey != null || selectLatched)

    /**
     * The modifier finger moved. Outside its key it moves the cursor along with it; up and down also inside, once it went a line's distance: the key is high, and below it is little room.
     */
    internal fun onModifierMove(key: KeyView, x: Float, y: Float, inside: Boolean) {
        if (!modifierHold) return
        if (!cursorMode) {
            if (modifierStartY.isNaN()) modifierStartY = y
            if (inside && kotlin.math.abs(y - modifierStartY) < dp(CURSOR_STEP_Y_DP)) return
            cursorMode = true
            cursorX = x
            // The way through the key counts, but for one line at most.
            val line = dp(CURSOR_STEP_Y_DP).toFloat()
            cursorY = y - (y - modifierStartY).coerceIn(-line, line)
            val at = IntArray(2)
            getLocationInWindow(at)
            val left = at[0]
            val bottom = at[1] + height
            key.getLocationInWindow(at)
            modifierToBottom = (bottom - at[1]).toFloat()
            modifierToLeft = (left - at[0]).toFloat()
            highestY = minOf(modifierStartY, y)
            startX = x
            listener?.onCursorMoveStart()
        }
        val dx = x - cursorX
        val dy = y - cursorY
        cursorX = x
        cursorY = y
        goOnAtTheEdge(x, y)
        if (dx == 0f && dy == 0f) return
        if (selectKey != null) {
            selectWay += kotlin.math.hypot(dx, dy)
            if (selectWay >= dp(SELECT_WAY_DP)) selectMoved = true
        }
        listener?.onMoveCursor(dx, dy, isSelecting())
    }

    /** Where the finger went down on the modifier key; NaN: count from where it is now. */
    internal var modifierStartY = Float.NaN

    /** The keyboard ends where the finger still wants to go: resting at an edge, it goes on. */
    private val edgeRepeat = object : Runnable {
        override fun run() {
            if (!cursorMode) return
            val way = dp(EDGE_WAY_DP).toFloat()
            listener?.onMoveCursor(edgeX * way, edgeY * way, isSelecting())
            postDelayed(this, EDGE_REPEAT_MS)
        }
    }
    private var edgeX = 0
    private var edgeY = 0
    private var highestY = 0f
    private var startX = 0f
    private var selectWay = 0f

    private fun goOnAtTheEdge(x: Float, y: Float) {
        highestY = minOf(highestY, y)
        val near = dp(EDGE_DP)
        val far = dp(CURSOR_STEP_Y_DP)
        val ex = when {
            x <= modifierToLeft + near && startX - x >= far -> -1
            x >= modifierToLeft + width - near && x - startX >= far -> 1
            else -> 0
        }
        val ey = if (y >= modifierToBottom - near && y - highestY >= far) 1 else 0
        if (ex == edgeX && ey == edgeY) return
        edgeX = ex
        edgeY = ey
        removeCallbacks(edgeRepeat)
        if (ex != 0 || ey != 0) postDelayed(edgeRepeat, EDGE_DELAY_MS)
    }

    private fun stopEdgeRepeat() {
        removeCallbacks(edgeRepeat)
        edgeX = 0
        edgeY = 0
    }

    /** From the top left of the modifier key to the bottom and the left of the keyboard. */
    private var modifierToBottom = Float.MAX_VALUE
    private var modifierToLeft = 0f

    /** Text may change now; moving on afterwards starts again from the new cursor. */
    private fun endCursorMode() {
        modifierStartY = Float.NaN
        if (!cursorMode) return
        cursorMode = false
        stopEdgeRepeat()
        listener?.onCursorMoveEnd()
    }

    fun setVibration(strength: Int) {
        haptics.strength = strength
    }

    internal fun isModifierHold(): Boolean = modifierHold

    internal fun isModifierHighlighted(): Boolean = modifierHighlighted

    internal fun actionFor(letter: Char): ModifierAction? = actionsByLetter[letter]

    internal fun onKeyTap(key: KeyView) {
        if (key.withModifier) {
            if (key.kind == Kind.Letter) {
                when (val action = actionsByLetter[key.letter]) {
                    ModifierAction.Command(Shortcut.Select) -> {
                        // A tap latches selecting; holding it while moving needs no latch.
                        if (modifierHold && !selectMoved) selectLatched = !selectLatched
                        selectMoved = false
                        refreshKeyLooks(this)
                    }
                    is ModifierAction.Command -> {
                        endCursorMode()
                        listener?.onShortcut(action.shortcut)
                    }
                    is ModifierAction.Emoji -> {
                        endCursorMode()
                        insertEmoji(action.text)
                    }
                    null -> {}
                }
            }
            return
        }
        when (key.kind) {
            Kind.Letter -> {
                val ch = displayLetter(key.letter)
                listener?.onCodePoint(ch.code)
                if (shift == Shift.Once) {
                    shift = Shift.Off
                    refreshLetterLabels()
                }
            }
            Kind.Emoji -> insertEmoji(key.emoji)
            Kind.Char -> listener?.onCodePoint(key.codePoint)
            Kind.Special -> when (key.special) {
                Special.Shift -> tapShift()
                Special.Backspace -> listener?.onBackspace()
                Special.Symbols -> showSymbols()
                Special.Letters -> showLetters()
                Special.Space -> listener?.onSpace()
                Special.Enter -> listener?.onEnter()
                Special.MoreSymbols -> {
                    page = if (page == Page.Symbols1) Page.Symbols2 else Page.Symbols1
                    showPage()
                }
                Special.Numbers -> showNumbers()
                Special.Modifier -> {}
                null -> {}
            }
        }
    }

    internal fun onKeySymbol(key: KeyView) {
        if (key.withModifier) return
        if (key.symbol.isEmpty()) return
        listener?.onCodePoint(key.symbol.codePointAt(0))
    }

    internal fun onKeyLongPress(key: KeyView): Boolean {
        if (key.withModifier) return false
        if (key.kind == Kind.Letter) {
            val extra = longPressLetter(key.letter)
            if (extra != null) {
                haptics.tick()
                listener?.onCodePoint(extra)
                if (shift == Shift.Once) {
                    shift = Shift.Off
                    refreshLetterLabels()
                }
                return true
            }
            if (key.symbol.isNotEmpty()) {
                haptics.tick()
                listener?.onCodePoint(key.symbol.codePointAt(0))
                return true
            }
            return false
        }
        if (key.kind == Kind.Char && key.symbol.isNotEmpty()) {
            haptics.tick()
            listener?.onCodePoint(key.symbol.codePointAt(0))
            return true
        }
        if (key.special == Special.Space) {
            if (holdForVoice(key)) return true
            haptics.tick()
            listener?.onShowInputMethodPicker()
            return true
        }
        return false
    }

    private fun beginModifierHold() {
        modifierHold = true
        setModifierHighlighted(true)
    }

    private fun clearModifier() {
        if (modifierHold) return  // the finger is still on the modifier: it stays held
        setModifierHighlighted(false)
    }

    private fun setModifierHighlighted(on: Boolean) {
        if (modifierHighlighted == on) {
            modifierKey?.invalidate()
            return
        }
        modifierHighlighted = on
        for (key in letterKeys) refreshKey(key)
        modifierKey?.invalidate()
    }

    private fun tapShift() {
        val now = SystemClock.uptimeMillis()
        shift = when (shift) {
            Shift.Off -> Shift.Once
            Shift.Once -> if (now - lastShiftTap <= ViewConfiguration.getDoubleTapTimeout()) {
                Shift.Locked
            } else {
                Shift.Off
            }
            Shift.Locked -> Shift.Off
        }
        lastShiftTap = now
        refreshLetterLabels()
    }

    private fun longPressLetter(letter: Char): Int? {
        if (!umlauts) return null
        val shifted = shift != Shift.Off
        return when (letter) {
            'a' -> if (shifted) 0x00C4 else 0x00E4
            'o' -> if (shifted) 0x00D6 else 0x00F6
            'u' -> if (shifted) 0x00DC else 0x00FC
            's' -> 0x00DF
            else -> null
        }
    }

    private fun dp(value: Int): Int = (value * resources.displayMetrics.density).toInt()

    private class EmojiSection(val category: Int, val header: View)

    internal enum class Page { Letters, Symbols1, Symbols2, Numbers, Emoji, Clip }
    internal enum class Shift { Off, Once, Locked }
    internal enum class Kind { Letter, Char, Special, Emoji }
    internal enum class Special {
        Shift, Backspace, Symbols, Letters, Space, Enter, MoreSymbols, Numbers, Modifier,
    }

    internal class KeyView(context: Context) : View(context) {
        var owner: KeyboardView? = null
        var kind = Kind.Char
        var special: Special? = null
        var letter = 'a'
        var codePoint = 0
        var emoji = ""
        var label = ""
        var hint = ""
        var symbol = ""
        var wideLeft = false
        var wideRight = false
        var numberPad = false

        /**
         * Pressed while the modifier was held: until its release this key is a function key, whichever
         * of the two is let go first. A letter typed after a selection would replace it.
         */
        var withModifier = false

        private val fill = Paint(Paint.ANTI_ALIAS_FLAG)
        private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val hintPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val rect = RectF()
        private val keyHandler = Handler(Looper.getMainLooper())
        private val longPressTimeout = ViewConfiguration.getLongPressTimeout().toLong()
        private val backspaceDelay = BACKSPACE_DELAY_MS
        private var pressedInside = false
        private var longFired = false
        private var repeating = false
        private var swipeArmed = false
        private var downY = 0f

        private val longPress = Runnable {
            val owner = owner ?: return@Runnable
            if (!pressedInside || swipeArmed || withModifier) return@Runnable
            if (special == Special.Backspace) {
                repeating = true
                longFired = true
                owner.haptics.tick()
                owner.listener?.onBackspace()
                keyHandler.postDelayed(repeatBackspace, BACKSPACE_REPEAT_MS)
                return@Runnable
            }
            if (owner.onKeyLongPress(this)) longFired = true
        }

        private val repeatBackspace = object : Runnable {
            override fun run() {
                val owner = owner ?: return
                if (!repeating || !pressedInside || swipeArmed || withModifier) return
                owner.listener?.onBackspace()
                keyHandler.postDelayed(this, BACKSPACE_REPEAT_MS)
            }
        }

        init {
            isClickable = true
            isFocusable = true
            importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_YES
        }

        override fun onDraw(canvas: Canvas) {
            val owner = owner ?: return
            val inset = owner.dp(3).toFloat()
            val left = if (wideLeft) width / 3f + inset else inset
            val right = if (wideRight) width * 2f / 3f - inset else width - inset
            rect.set(left, inset, right, height - inset)
            val night = owner.night
            val specialKey = kind == Kind.Special && special != Special.Space
            val highlighted = owner.isModifierHighlighted()
            val action = if (kind == Kind.Letter) owner.actionFor(letter) else null
            val dimmed = highlighted && kind == Kind.Letter && action == null
            val modifierOn = special == Special.Modifier && highlighted
            val theme = Theme.of(night)
            // Shifted once: a pale key with a blue arrow; caps lock: a blue key.
            val shiftOnce = special == Special.Shift && owner.shift == Shift.Once
            val shiftOn = special == Special.Shift && owner.shift == Shift.Locked
            val enter = special == Special.Enter
            val selectOn = action == ModifierAction.Command(Shortcut.Select) && owner.isSelecting()
            val onAccent = modifierOn || shiftOn || enter || selectOn
            val keyColor = when {
                swipeArmed && night -> 0xFF8A3A32.toInt()
                swipeArmed -> 0xFFF2B8AE.toInt()
                enter && pressedInside -> theme.accentPressed
                onAccent -> theme.accent
                pressedInside -> theme.pressed
                shiftOnce -> theme.accentSoft
                highlighted && action != null -> theme.accentSoft
                dimmed -> theme.page
                specialKey -> theme.functionKey
                else -> theme.surface
            }
            val radius = owner.dp(8).toFloat()
            if (!night && !dimmed) {
                // A thin shadow under the key, as keys in the light theme stand on the page.
                fill.color = 0x26000000
                rect.offset(0f, owner.dp(1).toFloat())
                canvas.drawRoundRect(rect, radius, radius, fill)
                rect.offset(0f, -owner.dp(1).toFloat())
            }
            fill.color = keyColor
            canvas.drawRoundRect(rect, radius, radius, fill)
            textPaint.color = when {
                onAccent -> theme.onAccent
                shiftOnce -> theme.accent
                dimmed -> theme.dim
                else -> theme.text
            }
            if (!swipeArmed && (special == Special.Shift || enter)) {
                drawIcon(canvas, (rect.left + rect.right) / 2f, rect.centerY(), owner)
                return
            }
            if (special == Special.Space) {
                if (owner.isListening()) {
                    drawMicrophone(canvas, rect.centerX(), rect.centerY(), owner.dp(24), theme.accent)
                } else if (owner.isVoiceOffered() && !highlighted) {
                    drawMicrophone(canvas, rect.right - owner.dp(11), rect.top + owner.dp(11), owner.dp(12), theme.secondary)
                }
            }
            val commandLabel = highlighted && action is ModifierAction.Command
            val shown = if (swipeArmed && symbol.isNotEmpty()) symbol else label
            textPaint.textSize = owner.dp(
                when {
                    commandLabel -> 12
                    kind == Kind.Emoji || action is ModifierAction.Emoji -> 18
                    shown.length > 1 -> 14
                    else -> 20
                },
            ).toFloat()
            textPaint.textAlign = Paint.Align.CENTER
            val textY = height / 2f - (textPaint.descent() + textPaint.ascent()) / 2f
            val midX = (left + right) / 2f
            canvas.drawText(shown, midX, textY, textPaint)
            if (hint.isNotEmpty() && !swipeArmed) {
                hintPaint.color = Theme.of(night).secondary
                hintPaint.textSize = owner.dp(10).toFloat()
                hintPaint.textAlign = Paint.Align.RIGHT
                canvas.drawText(hint, right - owner.dp(4), inset + owner.dp(12), hintPaint)
            }
            if (symbol.isNotEmpty() && !highlighted && !swipeArmed) {
                hintPaint.color = Theme.of(night).secondary
                hintPaint.textSize = owner.dp(10).toFloat()
                hintPaint.textAlign = Paint.Align.CENTER
                canvas.drawText(symbol, midX, inset + owner.dp(12), hintPaint)
            }
        }

        private val microphone by lazy { context.getDrawable(R.drawable.ic_mic)!!.mutate() }

        private fun drawMicrophone(canvas: Canvas, cx: Float, cy: Float, size: Int, color: Int) {
            val left = (cx - size / 2f).toInt()
            val top = (cy - size / 2f).toInt()
            microphone.setTint(color)
            microphone.setBounds(left, top, left + size, top + size)
            microphone.draw(canvas)
        }

        private val iconPath = android.graphics.Path()

        /** Shift: an outlined arrow, filled once shifted, with a bar under it for caps lock. Enter: a return arrow. */
        private fun drawIcon(canvas: Canvas, cx: Float, cy: Float, owner: KeyboardView) {
            val u = owner.dp(1).toFloat()
            textPaint.strokeWidth = 1.8f * u
            textPaint.strokeJoin = Paint.Join.ROUND
            textPaint.strokeCap = Paint.Cap.ROUND
            iconPath.reset()
            if (special == Special.Shift) {
                val top = cy - 9 * u
                iconPath.moveTo(cx, top)
                iconPath.lineTo(cx + 8 * u, top + 8 * u)
                iconPath.lineTo(cx + 4 * u, top + 8 * u)
                iconPath.lineTo(cx + 4 * u, top + 15 * u)
                iconPath.lineTo(cx - 4 * u, top + 15 * u)
                iconPath.lineTo(cx - 4 * u, top + 8 * u)
                iconPath.lineTo(cx - 8 * u, top + 8 * u)
                iconPath.close()
                textPaint.style = if (owner.shift == Shift.Off) Paint.Style.STROKE else Paint.Style.FILL_AND_STROKE
                canvas.drawPath(iconPath, textPaint)
                if (owner.shift == Shift.Locked) {
                    textPaint.style = Paint.Style.FILL
                    canvas.drawRect(cx - 5 * u, top + 17.5f * u, cx + 5 * u, top + 19.5f * u, textPaint)
                }
            } else {
                iconPath.moveTo(cx + 8 * u, cy - 6 * u)
                iconPath.lineTo(cx + 8 * u, cy + 2 * u)
                iconPath.lineTo(cx - 8 * u, cy + 2 * u)
                iconPath.moveTo(cx - 4 * u, cy - 2 * u)
                iconPath.lineTo(cx - 8 * u, cy + 2 * u)
                iconPath.lineTo(cx - 4 * u, cy + 6 * u)
                textPaint.style = Paint.Style.STROKE
                canvas.drawPath(iconPath, textPaint)
            }
            textPaint.style = Paint.Style.FILL
        }

        override fun onTouchEvent(event: MotionEvent): Boolean {
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    owner?.onKeyDown(this)
                    pressedInside = true
                    longFired = false
                    repeating = false
                    swipeArmed = false
                    downY = event.y
                    if (special == Special.Modifier) owner?.modifierStartY = event.y
                    isPressed = true
                    invalidate()
                    keyHandler.removeCallbacks(longPress)
                    keyHandler.removeCallbacks(repeatBackspace)
                    val delay = if (special == Special.Backspace) backspaceDelay else longPressTimeout
                    keyHandler.postDelayed(longPress, delay)
                    return true
                }
                MotionEvent.ACTION_MOVE -> {
                    val inside = event.x >= 0f && event.y >= 0f && event.x < width && event.y < height
                    if (inside != pressedInside) {
                        pressedInside = inside
                        isPressed = inside
                        invalidate()
                    }
                    if (!inside) {
                        keyHandler.removeCallbacks(longPress)
                        repeating = false
                        keyHandler.removeCallbacks(repeatBackspace)
                    }
                    if (special == Special.Modifier) {
                        owner?.onModifierMove(this, event.x, event.y, inside)
                    } else if (special == Special.Backspace) {
                        updateBackspaceSwipe(event.y)
                    } else if (symbol.isNotEmpty()) {
                        updateSymbolSwipe(event.y)
                    }
                    return true
                }
                MotionEvent.ACTION_UP -> {
                    owner?.endVoiceHold(this)
                    owner?.onKeyReleased(this)
                    keyHandler.removeCallbacks(longPress)
                    val fire = pressedInside && !longFired && !repeating
                    val armed = swipeArmed
                    pressedInside = false
                    isPressed = false
                    repeating = false
                    swipeArmed = false
                    keyHandler.removeCallbacks(repeatBackspace)
                    invalidate()
                    if (special == Special.Modifier) {
                        owner?.onModifierReleased()
                        return true
                    }
                    if (armed) {
                        if (special == Special.Backspace) {
                            if (!withModifier) owner?.listener?.onDeleteBefore()
                        } else {
                            owner?.onKeySymbol(this)
                        }
                        return true
                    }
                    if (fire) {
                        performClick()
                    }
                    return true
                }
                MotionEvent.ACTION_CANCEL -> {
                    owner?.endVoiceHold(this)
                    owner?.onKeyReleased(this)
                    keyHandler.removeCallbacks(longPress)
                    keyHandler.removeCallbacks(repeatBackspace)
                    pressedInside = false
                    isPressed = false
                    repeating = false
                    swipeArmed = false
                    invalidate()
                    if (special == Special.Modifier) owner?.onModifierReleased()
                    return true
                }
            }
            return super.onTouchEvent(event)
        }

        fun typeNow() {
            keyHandler.removeCallbacks(longPress)
            keyHandler.removeCallbacks(repeatBackspace)
            if (!longFired) {
                if (swipeArmed && symbol.isNotEmpty()) {
                    owner?.onKeySymbol(this)
                } else if (pressedInside) {
                    performClick()
                }
            }
            longFired = true  // nothing more on release
            repeating = false
            swipeArmed = false
        }

        override fun performClick(): Boolean {
            super.performClick()
            owner?.onKeyTap(this)
            return true
        }

        override fun onDetachedFromWindow() {
            keyHandler.removeCallbacks(longPress)
            keyHandler.removeCallbacks(repeatBackspace)
            owner?.endVoiceHold(this)
            super.onDetachedFromWindow()
        }

        private fun updateBackspaceSwipe(y: Float) {
            val owner = owner ?: return
            val armed = y < 0f && downY - y > owner.dp(SWIPE_ARM_DP)
            if (armed == swipeArmed) return
            swipeArmed = armed
            if (armed) {
                keyHandler.removeCallbacks(longPress)
                repeating = false
                keyHandler.removeCallbacks(repeatBackspace)
            }
            invalidate()
        }

        private fun updateSymbolSwipe(y: Float) {
            val owner = owner ?: return
            val armed = downY - y > owner.dp(SYMBOL_SWIPE_ARM_DP)
            if (armed == swipeArmed) return
            swipeArmed = armed
            if (armed) {
                keyHandler.removeCallbacks(longPress)
                repeating = false
                keyHandler.removeCallbacks(repeatBackspace)
            }
            invalidate()
        }
    }

    private companion object {
        const val VOICE_LEAST_MS = 250L
        const val RESIZE_BAR_DP = 28
        const val SELECT_WAY_DP = 12
        const val CURSOR_STEP_Y_DP = 24
        const val EDGE_DP = 16
        const val EDGE_DELAY_MS = 300L
        const val EDGE_REPEAT_MS = 50L
        const val EDGE_WAY_DP = 8
        const val RESIZE_STEP = 5
        const val CANDIDATE_POOL = 48
        const val CANDIDATE_MAX_DP = 280
        const val REMOVE_ASK_MAX_DP = 116
        const val BACKSPACE_DELAY_MS = 400L
        const val BACKSPACE_REPEAT_MS = 50L
        const val SWIPE_ARM_DP = 40
        const val SYMBOL_SWIPE_ARM_DP = 28
        const val EMOJI_COLUMNS = 8
        const val EMOJI_ROW_DP = 44
        const val EMOJI_TAB_DP = 36
        const val EMOJI_BOTTOM_DP = 44
        const val EMOJI_HEADER_DP = 20
        const val CLIP_CHIP_DP = 32
        const val MAX_CLIP_CHIPS = 2000
        val CATEGORY_NAMES = intArrayOf(
            R.string.emoji_smileys,
            R.string.emoji_people,
            R.string.emoji_animals,
            R.string.emoji_food,
            R.string.emoji_activities,
            R.string.emoji_travel,
            R.string.emoji_objects,
            R.string.emoji_symbols,
        )
        const val ROW1_QWERTY = "qwertyuiop"
        const val ROW1_QWERTZ = "qwertzuiop"
        const val ROW2 = "asdfghjkl"
        const val ROW3 = "zxcvbnm"
        const val ROW3_QWERTZ = "yxcvbnm"
        val ROW1_SYMBOLS = arrayOf("1", "2", "3", "4", "5", "6", "7", "8", "9", "0")
        val ROW2_SYMBOLS = arrayOf("-", "/", ":", ";", "(", ")", "~", "\u201C", "\u201D")
        val ROW3_SYMBOLS = arrayOf("@", ".", "#", "\u3001", "?", "!", "\u2026")
        val NUMBER_WEIGHTS = floatArrayOf(1f, 1.4f, 1.4f, 1.4f, 1.2f)
        val SYMBOLS_1 = arrayOf(
            "1234567890",
            "@€&-+()/\"'",
            ":;!?,.",
        )
        val SYMBOLS_2 = arrayOf(
            "#$%*=_^`~\\",
            "<>[]{}|§°…",
            "„“”–ßäöü",
        )
        const val UMLAUTS = "ßäöü"
        const val UMLAUTS_REPLACED = "—·•×"

    }
}
