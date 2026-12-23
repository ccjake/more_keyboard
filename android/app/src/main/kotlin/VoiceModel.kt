package io.github.ccjake.morekeyboard

import android.content.Context
import android.os.Handler
import android.os.Looper
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.security.MessageDigest
import kotlin.concurrent.thread

/**
 * A version of the speech model X-ASR-zh-en (Apache-2.0), as int8 from the sherpa-onnx project. Too big for
 * the app: it is downloaded once, when the user asks for it.
 */
internal class VoiceModel private constructor(
    name: String,
    size: Long,
    sha256: String,
    private val folderName: String,
    val encoder: String,
    val decoder: String,
    val joiner: String,
    hashes: List<String>,
) {
    private val archive = Updater.Release(
        version = "",
        url = "https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/$name.tar.bz2",
        size = size,
        sha256 = sha256,
        notes = "",
    )
    val downloadMegabytes = (size / 1_000_000).toInt()

    /** The files that are needed, and their SHA-256. */
    val files = listOf(encoder, decoder, joiner, TOKENS).zip(hashes).toMap()

    sealed interface State {
        data object Missing : State
        data class Downloading(val percent: Int) : State
        data object Unpacking : State
        data object Ready : State
    }

    enum class Failure { NoSpace, Download, Cancelled }

    private var running: State? = null  // only on the main thread
    @Volatile private var cancelled = false

    private fun home(context: Context) = File(context.filesDir, "voice")
    fun folder(context: Context) = File(home(context), folderName)
    fun installed(context: Context) = folder(context).isDirectory  // it gets its name when it is complete

    fun state(context: Context): State =
        running ?: if (installed(context)) State.Ready else State.Missing

    fun cancel() {
        cancelled = true
    }

    /** Goes on if the settings are closed. */
    fun download(context: Context) {
        val app = context.applicationContext
        if (state(app) != State.Missing) return
        cancelled = false
        change(State.Downloading(0), null)
        thread(name = "voice model") {
            val home = home(app)
            val file = File(home, "$folderName.download")
            val fresh = File(home, "$folderName.new")
            File(home, "download").delete()  // of 0.18.0
            File(home, "new").deleteRecursively()
            val failure = try {
                home.mkdirs()
                file.delete()
                if (home.usableSpace < SPACE_NEEDED) {
                    Failure.NoSpace
                } else {
                    var shown = 0
                    Updater.download(archive, file) { share ->
                        if (cancelled) throw IOException("cancelled")
                        val percent = (share * 100).toInt()
                        if (percent != shown) {
                            shown = percent
                            main.post { change(State.Downloading(percent), null) }
                        }
                    }
                    main.post { change(State.Unpacking, null) }
                    fresh.deleteRecursively()
                    fresh.mkdirs()
                    file.inputStream().use { unpack(BZip2Input(it), fresh, files) { cancelled } }
                    if (cancelled) throw IOException("cancelled")
                    if (!fresh.renameTo(folder(app))) throw IOException("rename")
                    null
                }
            } catch (_: Exception) {
                if (cancelled) Failure.Cancelled else Failure.Download
            }
            file.delete()
            fresh.deleteRecursively()
            main.post { change(null, failure) }
        }
    }

    fun delete(context: Context) {
        SpeechEngine.unloadAll()
        folder(context).deleteRecursively()
        change(running, null)
    }

    private fun change(state: State?, failure: Failure?) {
        running = state
        onChange?.invoke(failure)
    }

    companion object {
        const val TOKENS = "tokens.txt"
        private const val JOINER_HASH = "aedb7fa697b2ab43f20499826fff7c997eea7d67db77be97769aeeeb726e63b3"
        private const val TOKENS_HASH = "b818a60878b9aae978cbb8ad594acbd403d76d1af2e31ef4197c84e2dbdba27c"
        private const val SPACE_NEEDED = 400_000_000L  // archive and unpacked files, and a little
        private val main = Handler(Looper.getMainLooper())

        /** Recognises 480 ms at a time, while the user speaks. */
        val LIVE = VoiceModel(
            "sherpa-onnx-x-asr-480ms-streaming-zipformer-transducer-zh-en-punct-int8-2026-06-05",
            133_895_136,
            "fa5f63d618e5a01526e275a358bb7772e403f84808a4769fba52cffd8160bf74",
            "x-asr-480ms-1",
            "encoder.int8.onnx",
            "decoder.onnx",
            "joiner.int8.onnx",
            listOf(
                "908596dcc137a73b95be908ca55e88caa1b3dbbe8027c171615f4b0609c5eb1e",
                "a1cbc9eac2d5e3fb6617a218c67ad6daaa7f4e0fd225f08b2c22ab0413c8c257",
                JOINER_HASH,
                TOKENS_HASH,
            ),
        )

        /** Hears whole sentences, and gets more of them right. */
        val WHOLE = VoiceModel(
            "sherpa-onnx-x-asr-zipformer-transducer-zh-en-punct-int8-2026-06-03",
            136_396_739,
            "5d02c36d7b44e886b7c8f0d8e051f8713acab96c264bb6ef9e718be39a6a2224",
            "x-asr-whole-1",
            "encoder-epoch-99-avg-1.int8.onnx",
            "decoder-epoch-99-avg-1.onnx",
            "joiner-epoch-99-avg-1.int8.onnx",
            listOf(
                "7f6aa62056efd8af9da13e0faa81cd3f284d2fb2e3b63de56fd2dfd3450910dc",
                "72f47405d3c1033bebccbef82f90071e7b4ba3e71b9c986f2b74244b25723aed",
                JOINER_HASH,
                TOKENS_HASH,
            ),
        )

        /** Called on the main thread after every change of a model; the failure is null if there is none. */
        var onChange: ((Failure?) -> Unit)? = null

        /** Writes the [wanted] files of a tar archive into [folder], and throws if one is missing or different. */
        fun unpack(tar: InputStream, folder: File, wanted: Map<String, String>, cancelled: () -> Boolean = { false }) {
            val missing = wanted.keys.toMutableSet()
            val header = ByteArray(512)
            val buffer = ByteArray(1 shl 16)
            while (missing.isNotEmpty()) {
                if (!readFully(tar, header) || header[0] == 0.toByte()) break
                fun field(at: Int, length: Int) =
                    String(header, at, length, Charsets.ISO_8859_1).substringBefore('\u0000').trim()
                val name = field(0, 100).substringAfterLast('/')
                val size = field(124, 12).toLongOrNull(8) ?: throw IOException("tar: size")
                val regular = header[156] == '0'.code.toByte() || header[156] == 0.toByte()
                val hash = if (regular && name in missing) wanted[name] else null
                val digest = MessageDigest.getInstance("SHA-256")
                val out = if (hash != null) File(folder, name).outputStream() else null
                out.use {
                    var left = (size + 511) / 512 * 512
                    var content = size
                    while (left > 0) {
                        if (cancelled()) throw IOException("cancelled")
                        val n = tar.read(buffer, 0, minOf(left, buffer.size.toLong()).toInt())
                        if (n < 0) throw IOException("tar: too short")
                        val own = minOf(content, n.toLong()).toInt()
                        if (out != null && own > 0) {
                            digest.update(buffer, 0, own)
                            out.write(buffer, 0, own)
                        }
                        content -= own
                        left -= n
                    }
                }
                if (hash != null) {
                    if (digest.digest().joinToString("") { "%02x".format(it) } != hash) throw IOException("hash of $name")
                    missing.remove(name)
                }
            }
            if (missing.isNotEmpty()) throw IOException("missing: $missing")
        }

        private fun readFully(input: InputStream, into: ByteArray): Boolean {
            var at = 0
            while (at < into.size) {
                val n = input.read(into, at, into.size - at)
                if (n < 0) return false
                at += n
            }
            return true
        }
    }
}
