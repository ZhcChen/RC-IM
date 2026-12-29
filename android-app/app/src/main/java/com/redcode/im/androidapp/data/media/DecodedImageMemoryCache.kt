package com.redcode.im.androidapp.data.media

import android.graphics.BitmapFactory
import android.util.LruCache
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/**
 * 进程级解码位图内存 LRU 缓存（按 RGBA 字节数计费）。
 * 用于会话列表头像、消息气泡缩略图、贴纸与链接预览封面：
 * LazyColumn 回收重建时首帧同步命中，避免闪占位/首字母与主线程重复解码。
 */
object DecodedImageMemoryCache {
    private val maxBytes: Int =
        minOf(
            64 * 1024 * 1024,
            (Runtime.getRuntime().maxMemory() / 8L).coerceAtLeast(16L * 1024L * 1024L).toInt(),
        )

    private val cache =
        object : LruCache<String, ImageBitmap>(maxBytes) {
            override fun sizeOf(key: String, value: ImageBitmap): Int =
                (value.width.toLong() * value.height.toLong() * 4L).coerceIn(1L, maxBytes.toLong()).toInt()
        }

    fun get(key: String?): ImageBitmap? {
        if (key.isNullOrBlank()) return null
        return cache.get(key)
    }

    fun put(key: String?, bitmap: ImageBitmap?) {
        if (key.isNullOrBlank() || bitmap == null) return
        cache.put(key, bitmap)
    }

    fun clear() {
        cache.evictAll()
    }

    suspend fun decodeSampled(path: String, maxDimension: Int): ImageBitmap? =
        withContext(Dispatchers.IO) {
            runCatching {
                val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
                BitmapFactory.decodeFile(path, bounds)
                if (bounds.outWidth <= 0 || bounds.outHeight <= 0) return@withContext null
                var sampleSize = 1
                while (
                    bounds.outWidth / (sampleSize * 2) >= maxDimension ||
                    bounds.outHeight / (sampleSize * 2) >= maxDimension
                ) {
                    sampleSize *= 2
                }
                val opts = BitmapFactory.Options().apply { inSampleSize = sampleSize }
                BitmapFactory.decodeFile(path, opts)?.asImageBitmap()
            }.getOrNull()
        }
}
