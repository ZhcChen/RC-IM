package com.redcode.im.androidapp.data.media

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Matrix
import android.media.ExifInterface
import java.io.ByteArrayOutputStream
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** 发送前图片压缩的输出格式：带透明通道保持 PNG，其余转 JPEG。 */
enum class ImageOutputFormat(val mime: String, val extension: String) {
    Jpeg("image/jpeg", "jpg"),
    Png("image/png", "png"),
}

/** 通过文件头识别的源图片类型（不信任扩展名/声明的 MIME）。 */
enum class SourceImageKind(val mime: String?, val compressible: Boolean) {
    Jpeg("image/jpeg", true),
    Png("image/png", true),
    AnimatedPng("image/png", false),
    Gif("image/gif", false),
    WebpStatic("image/webp", true),
    WebpAnimated("image/webp", false),
    Heic("image/heic", true),
    Unknown(null, false),
}

data class ImageProbe(val width: Int, val height: Int, val exifOrientation: Int = 1)

/** [sourceWidth]/[sourceHeight] 为文件内原始像素尺寸；[outputWidth]/[outputHeight] 为应用 EXIF 方向与缩放后的最终尺寸。 */
data class TranscodeRequest(
    val sourceWidth: Int,
    val sourceHeight: Int,
    val exifOrientation: Int,
    val outputWidth: Int,
    val outputHeight: Int,
    val format: ImageOutputFormat,
    val quality: Int,
)

/** 平台编解码抽象：生产用 [AndroidImageCodec]，单测用 JVM ImageIO 实现。 */
interface ImageCodec {
    fun probe(bytes: ByteArray): ImageProbe?

    /** 采样解码 -> 应用 EXIF 方向 -> 缩放到 request 的输出尺寸 -> 编码。失败返回 null。 */
    fun transcode(bytes: ByteArray, request: TranscodeRequest): ByteArray?
}

class ImageCompressionResult(
    val bytes: ByteArray,
    val fileName: String,
    val mime: String?,
    val width: Int?,
    val height: Int?,
    /** true 表示 bytes/mime/fileName 已被压缩结果替换。 */
    val compressed: Boolean,
)

/**
 * Telegram 思路的发送前压缩：长边 <= [maxEdge]（不放大）、JPEG 质量 [quality]、EXIF 方向烘焙进像素。
 * GIF / 动图 WebP / APNG / 未知格式原样返回；任何失败或压缩后不更小都回退原图。
 */
class ImageCompressor(
    private val codec: ImageCodec,
    private val maxEdge: Int = DEFAULT_MAX_EDGE,
    private val quality: Int = DEFAULT_JPEG_QUALITY,
) {
    fun compress(bytes: ByteArray, fileName: String, declaredMime: String?): ImageCompressionResult {
        val kind = detectImageKind(bytes)
        val originalMime = kind.mime ?: declaredMime
        val passthrough = ImageCompressionResult(bytes, fileName, originalMime, null, null, false)
        if (!kind.compressible || bytes.isEmpty()) return passthrough
        return try {
            val probe = codec.probe(bytes)?.takeIf { it.width > 0 && it.height > 0 } ?: return passthrough
            val swapped = probe.exifOrientation in 5..8
            val orientedWidth = if (swapped) probe.height else probe.width
            val orientedHeight = if (swapped) probe.width else probe.height
            val (targetWidth, targetHeight) = scaledSize(orientedWidth, orientedHeight, maxEdge)
            val format = if (hasAlphaChannel(bytes, kind)) ImageOutputFormat.Png else ImageOutputFormat.Jpeg
            val output =
                codec.transcode(
                    bytes,
                    TranscodeRequest(probe.width, probe.height, probe.exifOrientation, targetWidth, targetHeight, format, quality),
                )
            if (output == null || output.isEmpty() || output.size >= bytes.size) {
                return ImageCompressionResult(bytes, fileName, originalMime, orientedWidth, orientedHeight, false)
            }
            ImageCompressionResult(output, renameWithExtension(fileName, format.extension), format.mime, targetWidth, targetHeight, true)
        } catch (_: Exception) {
            passthrough
        } catch (_: OutOfMemoryError) {
            passthrough
        }
    }

    companion object {
        const val DEFAULT_MAX_EDGE = 1600
        const val DEFAULT_JPEG_QUALITY = 82
    }
}

