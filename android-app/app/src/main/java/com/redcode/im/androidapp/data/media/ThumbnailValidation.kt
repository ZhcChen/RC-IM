package com.redcode.im.androidapp.data.media

import android.graphics.BitmapFactory

/** 兼容旧版 1280px 封面；新生成预览最长边仅 480px。 */
internal fun isValidThumbnail(bytes: ByteArray): Boolean {
    if (bytes.isEmpty() || bytes.size > 1024 * 1024) return false
    return try {
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
        if (bounds.outMimeType !in setOf("image/jpeg", "image/png") ||
            bounds.outWidth !in 1..2048 || bounds.outHeight !in 1..2048) return false
        val image = BitmapFactory.decodeByteArray(bytes, 0, bytes.size) ?: return false
        image.recycle()
        true
    } catch (_: Exception) { false }
}
