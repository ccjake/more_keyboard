package io.github.ccjake.morekeyboard

import com.k2fsa.sherpa.onnx.FeatureConfig
import com.k2fsa.sherpa.onnx.OfflineModelConfig
import com.k2fsa.sherpa.onnx.OfflineRecognizer
import com.k2fsa.sherpa.onnx.OfflineRecognizerConfig
import com.k2fsa.sherpa.onnx.OfflineTransducerModelConfig
import java.io.File
import kotlin.math.abs
import kotlin.math.ln

/** Recognises a recording that is complete. It prefers the words that the user has. */
internal class WholeRecognizer private constructor(private val recognizer: OfflineRecognizer, private val hints: VoiceHints) {
    /** Empty if there is nothing to hear. */
    fun recognise(
        samples: FloatArray,
        phrases: List<String>,
        learned: List<String>,
        cancelled: () -> Boolean = { false },
    ): String {
        val words = hints.encode(phrases, learned)
        val out = StringBuilder()
        for (part in pieces(samples)) {
            if (cancelled()) return ""
            if (part.last - part.first + 1 < LEAST) continue
            val stream = recognizer.createStream(words)
            try {
                stream.acceptWaveform(samples.copyOfRange(part.first, part.last + 1), VoiceInput.RATE)
                recognizer.decode(stream)
                val text = recognizer.getResult(stream).text.trim()
                if (out.isNotEmpty() && text.isNotEmpty()) out.append(' ')
                out.append(text)
            } finally {
                stream.release()
            }
        }
        return out.toString()
    }

    fun release() = recognizer.release()

    companion object {
        private const val LEAST = VoiceInput.RATE / 2  // the library ends the process on a few milliseconds
        private const val LONGEST = VoiceInput.RATE * 20  // and on about a minute
        private const val QUIET = VoiceInput.RATE / 5
        private const val STEP = VoiceInput.RATE / 20

        fun load(folder: File): WholeRecognizer? = SpeechEngine.guarded(VoiceModel.WHOLE, folder) {
            val files = VoiceModel.WHOLE
            val tokenFile = File(folder, VoiceModel.TOKENS)
            val model = OfflineModelConfig().apply {
                transducer = OfflineTransducerModelConfig().apply {
                    encoder = File(folder, files.encoder).path
                    decoder = File(folder, files.decoder).path
                    joiner = File(folder, files.joiner).path
                }
                tokens = tokenFile.path
                numThreads = 2
                modelType = "transducer"
                modelingUnit = "cjkchar"  // not used: the words are given as tokens
            }
            val recognizer = OfflineRecognizer(
                null,
                OfflineRecognizerConfig().apply {
                    featConfig = FeatureConfig(VoiceInput.RATE, 80, 0f)
                    modelConfig = model
                    decodingMethod = "modified_beam_search"
                    maxActivePaths = 4
                },
            )
            WholeRecognizer(recognizer, VoiceHints(tokenFile.readLines().map { it.substringBeforeLast(' ') }))
        }

        /** Cuts a long recording where it is quietest. */
        fun pieces(samples: FloatArray): List<IntRange> {
            val out = ArrayList<IntRange>()
            var from = 0
            while (samples.size - from > LONGEST) {
                var best = from + LONGEST / 2
                var least = Double.MAX_VALUE
                for (at in from + LONGEST / 2..from + LONGEST - QUIET step STEP) {
                    var loud = 0.0
                    for (i in at until at + QUIET) loud += abs(samples[i])
                    if (loud < least) {
                        least = loud
                        best = at + QUIET / 2
                    }
                }
                out.add(from until best)
                from = best
            }
            out.add(from until samples.size)
            return out
        }
    }
}

/** Writes words the way the library wants them: as the [tokens] of the model, which are in the order of its file. */
internal class VoiceHints(tokens: List<String>) {
    private val ids = tokens.withIndex().associate { (id, token) -> token to id }
    // The pieces of words come last, the most frequent first. Their real weights are not in the file.
    private val firstPiece = (ids["$START" + "the"] ?: tokens.size) - 3
    private val longest = tokens.maxOfOrNull { it.length } ?: 0

    fun encode(phrases: List<String>, learned: List<String>): String {
        val out = LinkedHashMap<String, String>()
        for (word in phrases) if (word.length <= MAX_LENGTH && letters(word) >= 2) split(word)?.let { out[it] = PHRASE }
        for (word in learned) {
            if (out.size >= MAX_WORDS) break
            // Latin words are German or too short to tell apart by ear.
            if (word.length in 2..MAX_LENGTH && word.all(::chinese)) split(word)?.let { out.putIfAbsent(it, LEARNED) }
        }
        return out.entries.joinToString("/") { "${it.key} :${it.value}" }
    }

    /** Chinese characters count one, other letters half. */
    private fun letters(word: String) = word.count(::chinese) + word.count { it.isLetter() && !chinese(it) } / 2

    /** The tokens with spaces between them; null if the model cannot write the word. */
    fun split(word: String): String? {
        val out = ArrayList<String>()
        val latin = StringBuilder()
        fun endLatin(): Boolean {
            if (latin.isEmpty()) return true
            val pieces = splitLatin("$START$latin") ?: return false
            out += pieces
            latin.clear()
            return true
        }
        for (c in word) {
            if (chinese(c)) {
                if (!endLatin()) return null
                val token = "$START$c"
                if (token !in ids) return null
                out += token
            } else if (c.isWhitespace()) {
                if (!endLatin()) return null
            } else if (c.isLetterOrDigit() || c == '\'') {
                latin.append(c)
            } else {
                return null
            }
        }
        return if (endLatin() && out.isNotEmpty()) out.joinToString(" ") else null
    }

    private fun splitLatin(text: String): List<String>? {
        val cost = DoubleArray(text.length + 1) { Double.MAX_VALUE }
        val from = IntArray(text.length + 1)
        cost[0] = 0.0
        for (end in 1..text.length) {
            for (start in maxOf(0, end - longest) until end) {
                if (cost[start] == Double.MAX_VALUE) continue
                val id = ids[text.substring(start, end)] ?: continue
                if (id < firstPiece) continue
                val sum = cost[start] + 2 + ln(id - firstPiece + 2.0)
                if (sum < cost[end]) {
                    cost[end] = sum
                    from[end] = start
                }
            }
        }
        if (cost[text.length] == Double.MAX_VALUE) return null
        val out = ArrayList<String>()
        var end = text.length
        while (end > 0) {
            out.add(0, text.substring(from[end], end))
            end = from[end]
        }
        return out
    }

    companion object {
        private const val START = '\u2581'  // begins every word in the tokens
        private const val PHRASE = "2.0"
        private const val LEARNED = "1.5"
        private const val MAX_LENGTH = 20
        private const val MAX_WORDS = 2000

        private fun chinese(c: Char) = c in '\u4e00'..'\u9fff'
    }
}
