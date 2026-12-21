package io.github.ccjake.morekeyboard

import android.content.Context
import android.os.Handler
import android.os.Looper
import kotlin.concurrent.thread

/** Loads the dictionaries once per process and reports the engine on the main thread. */
internal object Dictionaries {
    private val main = Handler(Looper.getMainLooper())
    private val waiters = ArrayList<(Long) -> Unit>()
    private var started = false
    private var finished = false
    private var engine = 0L

    fun load(context: Context, onReady: (Long) -> Unit) {
        val app = context.applicationContext
        synchronized(this) {
            if (finished) {
                val ready = engine
                main.post { onReady(ready) }
                return
            }
            waiters.add(onReady)
            if (started) return
            started = true
        }
        thread(name = "dictionaries") {
            val loaded = readEngine(app)
            val callbacks: List<(Long) -> Unit>
            synchronized(this) {
                engine = loaded
                finished = true
                callbacks = ArrayList(waiters)
                waiters.clear()
            }
            main.post {
                for (callback in callbacks) callback(loaded)
            }
        }
    }

    private fun readEngine(context: Context): Long {
        return try {
            val pinyin = context.assets.open("pinyin.tsv").use { it.readBytes() }
            val german = context.assets.open("german.tsv").use { it.readBytes() }
            val bigram = try {
                context.assets.open("bigram.tsv").use { it.readBytes() }
            } catch (_: Exception) {
                ByteArray(0)
            }
            val engine = Native.createEngine(pinyin, german, bigram)
            if (engine != 0L) Words.get(context).attach(engine)
            engine
        } catch (_: Exception) {
            0L
        }
    }
}
