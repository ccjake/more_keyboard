package io.github.ccjake.morekeyboard

import android.graphics.Paint
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.util.DisplayMetrics
import android.view.InputDevice
import android.view.KeyCharacterMap
import android.view.KeyEvent
import android.view.inputmethod.CursorAnchorInfo
import android.view.inputmethod.ExtractedTextRequest
import android.view.inputmethod.InputConnection
import java.util.TreeMap

/**
 * Moves the cursor of a text field while the modifier finger slides.
 *
 * Where the editor tells the place of its cursor on the screen (CursorAnchorInfo), the cursor chases
 * a target that moves as far as the finger does, like a mouse pointer on a touch pad: [pump]. No
 * editor says which character is at a point, so the driver sets the cursor, looks where it came out,
 * and corrects, until no character of the line is nearer.
 *
 * Elsewhere the finger's way is counted in steps ([STEP_X_DP], [STEP_Y_DP]). Left and right are counted in the text itself. Only the editor knows where it wraps a line, so
 * up and down are arrow keys, one at a time: the next step waits until the cursor has moved. No
 * arrow is sent at the very start or end of the text, where it would move the focus to another
 * view. On the first line "up" makes editors jump to the start of the text (and "down" on the last
 * line to its end); that is noticed by the cursor staying at the same height, and undone.
 */
