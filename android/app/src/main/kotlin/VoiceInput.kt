package io.github.ccjake.morekeyboard

import android.annotation.SuppressLint
import android.app.ActivityManager
import android.content.Context
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import android.os.Handler
import android.os.Looper
import android.util.Log
import com.k2fsa.sherpa.onnx.FeatureConfig
import com.k2fsa.sherpa.onnx.OnlineModelConfig
import com.k2fsa.sherpa.onnx.OnlineRecognizer
import com.k2fsa.sherpa.onnx.OnlineRecognizerConfig
import com.k2fsa.sherpa.onnx.OnlineTransducerModelConfig
import java.io.File
import java.io.IOException
import java.util.concurrent.Executors
import java.util.concurrent.LinkedBlockingQueue
import kotlin.concurrent.thread

/** A loaded model. It takes a few hundred MB, so it goes again when it is not used for a while. */
internal class SpeechEngine<T : Any>(name: String, private val load: (File) -> T?, private val release: (T) -> Unit) {
    private val worker = Executors.newSingleThreadExecutor { Thread(it, name) }
    private val main = Handler(Looper.getMainLooper())
    private val unloadLater = Runnable { unload() }
    private var recognizer: T? = null  // only on the worker

    /** Runs [work] on the worker with the model; null if it cannot be loaded. */
    fun use(folder: File, work: (T?) -> Unit) {
        main.removeCallbacks(unloadLater)
        worker.execute {
            try {
                work(recognizer ?: load(folder).also { recognizer = it })
            } finally {
                main.removeCallbacks(unloadLater)
                main.postDelayed(unloadLater, KEEP_MS)
            }
        }
    }

    fun unload() {
        main.removeCallbacks(unloadLater)
        worker.execute {
            recognizer?.let(release)
            recognizer = null
        }
    }

    companion object {
        private const val KEEP_MS = 180_000L
        val live = SpeechEngine("voice", ::loadLive) { it.release() }
        val whole = SpeechEngine("voice again", WholeRecognizer::load) { it.release() }
        val marks = SpeechEngine("voice marks", Punctuator::load) { it.release() }

        fun unloadAll() {
            live.unload()
            whole.unload()
            marks.unload()
        }

        /** Null as well if the library cannot work here; some of what goes wrong in it would end the process. */
        fun <T> guarded(model: VoiceModel, folder: File, load: () -> T): T? = try {
            if (model.files.keys.any { !File(folder, it).isFile } || !processorsReadable()) {
                Log.w("Voice", "model not loaded: files or processors missing")
                null
            } else {
                load()
            }
        } catch (e: Exception) {
            Log.w("Voice", "model not loaded", e)
            null
        } catch (e: LinkageError) {  // no library for this processor
            Log.w("Voice", "model not loaded", e)
            null
        }

        /**
         * The library reads the processors when it is loaded. It crashes on one that /proc/cpuinfo leaves out,
         * as it does with those switched off, while the system still describes its second level cache.
         */
        fun processorsReadable(
            cpuinfo: File = File("/proc/cpuinfo"),
            system: File = File("/sys/devices/system/cpu"),
        ): Boolean {
            val listed = try {
                cpuinfo.readLines().filter { it.startsWith("processor") }
                    .mapNotNull { it.substringAfter(':', "").trim().toIntOrNull() }.toSet()
            } catch (e: IOException) {
                return true  // the library stops reading then as well
            }
            return generateSequence(0) { it + 1 }.takeWhile { File(system, "cpu$it").isDirectory }
                .all { it in listed || !File(system, "cpu$it/cache/index2/size").exists() }
        }

        private fun loadLive(folder: File) = guarded(VoiceModel.LIVE, folder) {
            val files = VoiceModel.LIVE
            val model = OnlineModelConfig().apply {
                transducer = OnlineTransducerModelConfig().apply {
                    encoder = File(folder, files.encoder).path
                    decoder = File(folder, files.decoder).path
                    joiner = File(folder, files.joiner).path
                }
                tokens = File(folder, VoiceModel.TOKENS).path
                numThreads = 2
                modelType = "zipformer2"
            }
            OnlineRecognizer(
                null,
                OnlineRecognizerConfig().apply {
                    featConfig = FeatureConfig(VoiceInput.RATE, 80, 0f)
                    modelConfig = model
                    enableEndpoint = false
                    decodingMethod = "greedy_search"
                },
            )
        }
    }
}

