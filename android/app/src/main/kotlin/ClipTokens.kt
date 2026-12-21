package io.github.ccjake.morekeyboard

import java.text.BreakIterator

/** Cuts a copied text into pieces that can be picked and joined again. */
object ClipTokens {
    data class Token(val text: String, val start: Int, val end: Int, val newLine: Boolean)

    fun split(text: String): List<Token> {
        return try {
            splitOrThrow(text)
        } catch (_: Exception) {
            emptyList()
        }
    }

    fun join(text: String, tokens: List<Token>, picked: List<Int>): String {
        return try {
            joinOrThrow(text, tokens, picked)
        } catch (_: Exception) {
            ""
        }
    }

    private fun splitOrThrow(text: String): List<Token> {
        if (text.isEmpty()) return emptyList()
        val limit = splitLimit(text)
        val out = ArrayList<Token>()
        var i = 0
        var sawBreak = false
        var graphemes: BreakIterator? = null  // made once, only when needed
        while (i < limit) {
            val cp = text.codePointAt(i)
            val width = Character.charCount(cp)
            if (isSpace(cp)) {
                if (cp == '\n'.code) sawBreak = true
                i += width
                continue
            }
            val start = i
            i = when {
                isCjk(cp) -> i + width
                isWordChar(cp) -> consumeWord(text, i, limit)
                else -> {
                    val it = graphemes ?: BreakIterator.getCharacterInstance().also {
                        it.setText(text.substring(0, limit))
                        graphemes = it
                    }
                    consumeGrapheme(it, text, i, limit)
                }
            }
            if (i <= start) i = (start + width).coerceAtMost(limit)
            val newLine = out.isNotEmpty() && sawBreak
            out.add(Token(text.substring(start, i), start, i, newLine))
            sawBreak = false
        }
        return out
    }

    private fun joinOrThrow(text: String, tokens: List<Token>, picked: List<Int>): String {
        if (picked.isEmpty() || tokens.isEmpty()) return ""
        val indices = picked.filter { it in tokens.indices }.distinct().sorted()
        if (indices.isEmpty()) return ""
        val out = StringBuilder()
        var prev = -1
        for (index in indices) {
            val token = tokens[index]
            if (prev >= 0) {
                if (index == prev + 1) {
                    val from = tokens[prev].end
                    val to = token.start
                    if (from in 0..text.length && to in from..text.length) {
                        out.append(text, from, to)
                    }
                } else if (!(cjkCharToken(tokens[prev]) && cjkCharToken(token))) {
                    out.append(' ')
                }
            }
            out.append(token.text)
            prev = index
        }
        return out.toString()
    }

    private fun splitLimit(text: String): Int {
        if (text.length <= MAX_UNITS) return text.length
        var limit = MAX_UNITS
        if (limit > 0 && Character.isHighSurrogate(text[limit - 1])) --limit
        return limit
    }

    private fun consumeWord(text: String, start: Int, limit: Int): Int {
        var i = start
        i = consumeWordChars(text, i, limit)
        while (i < limit) {
            val cp = text.codePointAt(i)
            val width = Character.charCount(cp)
            val next = i + width
            if (next >= limit) break
            val after = text.codePointAt(next)
            val prev = previousCodePoint(text, i, start)
            if (isJoiner(cp) && isLetterOrDigit(prev) && isLetterOrDigit(after)) {
                i = consumeWordChars(text, next, limit)
                continue
            }
            if (isDigitJoiner(cp) && Character.isDigit(prev) && Character.isDigit(after)) {
                i = consumeWordChars(text, next, limit)
                continue
            }
            break
        }
        return i
    }

    private fun consumeWordChars(text: String, start: Int, limit: Int): Int {
        var i = start
        while (i < limit) {
            val cp = text.codePointAt(i)
            if (!isWordChar(cp)) break
            i += Character.charCount(cp)
        }
        return i
    }

    private fun consumeGrapheme(it: BreakIterator, text: String, start: Int, limit: Int): Int {
        val next = it.following(start)
        return if (next == BreakIterator.DONE || next <= start) {
            (start + Character.charCount(text.codePointAt(start))).coerceAtMost(limit)
        } else {
            next.coerceAtMost(limit)
        }
    }

    private fun previousCodePoint(text: String, index: Int, start: Int): Int {
        if (index <= start) return -1
        return text.codePointBefore(index)
    }

    private fun isSpace(cp: Int): Boolean = Character.isWhitespace(cp) || Character.isSpaceChar(cp)

    private fun isCjk(cp: Int): Boolean {
        val script = Character.UnicodeScript.of(cp)
        return script == Character.UnicodeScript.HAN ||
            script == Character.UnicodeScript.HIRAGANA ||
            script == Character.UnicodeScript.KATAKANA ||
            script == Character.UnicodeScript.HANGUL
    }

    private fun isWordChar(cp: Int): Boolean {
        if (isCjk(cp) || isSpace(cp)) return false
        if (Character.isLetter(cp) || Character.isDigit(cp)) return true
        return when (Character.getType(cp)) {
            Character.NON_SPACING_MARK.toInt(),
            Character.COMBINING_SPACING_MARK.toInt(),
            Character.ENCLOSING_MARK.toInt(),
            -> true
            else -> false
        }
    }

    private fun isLetterOrDigit(cp: Int): Boolean {
        if (cp < 0 || isCjk(cp)) return false
        return Character.isLetter(cp) || Character.isDigit(cp)
    }

    private fun isJoiner(cp: Int): Boolean = cp == '\''.code || cp == 0x2019 || cp == '-'.code

    private fun isDigitJoiner(cp: Int): Boolean =
        cp == '.'.code || cp == ','.code || cp == ':'.code || cp == '/'.code

    private fun cjkCharToken(token: Token): Boolean {
        if (token.text.isEmpty()) return false
        if (token.text.codePointCount(0, token.text.length) != 1) return false
        return isCjk(token.text.codePointAt(0))
    }

    private const val MAX_UNITS = 20_000
}