/** 压缩后的宽高：长边不超过 [maxEdge]，保持宽高比，不放大。 */
internal fun scaledSize(width: Int, height: Int, maxEdge: Int): Pair<Int, Int> {
    val longEdge = maxOf(width, height)
    if (longEdge <= maxEdge) return width to height
    val ratio = maxEdge.toDouble() / longEdge
    return maxOf(1, Math.round(width * ratio).toInt()) to maxOf(1, Math.round(height * ratio).toInt())
}

/** 采样解码步长：2 的幂，保证采样后的长边仍不小于目标长边。 */
internal fun sampleSizeFor(sourceLongEdge: Int, targetLongEdge: Int): Int {
    var sample = 1
    val target = maxOf(1, targetLongEdge)
    while (sourceLongEdge / (sample * 2) >= target && sample < (1 shl 16)) sample *= 2
    return sample
}

internal fun renameWithExtension(fileName: String, extension: String): String {
    val dot = fileName.lastIndexOf('.')
    val base = if (dot > 0) fileName.substring(0, dot) else fileName
    return "$base.$extension"
}

private fun ByteArray.startsWithAscii(offset: Int, text: String): Boolean {
    if (size < offset + text.length) return false
    return text.indices.all { this[offset + it] == text[it].code.toByte() }
}

private fun ByteArray.containsAscii(text: String, limit: Int = 4096): Boolean {
    val end = minOf(size, limit) - text.length
    for (i in 0..end) if (startsWithAscii(i, text)) return true
    return false
}

internal fun detectImageKind(bytes: ByteArray): SourceImageKind {
    if (bytes.size < 12) return SourceImageKind.Unknown
    fun b(i: Int) = bytes[i].toInt() and 0xFF
    return when {
        b(0) == 0xFF && b(1) == 0xD8 && b(2) == 0xFF -> SourceImageKind.Jpeg
        b(0) == 0x89 && bytes.startsWithAscii(1, "PNG") ->
            if (bytes.containsAscii("acTL")) SourceImageKind.AnimatedPng else SourceImageKind.Png
        bytes.startsWithAscii(0, "GIF8") -> SourceImageKind.Gif
        bytes.startsWithAscii(0, "RIFF") && bytes.startsWithAscii(8, "WEBP") -> {
            val animated = bytes.startsWithAscii(12, "VP8X") && bytes.size > 20 && (b(20) and 0x02) != 0
            if (animated || bytes.containsAscii("ANIM", 128)) SourceImageKind.WebpAnimated else SourceImageKind.WebpStatic
        }
        bytes.startsWithAscii(4, "ftyp") &&
            listOf("heic", "heix", "heim", "heis", "hevc", "hevx", "mif1", "msf1").any { bytes.startsWithAscii(8, it) } -> SourceImageKind.Heic
        else -> SourceImageKind.Unknown
    }
}

/** 是否带透明通道（保守判断：PNG 颜色类型/tRNS、WebP alpha 标志）。带透明则输出 PNG，避免透明区域被涂黑。 */
internal fun hasAlphaChannel(bytes: ByteArray, kind: SourceImageKind): Boolean =
    when (kind) {
        SourceImageKind.Png, SourceImageKind.AnimatedPng -> {
            val colorType = if (bytes.size > 25) bytes[25].toInt() and 0xFF else 2
            colorType == 4 || colorType == 6 || bytes.containsAscii("tRNS")
        }
        SourceImageKind.WebpStatic ->
            when {
                bytes.startsWithAscii(12, "VP8X") && bytes.size > 20 -> (bytes[20].toInt() and 0x10) != 0
                bytes.startsWithAscii(12, "VP8L") && bytes.size > 24 -> {
                    val bits = (bytes[21].toInt() and 0xFF) or ((bytes[22].toInt() and 0xFF) shl 8) or
                        ((bytes[23].toInt() and 0xFF) shl 16) or ((bytes[24].toInt() and 0xFF) shl 24)
                    ((bits ushr 28) and 1) == 1
                }
                else -> false
            }
        else -> false
    }

