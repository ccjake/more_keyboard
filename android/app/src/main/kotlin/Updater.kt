package io.github.ccjake.morekeyboard

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageInstaller
import android.os.Build
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import org.json.JSONObject

/**
 * Asks GitHub for the latest release, only when the user taps the version. The APK is taken only
 * from this project's releases, and only if its size and SHA-256 match what GitHub gives.
 */
object Updater {
    const val LATEST = "https://api.github.com/repos/ccjake/multi_keyboard/releases/latest"
    // GitHub answers with the repository's current name; more_keyboard is its earlier one.
    private val DOWNLOAD_PREFIXES = listOf("multi_keyboard", "more_keyboard")
        .map { "https://github.com/ccjake/$it/releases/download/" }

    data class Release(val version: String, val url: String, val size: Long, val sha256: String, val notes: String)

    /** Parses the answer of [LATEST]; null if it has no Android package. */
    fun parse(json: String): Release? {
        val root = JSONObject(json)
        val version = root.optString("tag_name").removePrefix("v")
        if (version.isEmpty()) return null
        val assets = root.optJSONArray("assets") ?: return null
        for (i in 0 until assets.length()) {
            val asset = assets.getJSONObject(i)
            val name = asset.optString("name")
            if (name != "more_keyboard-android-$version.apk") continue
            val url = asset.optString("browser_download_url")
            if (DOWNLOAD_PREFIXES.none { url.startsWith(it) }) return null
            val digest = asset.optString("digest")
            if (!digest.startsWith("sha256:")) return null
            val size = asset.optLong("size", -1)
            if (size <= 0) return null
            return Release(version, url, size, digest.removePrefix("sha256:").lowercase(), root.optString("body"))
        }
        return null
    }

    /** True if [latest] is a later version than [current]; a version that is not numbers counts as oldest. */
    fun isNewer(latest: String, current: String): Boolean {
        fun parts(v: String): List<Int>? {
            val pieces = v.removePrefix("v").split('.')
            if (pieces.isEmpty() || pieces.any { it.toIntOrNull() == null }) return null
            return pieces.map { it.toInt() }
        }
        val a = parts(latest) ?: return false
        val b = parts(current) ?: return true
        for (i in 0 until maxOf(a.size, b.size)) {
            val x = a.getOrElse(i) { 0 }
            val y = b.getOrElse(i) { 0 }
            if (x != y) return x > y
        }
        return false
    }

    /** Blocking: call from a background thread. */
    fun fetchLatest(): Release? {
        val connection = URL(LATEST).openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = 10000
            connection.readTimeout = 15000
            connection.setRequestProperty("Accept", "application/vnd.github+json")
            connection.setRequestProperty("User-Agent", "more_keyboard")
            if (connection.responseCode != 200) throw java.io.IOException("HTTP ${connection.responseCode}")
            val text = connection.inputStream.bufferedReader().use { it.readText() }
            return parse(text)
        } finally {
            connection.disconnect()
        }
    }

    /**
     * Blocking: downloads into [target], reporting the share done (0..1); deletes it and throws if
     * its size or hash differ.
     */
    fun download(release: Release, target: File, progress: (Float) -> Unit) {
        target.parentFile?.mkdirs()
        var url = URL(release.url)
        var connection: HttpURLConnection
        var redirects = 0
        while (true) {
            connection = url.openConnection() as HttpURLConnection
            connection.instanceFollowRedirects = false
            connection.connectTimeout = 10000
            connection.readTimeout = 30000
            connection.setRequestProperty("User-Agent", "more_keyboard")
            val code = connection.responseCode
            if (code in 300..399 && redirects < 5) {
                val next = connection.getHeaderField("Location") ?: throw java.io.IOException("HTTP $code")
                connection.disconnect()
                url = URL(url, next)
                if (url.protocol != "https") throw java.io.IOException("not https")
                redirects++
                continue
            }
            if (code != 200) throw java.io.IOException("HTTP $code")
            break
        }
        val digest = MessageDigest.getInstance("SHA-256")
        var done = 0L
        try {
            connection.inputStream.use { input ->
                target.outputStream().use { output ->
                    val buffer = ByteArray(64 * 1024)
                    while (true) {
                        val n = input.read(buffer)
                        if (n < 0) break
                        done += n
                        if (done > release.size) throw java.io.IOException("too big")
                        digest.update(buffer, 0, n)
                        output.write(buffer, 0, n)
                        progress(done.toFloat() / release.size)
                    }
                }
            }
        } finally {
            connection.disconnect()
        }
        val hash = digest.digest().joinToString("") { "%02x".format(it) }
        if (done != release.size || hash != release.sha256) {
            target.delete()
            throw java.io.IOException("hash")
        }
    }

    private const val ACTION_INSTALLED = "io.github.ccjake.morekeyboard.UPDATE_STATUS"

    /** Hands the checked APK to the system installer, which asks the user to confirm. */
    fun install(context: Context, apk: File, failed: (String) -> Unit) {
        val app = context.applicationContext
        val installer = app.packageManager.packageInstaller
        val params = PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL)
        params.setAppPackageName(app.packageName)
        val id = installer.createSession(params)
        installer.openSession(id).use { session ->
            session.openWrite("update.apk", 0, apk.length()).use { out ->
                apk.inputStream().use { it.copyTo(out) }
                session.fsync(out)
            }
            val receiver = object : BroadcastReceiver() {
                override fun onReceive(c: Context, intent: Intent) {
                    when (intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE)) {
                        PackageInstaller.STATUS_PENDING_USER_ACTION -> {
                            @Suppress("DEPRECATION")
                            val confirm = intent.getParcelableExtra<Intent>(Intent.EXTRA_INTENT) ?: return
                            confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                            c.startActivity(confirm)
                        }
                        PackageInstaller.STATUS_SUCCESS -> app.unregisterReceiver(this)
                        else -> {
                            app.unregisterReceiver(this)
                            failed(intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE) ?: "")
                        }
                    }
                }
            }
            val filter = IntentFilter(ACTION_INSTALLED)
            // The flags argument exists since API 26; older systems ignore the value.
            app.registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED)
            val intent = Intent(ACTION_INSTALLED).setPackage(app.packageName)
            val flags = PendingIntent.FLAG_UPDATE_CURRENT or
                (if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0)
            session.commit(PendingIntent.getBroadcast(app, id, intent, flags).intentSender)
        }
    }
}
