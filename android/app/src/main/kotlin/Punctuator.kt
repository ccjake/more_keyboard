package io.github.ccjake.morekeyboard

import com.k2fsa.sherpa.onnx.OfflinePunctuation
import com.k2fsa.sherpa.onnx.OfflinePunctuationConfig
import com.k2fsa.sherpa.onnx.OfflinePunctuationModelConfig
import java.io.File

/** Adds the marks that the speech models leave out, most of all at the end. */
internal class Punctuator private constructor(private val model: OfflinePunctuation) {
    fun add(text: String): String {
        val plain = withoutMarks(text)
        return if (plain.isEmpty()) text else merge(text, model.addPunctuation(plain))
    }

    fun release() = model.release()

    companion object {
        private const val MARKS = "，。？！、；：,.?!;:"
        private const val ASCII = ",.?!,;:,.?!;:"
        private const val SHORT = 5

        fun load(folder: File): Punctuator? = SpeechEngine.guarded(VoiceModel.MARKS, folder) {
            val model = OfflinePunctuationModelConfig().apply {
                ctTransformer = File(folder, VoiceModel.MARKS_FILE).path
                numThreads = 2
            }
            Punctuator(OfflinePunctuation(null, OfflinePunctuationConfig(model)))
        }

        private fun han(c: Char) = Character.UnicodeScript.of(c.code) == Character.UnicodeScript.HAN

        /** What the model expects: no marks, and spaces only around other than Chinese. A 3.5 stays one. */
        fun withoutMarks(text: String): String {
            val out = StringBuilder()
            for ((i, c) in text.withIndex()) {
                val inNumber = i > 0 && i + 1 < text.length && text[i - 1].isDigit() && text[i + 1].isDigit()
                if (c.isWhitespace() || c in MARKS && !inNumber) {
                    if (out.isNotEmpty() && out.last() != ' ') out.append(' ')
                } else {
                    if (out.length > 1 && out.last() == ' ' && han(c) && han(out[out.length - 2])) {
                        out.setLength(out.length - 1)
                    }
                    out.append(c)
                }
            }
            return out.trim().toString()
        }

        /** [text] with the marks of [marked] where it has none. Its own are more often right. */
        fun merge(text: String, marked: String): String {
            val letters = text.indices.filter { text[it].isLetterOrDigit() }
            val marks = CharArray(letters.size) { ' ' }
            var n = 0
            for (c in marked) {
                if (c.isLetterOrDigit()) {
                    if (n == letters.size || !c.equals(text[letters[n]], ignoreCase = true)) return text
                    n++
                } else if (n > 0 && c in MARKS) {
                    marks[n - 1] = c
                }
            }
            if (n != letters.size) return text
            val out = StringBuilder()
            var from = 0
            for ((i, at) in letters.withIndex()) {
                out.append(text, from, at + 1)
                from = at + 1
                val next = letters.getOrNull(i + 1)
                val gap = text.substring(from, next ?: text.length)
                val kind = MARKS.indexOf(marks[i])
                if (kind < 0 || gap.isNotBlank()) continue
                val chinese = han(text[at]) || next != null && han(text[next])
                if (next != null && !chinese && gap.isEmpty()) continue  // inside a word or number
                if (next == null && letters.size < SHORT && ASCII[kind] == '.') continue  // a word, not a sentence
                out.append(if (chinese) MARKS[kind] else ASCII[kind])
            }
            return out.append(text, from, text.length).toString()
        }
    }
}