/**
 * Speech to text while the user speaks, on this device. Neither the sound nor the text is stored or
 * logged. Use it on the main thread; the listener is called there too.
 */
internal class VoiceInput(private val context: Context, private val listener: Listener) {
    interface Listener {
        /** All that is recognised so far; [done] with the last one. */
        fun onVoiceText(text: String, done: Boolean)
        fun onVoiceReady()
        fun onVoiceFailed(microphone: Boolean)
    }

    /** 16 kHz, one channel. */
    interface Samples {
        /** Waits for the next samples; less than 1 if there are no more. */
        fun read(into: ShortArray): Int
        fun close()
    }

    private val main = Handler(Looper.getMainLooper())
    private var current: Session? = null

    fun start() {
        cancel()
        current = Session().also { it.begin() }
    }

    /** The user is done: the rest is recognised, then comes the last text. */
    fun stop() {
        current?.stopping = true
    }

    /** Nothing more is reported. */
    fun cancel() {
        current?.let {
            it.cancelled = true
            it.stopping = true
        }
        current = null
    }

    private inner class Session {
        @Volatile var stopping = false
        @Volatile var cancelled = false
        private val queue = LinkedBlockingQueue<FloatArray>()  // an empty one is the end
        private val all = ArrayList<FloatArray>()  // only on the worker, for the second time
        @Volatile private var microphoneFailed = false

        fun begin() {
            // Recording starts at once, also while the model is still loading.
            thread(name = "voice recording") { record() }
            SpeechEngine.live.use(VoiceModel.LIVE.folder(context)) { recognise(it) }
            // Loads while the user speaks.
            if (hearsAgain()) SpeechEngine.whole.use(VoiceModel.WHOLE.folder(context)) {}
            if (addsMarks()) SpeechEngine.marks.use(VoiceModel.MARKS.folder(context)) {}
        }

        private fun record() {
            try {
                val samples = microphone()
                if (samples == null) {
                    microphoneFailed = true
                    return
                }
                try {
                    val buffer = ShortArray(RATE / 10)
                    var after = AFTER_READS  // the finger is often faster than the last syllable
                    while (!cancelled && (!stopping || after-- > 0)) {
                        val n = samples.read(buffer)
                        if (n < 0) microphoneFailed = true
                        if (n <= 0) break
                        queue.put(FloatArray(n) { buffer[it] / 32768f })
                    }
                } finally {
                    samples.close()
                }
            } catch (e: Exception) {
                Log.w("Voice", "recording failed", e)
                microphoneFailed = true
            } finally {
                queue.put(FloatArray(0))
            }
        }

        /** Two models at once are too much for a phone that is short of memory. */
        private fun hearsAgain(): Boolean {
            if (!VoiceModel.WHOLE.installed(context)) return false
            val memory = memory(context)
            return !memory.lowMemory && canHearAgain(context)
        }

        private fun addsMarks() = VoiceModel.MARKS.installed(context) && !memory(context).lowMemory

        /** [text] is all that was said; only marks may be missing. */
        private fun finish(text: String) {
            if (text.isBlank() || !addsMarks()) {
                report { listener.onVoiceText(text, done = true) }
                return
            }
            SpeechEngine.marks.use(VoiceModel.MARKS.folder(context)) { punctuator ->
                if (cancelled) return@use
                val marked = punctuator?.add(text) ?: text
                report { listener.onVoiceText(marked, done = true) }
            }
        }

        /** The whole recording again, with the better model and the words of the user. */
        private fun hearAgain(first: String) {
            val samples = FloatArray(all.sumOf { it.size })
            var at = 0
            for (part in all) {
                part.copyInto(samples, at)
                at += part.size
            }
            SpeechEngine.whole.use(VoiceModel.WHOLE.folder(context)) { recognizer ->
                if (cancelled) return@use
                val store = Words.get(context)
                val text = recognizer?.recognise(samples, store.phrases().map { it.text }, store.liveTexts()) { cancelled }
                finish(if (text.isNullOrBlank()) first else text)
            }
        }

        private fun recognise(recognizer: OnlineRecognizer?) {
            if (cancelled) return
            if (recognizer == null) {
                stopping = true
                report { listener.onVoiceFailed(microphone = false) }
                return
            }
            report { if (!stopping) listener.onVoiceReady() }
            val stream = recognizer.createStream("")
            var shown = ""
            try {
                while (!cancelled) {
                    val samples = queue.take()
                    val end = samples.isEmpty()
                    if (end) {
                        stream.acceptWaveform(FloatArray(RATE * TAIL_MS / 1000), RATE)
                        stream.inputFinished()
                    } else {
                        stream.acceptWaveform(samples, RATE)
                        all.add(samples)
                    }
                    while (!cancelled && recognizer.isReady(stream)) recognizer.decode(stream)
                    val text = recognizer.getResult(stream).text
                    if (end) {
                        if (microphoneFailed && text.isBlank()) {
                            report { listener.onVoiceFailed(microphone = true) }
                        } else {
                            report { listener.onVoiceText(text, done = false) }
                            if (text.isNotBlank() && hearsAgain()) hearAgain(text) else finish(text)
                        }
                        break
                    }
                    if (text != shown) {
                        shown = text
                        report { listener.onVoiceText(text, done = false) }
                    }
                }
            } finally {
                stream.release()
            }
        }

        private fun report(what: () -> Unit) {
            main.post { if (!cancelled) what() }
        }
    }

