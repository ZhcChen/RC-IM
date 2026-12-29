package com.redcode.im.androidapp.feature.discover

import android.graphics.Bitmap
import android.os.Build
import com.google.zxing.BarcodeFormat
import com.google.zxing.BinaryBitmap
import com.google.zxing.EncodeHintType
import com.google.zxing.RGBLuminanceSource
import com.google.zxing.PlanarYUVLuminanceSource
import com.google.zxing.common.HybridBinarizer
import com.google.zxing.qrcode.QRCodeReader
import com.google.zxing.qrcode.QRCodeWriter
import java.util.UUID

sealed interface QrPayload {
    /** 旧版固定内容 `redcode-im://user/{uuid}`（019 FR-023 过渡期，取名片时带 `source=qr`）。 */
    data class User(val userId: String) : QrPayload

    /** 019 FR-023：可重置令牌 `redcode-im://u/{token}` 或 `https://www.imchatly.com/u/{token}`。 */
    data class UserToken(val token: String) : QrPayload

    data class LoginSession(val qrId: String) : QrPayload

    /** 群邀请链接 `https://www.imchatly.com/g/<code>`（011 FR-027），进入应用内加群页。 */
    data class GroupInvite(val code: String) : QrPayload

    data object Invalid : QrPayload
}

object QrCodeDecoder {
    fun decode(bitmap: Bitmap): String? {
        if (bitmap.width <= 0 || bitmap.height <= 0) return null
        val copied =
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O &&
                bitmap.config == Bitmap.Config.HARDWARE
            ) {
                bitmap.copy(Bitmap.Config.ARGB_8888, false)
            } else {
                null
            }
        val readable = copied ?: bitmap
        return try {
            val pixels = IntArray(readable.width * readable.height)
            readable.getPixels(pixels, 0, readable.width, 0, 0, readable.width, readable.height)
            val source = RGBLuminanceSource(readable.width, readable.height, pixels)
            runCatching {
                QRCodeReader()
                    .decode(BinaryBitmap(HybridBinarizer(source)))
                    .text
            }.getOrNull()
        } finally {
            if (copied != null && !copied.isRecycled) copied.recycle()
        }
    }

    fun decodeLuminance(
        luminance: ByteArray,
        width: Int,
        height: Int,
        rotationDegrees: Int,
    ): String? {
        if (width <= 0 || height <= 0 || luminance.size < width * height) return null
        val normalizedRotation = ((rotationDegrees % 360) + 360) % 360
        val (rotated, rotatedWidth, rotatedHeight) =
            when (normalizedRotation) {
                90 -> Triple(rotateClockwise(luminance, width, height), height, width)
                180 -> Triple(rotateClockwise(rotateClockwise(luminance, width, height), height, width), width, height)
                270 -> Triple(rotateCounterClockwise(luminance, width, height), height, width)
                else -> Triple(luminance, width, height)
            }
        val source = PlanarYUVLuminanceSource(rotated, rotatedWidth, rotatedHeight, 0, 0, rotatedWidth, rotatedHeight, false)
        return runCatching {
            QRCodeReader()
                .decode(BinaryBitmap(HybridBinarizer(source)))
                .text
        }.getOrNull()
    }

    fun userPayload(userId: String): String? =
        canonicalUuid(userId)?.let { "$USER_PAYLOAD_PREFIX$it" }

    fun parse(text: String?): QrPayload {
        val trimmed = text?.trim().orEmpty()
        if (trimmed.isEmpty()) return QrPayload.Invalid
        if (trimmed.startsWith(USER_PAYLOAD_PREFIX, ignoreCase = true)) {
            val userId = canonicalUuid(trimmed.substring(USER_PAYLOAD_PREFIX.length))
            return userId?.let(QrPayload::User) ?: QrPayload.Invalid
        }
        if (trimmed.startsWith(USER_TOKEN_PREFIX, ignoreCase = true)) {
            return userQrToken(trimmed.substring(USER_TOKEN_PREFIX.length))?.let(QrPayload::UserToken) ?: QrPayload.Invalid
        }
        userTokenFromUrl(trimmed)?.let { return QrPayload.UserToken(it) }
        com.redcode.im.androidapp.feature.rooms.v4.V4InviteLinkCode.codeFromUrl(trimmed)?.let { return QrPayload.GroupInvite(it) }
        return extractLoginQrId(trimmed)?.let(QrPayload::LoginSession) ?: QrPayload.Invalid
    }

    /** 令牌本身区分大小写（URL 安全 Base64），只去掉结尾斜杠 / 查询 / 锚点。 */
    private fun userQrToken(raw: String): String? =
        raw.substringBefore('?').substringBefore('#').trimEnd('/').takeIf { USER_TOKEN_PATTERN.matches(it) }

    /** `https://www.imchatly.com/u/{token}`：协议可省略（仅 http / https），主机同群邀请站点，路径恰好 `/u/<token>`。 */
    fun userTokenFromUrl(raw: String): String? {
        val text = raw.trim()
        if (text.isEmpty() || text.any { it.isWhitespace() }) return null
        val candidate = if (text.contains("://")) text else "https://$text"
        val uri = runCatching { java.net.URI(candidate) }.getOrNull() ?: return null
        val scheme = uri.scheme?.lowercase()
        if (scheme != "https" && scheme != "http") return null
        val host = uri.host?.lowercase()?.trimEnd('.') ?: return null
        if (host !in com.redcode.im.androidapp.feature.rooms.v4.V4GroupInviteSite.HOSTS) return null
        val segments = (uri.rawPath ?: "").split('/').filter { it.isNotEmpty() }
        if (segments.size != 2 || !segments[0].equals("u", ignoreCase = true)) return null
        return segments[1].takeIf { USER_TOKEN_PATTERN.matches(it) }
    }

    fun extractLoginQrId(text: String?): String? {
        val trimmed = text?.trim().orEmpty()
        if (trimmed.isEmpty()) return null
        return UUID_PATTERN.find(trimmed)?.value?.lowercase()
    }

    private fun canonicalUuid(value: String): String? =
        runCatching { UUID.fromString(value.trim()).toString() }
            .getOrNull()
            ?.takeIf { it.equals(value.trim(), ignoreCase = true) }

    private fun rotateClockwise(input: ByteArray, width: Int, height: Int): ByteArray {
        val output = ByteArray(input.size)
        for (y in 0 until height) {
            for (x in 0 until width) {
                val targetX = height - 1 - y
                val targetY = x
                output[targetY * height + targetX] = input[y * width + x]
            }
        }
        return output
    }

    private fun rotateCounterClockwise(input: ByteArray, width: Int, height: Int): ByteArray {
        val output = ByteArray(input.size)
        for (y in 0 until height) {
            for (x in 0 until width) {
                val targetX = y
                val targetY = width - 1 - x
                output[targetY * height + targetX] = input[y * width + x]
            }
        }
        return output
    }

    private val UUID_PATTERN =
        Regex("[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}")

    private const val USER_PAYLOAD_PREFIX = "redcode-im://user/"
    private const val USER_TOKEN_PREFIX = "redcode-im://u/"
    private val USER_TOKEN_PATTERN = Regex("^[A-Za-z0-9_-]{16,64}$")
}

object QrCodeBitmapGenerator {
    fun create(payload: String, sizePx: Int): Bitmap? {
        if (payload.isBlank() || sizePx <= 0) return null
        val matrix =
            runCatching {
                QRCodeWriter().encode(
                    payload,
                    BarcodeFormat.QR_CODE,
                    sizePx,
                    sizePx,
                    mapOf(EncodeHintType.MARGIN to 1),
                )
            }.getOrNull() ?: return null
        val width = matrix.width
        val height = matrix.height
        val pixels = IntArray(width * height)
        for (y in 0 until height) {
            val offset = y * width
            for (x in 0 until width) {
                pixels[offset + x] = if (matrix.get(x, y)) android.graphics.Color.BLACK else android.graphics.Color.WHITE
            }
        }
        return Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888).also { bitmap ->
            bitmap.setPixels(pixels, 0, width, 0, 0, width, height)
        }
    }
}
