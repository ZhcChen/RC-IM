package com.redcode.im.androidapp.data.media

import android.content.Context
import android.graphics.Bitmap
import android.media.MediaMetadataRetriever
import android.net.Uri
import com.redcode.im.androidapp.core.model.VideoThumbnailPayload
import java.io.ByteArrayOutputStream
import java.io.File
import java.util.UUID
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

object VideoThumbnailExtractor {
    private const val JPEG_QUALITY = 70
    private const val MAX_DIMENSION = 480

    suspend fun extract(context: Context, uri: Uri, directory: File): VideoThumbnailPayload? =
        withContext(Dispatchers.IO) {
            val retriever = MediaMetadataRetriever()
            try {
                retriever.setDataSource(context, uri)
                extractFromRetriever(retriever, directory)
            } catch (_: Exception) {
                null
            } finally {
                runCatching { retriever.release() }
            }
        }

    suspend fun extract(context: Context, path: String, directory: File): VideoThumbnailPayload? =
        withContext(Dispatchers.IO) {
            val retriever = MediaMetadataRetriever()
            try {
                retriever.setDataSource(path)
                extractFromRetriever(retriever, directory)
            } catch (_: Exception) {
                null
            } finally {
                runCatching { retriever.release() }
            }
        }

    private fun extractFromRetriever(
        retriever: MediaMetadataRetriever,
        directory: File,
    ): VideoThumbnailPayload? {
        val frame = retriever.getFrameAtTime(0L, MediaMetadataRetriever.OPTION_CLOSEST_SYNC) ?: return null
        return encode(frame, directory)
    }

    internal fun encode(frame: Bitmap, directory: File): VideoThumbnailPayload? {
        val scaled = scaleToMaxDimension(frame)
        if (scaled !== frame) {
            frame.recycle()
        }
        val bytes = try {
            ByteArrayOutputStream().use { output ->
                check(scaled.compress(Bitmap.CompressFormat.JPEG, JPEG_QUALITY, output)) { "缩略图压缩失败" }
                output.toByteArray()
            }
        } finally { scaled.recycle() }
        if (bytes.size > 1024 * 1024) return null
        directory.mkdirs()
        val localPath = File(directory, "video-${UUID.randomUUID()}.jpg")
        localPath.writeBytes(bytes)
        return VideoThumbnailPayload(
            bytes = bytes,
            fileName = "cover-${System.currentTimeMillis()}.jpg",
            mime = "image/jpeg",
            localPath = localPath.absolutePath,
        )
    }

    private fun scaleToMaxDimension(bitmap: Bitmap): Bitmap {
        val width = bitmap.width
        val height = bitmap.height
        if (width <= MAX_DIMENSION && height <= MAX_DIMENSION) return bitmap
        val ratio = minOf(MAX_DIMENSION.toFloat() / width, MAX_DIMENSION.toFloat() / height)
        val nextWidth = (width * ratio).toInt().coerceAtLeast(1)
        val nextHeight = (height * ratio).toInt().coerceAtLeast(1)
        return Bitmap.createScaledBitmap(bitmap, nextWidth, nextHeight, true)
    }
}