class CursorDriver(
    private val connection: () -> InputConnection?,
    /** Start and end of the selection as the editor last reported them, -1 if unknown. */
    private val reported: () -> Pair<Int, Int>,
    private val metrics: () -> DisplayMetrics,
) {
    /** [Asking]: the editor has not told yet where its cursor is. */
    private enum class Mode { Asking, Chase, Steps }

    private var mode = Mode.Steps
    private var restX = 0f  // the finger's way not used yet, in pixels
    private var restY = 0f
    private var wantSelect = false

    // Chasing. Screen pixels; heights are the middle of a line.
    private var targetX = 0f
    private var targetY = 0f
    private var lineY = 0f
    private var lineHeight = 0f
    private var pitch = 0f  // from one line to the next
    private var scale = 0f  // widths in the field per width in [paint]
    private val paint = Paint().apply { textSize = PAINT_SIZE }
    private val samples = TreeMap<Int, Float>()  // places in this line that were looked at
    private var lineMin = -1  // before this line, as far as is known
    private var lineMax = Int.MAX_VALUE  // after this line
    private var onLine = true  // false: a try came out in another line
    private var awaiting = false  // the cursor was set, its place is not known yet
    private var awaitingLine = false  // ... and it is in another line on purpose
    private var tryFrom = 0
    private var collapse = false  // this editor shows the moving end of a selection only as a cursor
    private var tries = 0
    private var seenAt = -1
    private var seenX = 0f
    private var seenY = 0f
    private val pumpLater = Runnable { connection()?.let { pump(it) } }
    private val giveUp = Runnable { toSteps() }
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
        mode = Mode.Steps
        restX = 0f
        restY = 0f
        wantSelect = false
        select = false
        val ic = connection() ?: return
        val extracted = read(ic) ?: return
        text = extracted.text
        offset = extracted.offset
        anchor = extracted.start.coerceIn(0, extracted.text.length)
        focus = extracted.end.coerceIn(0, extracted.text.length)
        awaiting = false
        awaitingLine = false
        collapse = false
        onLine = true
        seenAt = -1
        pitch = 0f
        tries = 0
        val told = ic.requestCursorUpdates(InputConnection.CURSOR_UPDATE_IMMEDIATE or InputConnection.CURSOR_UPDATE_MONITOR)
        if (told && Build.VERSION.SDK_INT >= 28) {
            mode = Mode.Asking
            // With a selection the place of its moving end is asked for once the finger really moves.
            if (anchor == focus) await()
        }
    }

    /** The finger was lifted, or another key acts on the selection: what was sent is settled now. */
    fun stop() {
        pendingX = 0
        pendingY = 0
        handler.removeCallbacks(pumpLater)
        handler.removeCallbacks(giveUp)
        if (waiting) {
            handler.removeCallbacks(check)
            waiting = false
            connection()?.let { ic ->
                val now = if (sent) position(ic) ?: stepFrom else stepFrom
                // Maybe only the jump from the first line to the start, which is not undone yet.
                val jumped = mode == Mode.Chase && now == (if (stepUp) 0 else text?.length ?: 0)
                land(ic, if (jumped) stepFrom else now, jumped)
            }
        } else if (mode == Mode.Chase && text != null && (awaiting || !onLine)) {
            // The last try is not known to be right: the best place that is.
            val best = samples.minByOrNull { kotlin.math.abs(it.value - targetX) }?.key
            if (best != null && !awaitingLine) focus = best
            if (!select) anchor = focus
            connection()?.let { settle(it) }
        } else if (mode == Mode.Chase && text != null && anchor != focus) {
            connection()?.let { settle(it) }
        }
        awaiting = false
        mode = Mode.Steps
        if (text != null) connection()?.requestCursorUpdates(0)
        text = null
    }

    /** The field is gone: nothing more may be sent. */
    fun cancel() {
        handler.removeCallbacks(check)
        handler.removeCallbacks(pumpLater)
        handler.removeCallbacks(giveUp)
        waiting = false
        awaiting = false
        mode = Mode.Steps
        pendingX = 0
        pendingY = 0
        text = null
    }

    /** The finger went [dx], [dy] pixels further. */
    fun move(dx: Float, dy: Float, select: Boolean) {
        wantSelect = select
        when (mode) {
            Mode.Steps -> {
                restX += dx
                restY += dy
                steps()
            }
            Mode.Asking -> {
                restX += dx
                restY += dy
                val far = SLACK_DP * metrics().density
                if (awaiting || (kotlin.math.abs(restX) < far && kotlin.math.abs(restY) < far)) return
                this.select = select
                connection()?.let { place(it, focus) }
            }
            Mode.Chase -> {
                targetX = (targetX + dx).coerceIn(0f, metrics().widthPixels.toFloat())
                targetY = (targetY + dy).coerceIn(0f, metrics().heightPixels.toFloat())
                tries = 0
                connection()?.let { pump(it) }
            }
        }
    }

    /** Both ways count on their own: a thumb slides in an arc, so up is often also sideways. */
    private fun steps() {
        val density = metrics().density
        val dx = (restX / (STEP_X_DP * density)).toInt()
        val dy = (restY / (STEP_Y_DP * density)).toInt()
        restX -= dx * STEP_X_DP * density
        restY -= dy * STEP_Y_DP * density
        if (dx != 0 || dy != 0) step(dx, dy, wantSelect)
    }

    /** The editor does not tell where its cursor is (any more): the finger's way is counted from here. */
    private fun toSteps() {
        if (mode == Mode.Steps) return
        val chased = mode == Mode.Chase
        val unsure = chased && (awaiting || !onLine)
        mode = Mode.Steps
        awaiting = false
        handler.removeCallbacks(pumpLater)
        handler.removeCallbacks(giveUp)
        pendingY = 0
        edge = 0
        if (chased) {
            restX = 0f
            restY = 0f
        }
        if (unsure && samples.isNotEmpty() && !awaitingLine) {
            focus = samples.minByOrNull { kotlin.math.abs(it.value - targetX) }!!.key
            if (!select) anchor = focus
        }
        if (unsure || anchor != focus) connection()?.let { settle(it) }
        steps()
    }

    private fun await() {
        awaiting = true
        handler.removeCallbacks(giveUp)
        handler.postDelayed(giveUp, STEP_TIMEOUT_MS)
    }

    /** Sets the cursor, or the moving end of the selection; [onAnchorInfo] tells where it came out. */
    private fun place(ic: InputConnection, to: Int) {
        focus = to
        if (!select) anchor = to
        tries++
        await()
        // Editors tell the place of the start of a selection, so the moving end goes there.
        if (collapse || anchor == focus) ic.setSelection(focus + offset, focus + offset)
        else ic.setSelection(focus + offset, anchor + offset)
    }

    /** Not every editor takes a selection whose end is before its start. */
    private fun settle(ic: InputConnection) {
        ic.setSelection(minOf(anchor, focus) + offset, maxOf(anchor, focus) + offset)
    }

    private fun newLine(x: Float, y: Float) {
        lineY = y
        lineMin = -1
        lineMax = Int.MAX_VALUE
        onLine = true
        samples.clear()
        samples[focus] = x
    }

    private fun placeKnown(x: Float, y: Float, height: Float) {
        val asked = awaiting
        awaiting = false
        handler.removeCallbacks(giveUp)
        if (height > 0) lineHeight = height
        if (mode == Mode.Asking) {
            mode = Mode.Chase
            pitch = lineHeight
            scale = lineHeight * 0.85f / PAINT_SIZE  // until two places are known
            targetX = x + restX
            targetY = y + restY
            restX = 0f
            restY = 0f
            newLine(x, y)
        } else if (awaitingLine) {
            newLine(x, y)
        } else if (!asked) {
            // The text scrolled under the cursor.
            if (!onLine) return
            if (kotlin.math.abs(y - lineY) < 1f && kotlin.math.abs(x - (samples[focus] ?: x)) < 1f) return
            newLine(x, y)
            pause()
            return
        } else if (focus in samples) {
            onLine = true
            lineY = y
            if (kotlin.math.abs(samples.getValue(focus) - x) >= 1f) newLine(x, y)
        } else if (kotlin.math.abs(y - lineY) > lineHeight / 2) {
            onLine = false
            if (focus > tryFrom) lineMax = minOf(lineMax, focus) else lineMin = maxOf(lineMin, focus)
        } else {
            onLine = true
            val before = samples.lowerEntry(focus)
            val after = samples.higherEntry(focus)
            if ((before != null && before.value >= x) || (after != null && after.value <= x)) {
                // Not in order: the line scrolled sideways.
                newLine(x, y)
                pause()
                return
            }
            samples[focus] = x
            val near = before ?: after
            if (near != null) scale = ((x - near.value) / signedWidth(near.key, focus)).coerceIn(lineHeight * 0.2f / PAINT_SIZE, lineHeight * 3f / PAINT_SIZE)
        }
        awaitingLine = false
        connection()?.let {
            if (collapse && anchor != focus) settle(it)
            pump(it)
        }
    }

    /** While the text scrolls under a resting target: not faster than one can follow. */
    private fun pause() {
        awaitingLine = false
        handler.removeCallbacks(pumpLater)
        handler.postDelayed(pumpLater, SCROLL_MS)
    }

    /** One step nearer to the target, if there is one: first the line, then the character in it. */
    private fun pump(ic: InputConnection) {
        val text = text ?: return
        if (mode != Mode.Chase || awaiting || waiting || tries > MAX_TRIES) return
        if (onLine) {
            select = wantSelect
            val away = targetY - lineY
            if (vertical && kotlin.math.abs(away) > pitch * LINE_SHARE) {
                val up = away < 0
                if (if (up) focus == 0 else focus == text.length) edge = if (up) -1 else 1
                if (edge != (if (up) -1 else 1)) {
                    tries++
                    pendingY = if (up) -1 else 1
                    next(ic)
                    return
                }
                // No line there: the target waits at the edge, so that turning back works at once.
                targetY = lineY + (if (up) -pitch else pitch) / 2
            }
        }
        val to = nearest(text)
        if (to == focus) return
        tryFrom = samples.floorKey(to) ?: samples.ceilingKey(to) ?: focus
        place(ic, to)
    }

    /**
     * The place of the line nearest to the target, as far as is known. Between and beyond the places
     * looked at, the widths of the characters in the system's font are the guess.
     */
    private fun nearest(text: CharSequence): Int {
        val left = samples.entries.lastOrNull { it.value <= targetX }
        val right = samples.entries.firstOrNull { it.value > targetX }
        if (left != null && right != null) {
            val gap = right.value - left.value
            if (CursorMoves.chars(text, left.key, 1) >= right.key) {
                // A little past the middle only, or the cursor trembles with the finger.
                val share = (targetX - left.value) / gap
                return if (share < (if (focus == left.key) 0.6f else if (focus == right.key) 0.4f else 0.5f)) left.key else right.key
            }
            return walk(text, left.key, targetX - left.value, gap / signedWidth(left.key, right.key), right.key)
        }
        if (left != null) {
            // The line goes on to the right, as far as is known.
            var end = left.key
            while (end < text.length && text[end] != '\n' && end - left.key < MAX_LINE) end++
            val last = minOf(lineMax - 1, end)
            val to = walk(text, left.key, targetX - left.value, scale, last)
            // The end of the line is somewhere before lineMax.
            if (to == last && last < end && to > left.key) return maxOf(whole(text, (left.key + last) / 2), CursorMoves.chars(text, left.key, 1))
            return to
        }
        if (right != null) {
            var start = right.key
            while (start > 0 && text[start - 1] != '\n' && right.key - start < MAX_LINE) start--
            val last = maxOf(lineMin + 1, start)
            val to = walk(text, right.key, targetX - right.value, scale, last)
            if (to == last && last > start && to < right.key) return minOf(whole(text, (right.key + last + 1) / 2), CursorMoves.chars(text, right.key, -1))
            return to
        }
        return focus
    }

    /** From a known place [way] pixels on, right or left, by the widths of the characters, not past [last]. */
    private fun walk(text: CharSequence, from: Int, way: Float, scale: Float, last: Int): Int {
        val dir = if (last < from) -1 else 1
        var rest = kotlin.math.abs(way)
        var at = from
        while (at != last) {
            val next = CursorMoves.chars(text, at, dir)
            if (next == at || (next - last) * dir > 0) break
            val width = kotlin.math.abs(signedWidth(at, next)) * scale
            if (rest < width / 2) break
            rest -= width
            at = next
        }
        return at
    }

    private fun signedWidth(from: Int, to: Int): Float {
        val text = text ?: return 1f
        val width = maxOf(paint.measureText(text, minOf(from, to), maxOf(from, to)), 1f)
        return if (to < from) -width else width
    }

    /** Not between the two halves of a character. */
    private fun whole(text: CharSequence, at: Int): Int {
        val i = at.coerceIn(0, text.length)
        return if (i > 0 && i < text.length && Character.isLowSurrogate(text[i]) && Character.isHighSurrogate(text[i - 1])) i - 1 else i
    }

    private fun step(dx: Int, dy: Int, select: Boolean) {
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
        if (text == null) return
        val start = info.selectionStart - offset
        val end = info.selectionEnd - offset
        if (start == end) {
            anchorAt = start
            anchorBaseline = info.insertionMarkerBaseline
            heightsKnown = !anchorBaseline.isNaN()
        }
        if (mode == Mode.Steps) return
        val points = floatArrayOf(
            info.insertionMarkerHorizontal, info.insertionMarkerTop, info.insertionMarkerHorizontal, info.insertionMarkerBottom,
        )
        val known = points.none { it.isNaN() } && points[3] > points[1]
        if (known) info.matrix.mapPoints(points)
        val y = (points[1] + points[3]) / 2
        if (start == end) {
            seenAt = if (known) start else -1
            seenX = points[0]
            seenY = y
        }
        if (waiting) return
        val moving = start == focus && (start == end || end == anchor)
        if (moving && known) {
            if (awaiting || start == end || !collapse) placeKnown(points[0], y, points[3] - points[1])
        } else if (awaiting && start != end && !collapse && minOf(start, end) == minOf(anchor, focus) && maxOf(start, end) == maxOf(anchor, focus)) {
            collapse = true
            connection()?.let { place(it, focus) }
        } else if (awaiting && start == end && moving) {
            toSteps()
        }
    }

    private fun next(ic: InputConnection) {
        val text = text ?: return
        if (pendingX != 0) {
            val to = CursorMoves.chars(text, focus, pendingX)
            pendingX = 0
            if (to != focus) edge = 0
            focus = to
            if (!select) anchor = to
            settle(ic)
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
        settle(ic)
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
            if (mode == Mode.Chase) {
                waiting = false
                noArrow(ic, text)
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
                settle(ic)
                if (mode == Mode.Chase) pump(ic) else next(ic)
                return
            }
        }
        if (mode == Mode.Chase && seenAt != now) {
            if (stepLanded < 0) {
                stepLanded = now
                stepDeadline = SystemClock.uptimeMillis() + STEP_TIMEOUT_MS
            }
            if (SystemClock.uptimeMillis() < stepDeadline) {
                handler.postDelayed(check, POLL_MS)
                return
            }
        }
        waiting = false
        edge = 0
        land(ic, now)
        if (mode != Mode.Chase) {
            next(ic)
        } else if (seenAt != now) {
            toSteps()
        } else {
            val moved = kotlin.math.abs(seenY - lineY)
            newLine(seenX, seenY)
            if (moved < lineHeight / 2) {
                pause()  // the text scrolled instead
            } else {
                if (moved < lineHeight * 4) pitch = moved
                pump(ic)
            }
        }
    }

    /** The arrow key did nothing: no line there, or an editor without arrow keys, where only line breaks are known. */
    private fun noArrow(ic: InputConnection, text: CharSequence) {
        val hasLine = if (stepUp) '\n' in text.subSequence(0, focus) else '\n' in text.subSequence(focus, text.length)
        if (!hasLine) {
            edge = if (stepUp) -1 else 1
            land(ic, focus)
            pump(ic)
            return
        }
        awaitingLine = true
        place(ic, CursorMoves.lines(text, focus, if (stepUp) -1 else 1))
    }

    private fun land(ic: InputConnection, now: Int, always: Boolean = false) {
        focus = now
        if (!stepSelect) anchor = now
        if (always || anchor != focus) settle(ic)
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
        const val STEP_X_DP = 12
        const val STEP_Y_DP = 24
        const val SLACK_DP = 8
        const val LINE_SHARE = 0.65f  // so far towards the next line, a slide that is not quite level stays
        const val SCROLL_MS = 80L
        const val MAX_TRIES = 400
        const val MAX_LINE = 2000
        const val PAINT_SIZE = 100f
        const val POLL_MS = 12L
        const val HEIGHT_TIMEOUT_MS = 60L
        const val STEP_TIMEOUT_MS = 250L
        const val AROUND = 2000
    }
}