/** 人类可读的文件大小（Locale 无关）。 */
fun formatFileSize(bytes: Long): String =
    when {
        bytes >= 1024L * 1024L * 1024L -> String.format(java.util.Locale.ROOT, "%.1f GB", bytes / (1024.0 * 1024.0 * 1024.0))
        bytes >= 1024L * 1024L -> String.format(java.util.Locale.ROOT, "%.1f MB", bytes / (1024.0 * 1024.0))
        bytes >= 1024L -> String.format(java.util.Locale.ROOT, "%.0f KB", bytes / 1024.0)
        else -> "$bytes B"
    }

/** 在后台线程压缩；[original] 为 true 时（原图发送）原样返回。 */
suspend fun prepareImageForSend(
    bytes: ByteArray,
    fileName: String,
    declaredMime: String?,
    original: Boolean,
    compressor: ImageCompressor = ImageCompressor(AndroidImageCodec),
): ImageCompressionResult {
    if (original) return ImageCompressionResult(bytes, fileName, declaredMime ?: detectImageKind(bytes).mime, null, null, false)
    return withContext(Dispatchers.Default) { compressor.compress(bytes, fileName, declaredMime) }
}

object AndroidImageCodec : ImageCodec {
    override fun probe(bytes: ByteArray): ImageProbe? {
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
        if (bounds.outWidth <= 0 || bounds.outHeight <= 0) return null
        val orientation =
            runCatching {
                bytes.inputStream().use { ExifInterface(it).getAttributeInt(ExifInterface.TAG_ORIENTATION, ExifInterface.ORIENTATION_NORMAL) }
            }.getOrDefault(ExifInterface.ORIENTATION_NORMAL)
        return ImageProbe(bounds.outWidth, bounds.outHeight, orientation)
    }

    override fun transcode(bytes: ByteArray, request: TranscodeRequest): ByteArray? {
        val swapped = request.exifOrientation in 5..8
        val rawTargetWidth = if (swapped) request.outputHeight else request.outputWidth
        val rawTargetHeight = if (swapped) request.outputWidth else request.outputHeight
        val options =
            BitmapFactory.Options().apply {
                inSampleSize = sampleSizeFor(maxOf(request.sourceWidth, request.sourceHeight), maxOf(rawTargetWidth, rawTargetHeight))
            }
        val decoded = BitmapFactory.decodeByteArray(bytes, 0, bytes.size, options) ?: return null
        var transformed: Bitmap = decoded
        try {
            val matrix = orientationMatrix(request.exifOrientation)
            matrix.preScale(rawTargetWidth.toFloat() / decoded.width, rawTargetHeight.toFloat() / decoded.height)
            if (!matrix.isIdentity) {
                transformed = Bitmap.createBitmap(decoded, 0, 0, decoded.width, decoded.height, matrix, true)
            }
            val format = if (request.format == ImageOutputFormat.Png) Bitmap.CompressFormat.PNG else Bitmap.CompressFormat.JPEG
            val out = ByteArrayOutputStream(maxOf(32 * 1024, bytes.size / 4))
            if (!transformed.compress(format, request.quality, out)) return null
            return out.toByteArray()
        } finally {
            if (transformed !== decoded) transformed.recycle()
            decoded.recycle()
        }
    }

    private fun orientationMatrix(orientation: Int): Matrix =
        Matrix().apply {
            when (orientation) {
                ExifInterface.ORIENTATION_FLIP_HORIZONTAL -> setScale(-1f, 1f)
                ExifInterface.ORIENTATION_ROTATE_180 -> setRotate(180f)
                ExifInterface.ORIENTATION_FLIP_VERTICAL -> setScale(1f, -1f)
                ExifInterface.ORIENTATION_TRANSPOSE -> { setRotate(90f); postScale(-1f, 1f) }
                ExifInterface.ORIENTATION_ROTATE_90 -> setRotate(90f)
                ExifInterface.ORIENTATION_TRANSVERSE -> { setRotate(270f); postScale(-1f, 1f) }
                ExifInterface.ORIENTATION_ROTATE_270 -> setRotate(270f)
            }
        }
}
