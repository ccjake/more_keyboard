package io.github.ccjake.morekeyboard

import android.content.ClipData
import android.content.ClipDescription
import android.content.ContentProvider
import android.content.ContentResolver
import android.content.ContentValues
import android.content.Context
import android.database.Cursor
import android.database.MatrixCursor
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.ImageDecoder
import android.net.Uri
import android.os.Build
import android.os.ParcelFileDescriptor
import android.provider.OpenableColumns
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.FileNotFoundException
import java.nio.ByteBuffer
import java.util.UUID

/** Images between the Android clipboard, which holds addresses, and the PNG or JPEG that is sent. */
internal object ClipImages {
    const val MAX_BYTES = 10 * 1024 * 1024  // kMaxImage in mk/image_transfer.h
    private const val MAX_SOURCE = 64 * 1024 * 1024
    private const val MAX_PIXELS = 16_000_000L  // of an image that must be converted
    private const val KEEP = 2

    private fun authority(context: Context) = context.packageName + ".clip"

    private fun folder(context: Context) = File(context.cacheDir, "clip_images")

    fun isOwn(context: Context, uri: Uri): Boolean = uri.authority == authority(context)

    /** What its app says. Slow: not on the main thread. */
    fun isImage(resolver: ContentResolver, uri: Uri): Boolean = try {
        resolver.getType(uri)?.startsWith("image/") == true
    } catch (_: Exception) {
        false
    }

    /** The copied image, or null. Slow: not on the main thread. */
    fun read(resolver: ContentResolver, uri: Uri): ByteArray? {
        if (uri.scheme != ContentResolver.SCHEME_CONTENT) return null
        return try {
            val data = resolver.openInputStream(uri)?.use { input ->
                val out = ByteArrayOutputStream()
                val buffer = ByteArray(64 * 1024)
                while (true) {
                    val n = input.read(buffer)
                    if (n < 0) break
                    if (out.size() + n > MAX_SOURCE) return null
                    out.write(buffer, 0, n)
                }
                out.toByteArray()
            } ?: return null
            if (type(data) != null && data.size <= MAX_BYTES) data else convert(data)
        } catch (_: Exception) {
            null
        } catch (_: OutOfMemoryError) {
            null
        }
    }

    /** image/png or image/jpeg by the first bytes, else null. */
    fun type(data: ByteArray): String? {
        fun starts(vararg head: Int) = data.size >= head.size && head.indices.all { data[it] == head[it].toByte() }
        return when {
            starts(0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A) -> "image/png"
            starts(0xFF, 0xD8, 0xFF) -> "image/jpeg"
            else -> null
        }
    }

    /** Other formats, and images that are too long. */
    private fun convert(data: ByteArray): ByteArray? {
        val bitmap = decode(data) ?: return null
        try {
            fun encode(format: Bitmap.CompressFormat, quality: Int): ByteArray? {
                val out = ByteArrayOutputStream()
                return if (bitmap.compress(format, quality, out) && out.size() <= MAX_BYTES) out.toByteArray() else null
            }
            // A JPEG has no transparency; without it the PNG would only be longer.
            return (if (bitmap.hasAlpha()) encode(Bitmap.CompressFormat.PNG, 100) else null)
                ?: encode(Bitmap.CompressFormat.JPEG, 90)
        } finally {
            bitmap.recycle()
        }
    }

    private fun sample(width: Int, height: Int): Int {
        var sample = 1
        while (width.toLong() * height / (sample.toLong() * sample) > MAX_PIXELS) sample *= 2
        return sample
    }

    private fun decode(data: ByteArray): Bitmap? {
        if (Build.VERSION.SDK_INT >= 28) {  // turns photos as their EXIF data says
            return ImageDecoder.decodeBitmap(ImageDecoder.createSource(ByteBuffer.wrap(data))) { decoder, info, _ ->
                decoder.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
                decoder.setTargetSampleSize(sample(info.size.width, info.size.height))
            }
        }
        val options = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(data, 0, data.size, options)
        if (options.outWidth <= 0 || options.outHeight <= 0) return null
        options.inJustDecodeBounds = false
        options.inSampleSize = sample(options.outWidth, options.outHeight)
        return BitmapFactory.decodeByteArray(data, 0, data.size, options)
    }

    /** Keeps the image in a file and returns the clip that leads to it. Not on the main thread. */
    fun store(context: Context, data: ByteArray): ClipData? {
        val type = type(data) ?: return null
        return try {
            val folder = folder(context)
            folder.mkdirs()
            val name = UUID.randomUUID().toString() + if (type == "image/png") ".png" else ".jpg"
            File(folder, name).writeBytes(data)
            // An app may still be reading the one before.
            folder.listFiles()?.filter { it.name != name }?.sortedByDescending { it.lastModified() }?.drop(KEEP - 1)
                ?.forEach { it.delete() }
            val uri = Uri.Builder().scheme(ContentResolver.SCHEME_CONTENT).authority(authority(context)).appendPath(name).build()
            ClipData(ClipDescription("more_keyboard", arrayOf(type)), ClipData.Item(uri))
        } catch (_: Exception) {
            null
        }
    }

    fun file(context: Context, uri: Uri): File? {
        val name = uri.pathSegments.singleOrNull() ?: return null
        if (!name.matches(Regex("[0-9a-f-]{36}\\.(png|jpg)"))) return null
        return File(folder(context), name).takeIf { it.isFile }
    }
}

/** Gives the image on the clipboard to the app that pastes it. The system grants access to that address only. */
class ClipImageProvider : ContentProvider() {
    override fun onCreate(): Boolean = true

    override fun getType(uri: Uri): String? = when (uri.lastPathSegment?.substringAfterLast('.')) {
        "png" -> "image/png"
        "jpg" -> "image/jpeg"
        else -> null
    }

    override fun openFile(uri: Uri, mode: String): ParcelFileDescriptor {
        if (mode != "r") throw SecurityException("read only")
        val file = context?.let { ClipImages.file(it, uri) } ?: throw FileNotFoundException(uri.toString())
        return ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY)
    }

    override fun query(
        uri: Uri,
        projection: Array<out String>?,
        selection: String?,
        selectionArgs: Array<out String>?,
        sortOrder: String?,
    ): Cursor? {
        val file = context?.let { ClipImages.file(it, uri) } ?: return null
        val columns = (projection ?: arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE))
            .filter { it == OpenableColumns.DISPLAY_NAME || it == OpenableColumns.SIZE }
        return MatrixCursor(columns.toTypedArray(), 1).apply {
            addRow(columns.map { if (it == OpenableColumns.SIZE) file.length() else file.name })
        }
    }

    override fun insert(uri: Uri, values: ContentValues?): Uri? = null
    override fun update(uri: Uri, values: ContentValues?, selection: String?, selectionArgs: Array<out String>?): Int = 0
    override fun delete(uri: Uri, selection: String?, selectionArgs: Array<out String>?): Int = 0
}
