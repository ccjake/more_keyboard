package io.github.ccjake.morekeyboard

import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.InputDevice
import android.view.KeyCharacterMap
import android.view.KeyEvent
import android.view.inputmethod.CursorAnchorInfo
import android.view.inputmethod.ExtractedTextRequest
import android.view.inputmethod.InputConnection

/**
 * Moves the cursor of a text field while the modifier finger slides.
 *
 * Left and right are counted in the text itself. Only the editor knows where it wraps a line, so
 * up and down are arrow keys, one at a time: the next step waits until the cursor has moved. No
 * arrow is sent at the very start or end of the text, where it would move the focus to another
 * view. On the first line "up" makes editors jump to the start of the text (and "down" on the last
 * line to its end); that is noticed by the cursor staying at the same height, and undone.
 */
class CursorDriver(
    private val connection: () -> InputConnection?,
    /** Start and end of the selection as the editor last reported them, -1 if unknown. */
    private val reported: () -> Pair<Int, Int>,
) {
    private val handler = Handler(Looper.getMainLooper())
    private var text: CharSequence? = null
    private var offset = 0
    private var anchor = 0
    private var focus = 0
    private var vertical = false
    private var select = false
    private var pendingX = 0
    private var pendingY = 0

    // The arrow key that has been sent and not answered yet.
    private var waiting = false
    private var sent = false
    private var arrowsIgnored = false
    private var stepUp = false
    private var stepSelect = false
    private var stepFrom = 0
    private var stepLanded = -1
    private var stepDeadline = 0L
    private var stepBaseline = Float.NaN
    private var edge = 0  // -1: on the first line, 1: on the last line, as found by a step

    private var heightsKnown = false
    private var anchorAt = -1
    private var anchorBaseline = Float.NaN

    private val check = Runnable { checkStep() }

    /** The finger left the modifier key. The composition must be finished before. */
    fun start(upAndDown: Boolean) {
        stop()
        vertical = upAndDown
        arrowsIgnored = false
        anchorAt = -1
        anchorBaseline = Float.NaN
        heightsKnown = false
        edge = 0
        val ic = connection() ?: return
        val extracted = read(ic) ?: return
        text = extracted.text
        offset = extracted.offset
        anchor = extracted.start.coerceIn(0, extracted.text.length)
        focus = extracted.end.coerceIn(0, extracted.text.length)
        if (vertical) {
            ic.requestCursorUpdates(InputConnection.CURSOR_UPDATE_IMMEDIATE or InputConnection.CURSOR_UPDATE_MONITOR)
        }
    }

    /** The finger was lifted, or another key acts on the selection: what was sent is settled now. */
    fun stop() {
        pendingX = 0
        pendingY = 0
        if (waiting) {
            handler.removeCallbacks(check)
            waiting = false
            connection()?.let { ic ->
                land(ic, if (sent) position(ic) ?: stepFrom else stepFrom)
            }
        }
        if (text != null && vertical) connection()?.requestCursorUpdates(0)
        text = null
    }

    /** The field is gone: nothing more may be sent. */
    fun cancel() {
        handler.removeCallbacks(check)
        waiting = false
        pendingX = 0
        pendingY = 0
        text = null
    }

    fun move(dx: Int, dy: Int, select: Boolean) {
        val ic = connection() ?: return
        this.select = select
        if (text == null) {
            // The editor does not give its text at all: plain arrow keys.
            if (dy != 0 && vertical) {
                arrows(ic, if (dy < 0) KeyEvent.KEYCODE_DPAD_UP else KeyEvent.KEYCODE_DPAD_DOWN, kotlin.math.abs(dy), select)
            }
            arrows(ic, if (dx < 0) KeyEvent.KEYCODE_DPAD_LEFT else KeyEvent.KEYCODE_DPAD_RIGHT, kotlin.math.abs(dx), select)
            return
        }
        pendingX += dx
        if (vertical) pendingY += dy
        if (!waiting) next(ic)
    }

    fun onAnchorInfo(info: CursorAnchorInfo) {
        if (info.selectionStart != info.selectionEnd) return
        anchorAt = info.selectionStart - offset
        anchorBaseline = info.insertionMarkerBaseline
        heightsKnown = !anchorBaseline.isNaN()
    }

    private fun next(ic: InputConnection) {
        val text = text ?: return
        if (pendingX != 0) {
            val to = CursorMoves.chars(text, focus, pendingX)
            pendingX = 0
            if (to != focus) edge = 0
            focus = to
            if (!select) anchor = to
            ic.setSelection(anchor + offset, focus + offset)
        }
        if (pendingY == 0) return
        val up = pendingY < 0
        val atEnd = if (up) focus == 0 || edge < 0 else focus == text.length || edge > 0
        if (atEnd) {
            pendingY = 0
            return
        }
        if (Build.VERSION.SDK_INT < 28) {
            // There an arrow on the first or last line leaves the field; whole paragraphs instead.
            paragraphs(ic, text, up)
            return
        }
        if (arrowsIgnored) {
            paragraphs(ic, text, up)
            return
        }
        pendingY += if (up) 1 else -1
        stepUp = up
        stepSelect = select
        stepFrom = focus
        stepLanded = -1
        waiting = true
        sent = false
        stepDeadline = SystemClock.uptimeMillis() + HEIGHT_TIMEOUT_MS
        // With a selection the arrow would start from one of its ends: the cursor goes alone.
        if (anchor != focus) ic.setSelection(focus + offset, focus + offset)
        send(ic)
    }

    /** Sends the arrow key once the height of the cursor is known, if the editor tells it at all. */
    private fun send(ic: InputConnection) {
        if (heightsKnown && anchorAt != stepFrom && SystemClock.uptimeMillis() < stepDeadline) {
            handler.postDelayed(check, POLL_MS)
            return
        }
        stepBaseline = if (anchorAt == stepFrom) anchorBaseline else Float.NaN
        arrows(ic, if (stepUp) KeyEvent.KEYCODE_DPAD_UP else KeyEvent.KEYCODE_DPAD_DOWN, 1, false)
        sent = true
        stepDeadline = SystemClock.uptimeMillis() + STEP_TIMEOUT_MS
        handler.postDelayed(check, POLL_MS)
    }

    /** For editors that take no arrow keys: only line breaks are known, a line stays if there is none. */
    private fun paragraphs(ic: InputConnection, text: CharSequence, up: Boolean) {
        val count = pendingY
        pendingY = 0
        val hasLine = if (up) '\n' in text.subSequence(0, focus) else '\n' in text.subSequence(focus, text.length)
        if (!hasLine) return
        focus = CursorMoves.lines(text, focus, count)
        if (!select) anchor = focus
        ic.setSelection(anchor + offset, focus + offset)
    }

    private fun checkStep() {
        if (!waiting) return
        val ic = connection()
        val text = text
        if (ic == null || text == null) {
            waiting = false
            return
        }
        if (!sent) {
            send(ic)
            return
        }
        val late = SystemClock.uptimeMillis() >= stepDeadline
        val now = if (stepLanded >= 0) stepLanded else position(ic) ?: stepFrom
        if (now == stepFrom) {
            if (!late) {
                handler.postDelayed(check, POLL_MS)
                return
            }
            // The key did nothing: this editor takes no arrow keys.
            arrowsIgnored = true
            pendingY += if (stepUp) -1 else 1
        } else if (now == (if (stepUp) 0 else text.length) && !stepBaseline.isNaN()) {
            // The start or end of the text: a line further, or only the end of the same line?
            if (stepLanded < 0) {
                stepLanded = now
                stepDeadline = SystemClock.uptimeMillis() + STEP_TIMEOUT_MS
            }
            if (anchorAt != now && SystemClock.uptimeMillis() < stepDeadline) {
                handler.postDelayed(check, POLL_MS)
                return
            }
            if (anchorAt == now && kotlin.math.abs(anchorBaseline - stepBaseline) < 1f) {
                waiting = false
                pendingY = 0
                edge = if (stepUp) -1 else 1
                focus = stepFrom
                if (!stepSelect) anchor = focus
                ic.setSelection(anchor + offset, focus + offset)
                next(ic)
                return
            }
        }
        waiting = false
        edge = 0
        land(ic, now)
        next(ic)
    }

    private fun land(ic: InputConnection, now: Int) {
        focus = now
        if (!stepSelect) anchor = now
        if (anchor != focus) ic.setSelection(anchor + offset, focus + offset)
    }

    private class Field(val text: CharSequence, val offset: Int, val start: Int, val end: Int)

    private fun read(ic: InputConnection): Field? {
        val extracted = ic.getExtractedText(ExtractedTextRequest(), 0)
        if (extracted?.text != null && extracted.selectionStart >= 0 && extracted.selectionEnd >= 0) {
            return Field(extracted.text, extracted.startOffset, extracted.selectionStart, extracted.selectionEnd)
        }
        // Some editors only give the text around the cursor.
        val (a, b) = reported()
        if (a < 0 || b < 0) return null
        val before = ic.getTextBeforeCursor(AROUND, 0) ?: return null
        val after = ic.getTextAfterCursor(AROUND, 0) ?: return null
        val selected = if (a == b) "" else ic.getSelectedText(0) ?: return null
        val offset = minOf(a, b) - before.length
        if (offset < 0) return null
        return Field("$before$selected$after", offset, a - offset, b - offset)
    }

    private fun position(ic: InputConnection): Int? {
        val length = text?.length ?: return null
        val field = read(ic) ?: return null
        return (field.offset + field.end - offset).coerceIn(0, length)
    }

    private fun arrows(ic: InputConnection, code: Int, times: Int, select: Boolean) {
        if (times == 0) return
        val meta = if (select) KeyEvent.META_SHIFT_ON or KeyEvent.META_SHIFT_LEFT_ON else 0
        fun key(action: Int, code: Int, meta: Int) {
            val now = SystemClock.uptimeMillis()
            // Without FLAG_KEEP_TOUCH_MODE the window may take an arrow key itself, to leave touch mode.
            ic.sendKeyEvent(
                KeyEvent(
                    now, now, action, code, 0, meta, KeyCharacterMap.VIRTUAL_KEYBOARD, 0,
                    KeyEvent.FLAG_SOFT_KEYBOARD or KeyEvent.FLAG_KEEP_TOUCH_MODE, InputDevice.SOURCE_KEYBOARD,
                ),
            )
        }
        // Text views read a held shift from their own state, so the shift key itself goes first.
        if (select) key(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_SHIFT_LEFT, meta)
        repeat(times) {
            key(KeyEvent.ACTION_DOWN, code, meta)
            key(KeyEvent.ACTION_UP, code, meta)
        }
        if (select) key(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_SHIFT_LEFT, 0)
    }

    private companion object {
        const val POLL_MS = 12L
        const val HEIGHT_TIMEOUT_MS = 60L
        const val STEP_TIMEOUT_MS = 250L
        const val AROUND = 2000
    }
}
