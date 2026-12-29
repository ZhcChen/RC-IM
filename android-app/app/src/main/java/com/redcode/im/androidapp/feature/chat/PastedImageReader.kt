package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import java.io.ByteArrayOutputStream
import java.io.InputStream
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive

internal class PastedImageEmptyException : Exception()
internal class PastedImageTooLargeException : Exception()

/** 相册 / 分享选取的图片整份读入内存（随后压缩或直接上传）时的硬上限，提供方不给大小时防止 OOM。 */
internal const val PICKED_IMAGE_MAX_READ_BYTES = 64L * 1024 * 1024

/** 图片读取上限：不压缩时还受服务端单图上限约束；始终不超过 [PICKED_IMAGE_MAX_READ_BYTES]。 */
internal fun pickedImageReadLimit(
    policyMaxBytes: Long?,
    willCompress: Boolean,
): Long =
    if (!willCompress && policyMaxBytes != null && policyMaxBytes > 0) {
        minOf(policyMaxBytes, PICKED_IMAGE_MAX_READ_BYTES)
    } else {
        PICKED_IMAGE_MAX_READ_BYTES
    }

internal fun <T : Any> pastedImageUriCandidates(items: Iterable<Pair<T?, Boolean>>): List<T> =
    items.mapNotNull { (uri, hasText) -> uri?.takeUnless { hasText } }

internal fun pastedImageMime(bytes: ByteArray): String? {
    fun starts(vararg prefix: Int): Boolean =
        bytes.size >= prefix.size && prefix.indices.all { (bytes[it].toInt() and 0xff) == prefix[it] }
    fun ascii(offset: Int, text: String): Boolean =
        bytes.size >= offset + text.length && text.indices.all { bytes[offset + it].toInt() == text[it].code }

    return when {
        starts(0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a) -> "image/png"
        starts(0xff, 0xd8, 0xff) -> "image/jpeg"
        ascii(0, "GIF87a") || ascii(0, "GIF89a") -> "image/gif"
        ascii(0, "RIFF") && ascii(8, "WEBP") -> "image/webp"
        ascii(4, "ftyp") && listOf("heic", "heix", "mif1", "msf1").any { ascii(8, it) } -> "image/heic"
        else -> null
    }
}

internal suspend fun readPastedImage(input: InputStream, maxBytes: Long): ByteArray {
    require(maxBytes > 0 && maxBytes <= Int.MAX_VALUE)
    val output = ByteArrayOutputStream()
    val buffer = ByteArray(8192)
    var total = 0L
    while (true) {
        currentCoroutineContext().ensureActive()
        val read = input.read(buffer, 0, minOf(buffer.size.toLong(), maxBytes - total + 1).toInt())
        if (read < 0) break
        if (read == 0) throw java.io.IOException(AppText.string(R.string.g1_input_stream_stalled))
        total += read
        if (total > maxBytes) throw PastedImageTooLargeException()
        output.write(buffer, 0, read)
    }
    if (total == 0L) throw PastedImageEmptyException()
    return output.toByteArray()
}