    companion object {
        const val RATE = 16000
        private const val AFTER_READS = 2  // of 100 ms
        private const val TAIL_MS = 1000  // silence, so that the last words come out of the model

        private const val LEAST_MEMORY = 5_300_000_000L  // sold as 6 GB

        private fun memory(context: Context) = ActivityManager.MemoryInfo().also {
            context.getSystemService(ActivityManager::class.java).getMemoryInfo(it)
        }

        /** Whether this phone can hold the second model as well. */
        fun canHearAgain(context: Context) = memory(context).totalMem >= LEAST_MEMORY

        /** Tests replace the microphone. Null if it cannot be used. */
        var microphone: () -> Samples? = ::openMicrophone

        @SuppressLint("MissingPermission")  // checked before every start; without it the state is not initialised
        fun openMicrophone(): Samples? {
            val least = AudioRecord.getMinBufferSize(RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT)
            if (least <= 0) return null
            val record = AudioRecord(
                MediaRecorder.AudioSource.VOICE_RECOGNITION,
                RATE,
                AudioFormat.CHANNEL_IN_MONO,
                AudioFormat.ENCODING_PCM_16BIT,
                maxOf(least, RATE),  // half a second
            )
            if (record.state != AudioRecord.STATE_INITIALIZED) {
                record.release()
                return null
            }
            record.startRecording()
            if (record.recordingState != AudioRecord.RECORDSTATE_RECORDING) {  // another app has it
                record.release()
                return null
            }
            return object : Samples {
                override fun read(into: ShortArray) = record.read(into, 0, into.size)
                override fun close() {
                    record.stop()
                    record.release()
                }
            }
        }

        private const val CHINESE_MARKS = "，。？！：；（）、"
        private const val ENGLISH_MARKS = ",.?!:;(),"

        /** The model puts a space after every mark. Chinese marks have none, English ones keep it. */
        fun tidy(text: String, englishPunct: Boolean): String {
            val out = StringBuilder()
            for (c in text.trim()) {
                val mark = CHINESE_MARKS.indexOf(c)
                when {
                    c == ' ' && out.isNotEmpty() && out.last() in CHINESE_MARKS -> {}
                    mark >= 0 && englishPunct -> out.append(ENGLISH_MARKS[mark])
                    else -> out.append(c)
                }
            }
            return out.toString()
        }
    }
}
