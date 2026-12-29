package com.redcode.im.androidapp.feature.stickers

import android.graphics.BitmapFactory
import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.produceState
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.sp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.StickerItem
import com.redcode.im.androidapp.core.model.StickerPack
import java.util.LinkedHashMap
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import okhttp3.OkHttpClient
import okhttp3.Request

/** 默认（内置）表情包的 id 与本地化资源映射；其余包使用服务端返回的名称与标签。 */
internal object DefaultStickerText {
    const val PACK_ID = "redcode-default"

    fun packNameRes(packId: String): Int? = if (packId == PACK_ID) R.string.sticker_pack_default else null

    fun itemLabelRes(itemId: String): Int? =
        when (itemId) {
            "redcode-ok" -> R.string.sticker_ok
            "redcode-fire" -> R.string.sticker_fire
            "redcode-cheers" -> R.string.sticker_cheers
            else -> null
        }
}

@Composable
fun StickerPack.localizedName(): String =
    DefaultStickerText.packNameRes(id)?.let { stringResource(it) } ?: name

@Composable
fun StickerItem.localizedLabel(): String =
    DefaultStickerText.itemLabelRes(id)?.let { stringResource(it) } ?: label

/** 表情图片地址：仅服务端直接给出的 http(s) 地址可直接加载；只有 objectKey 的内置项无图，回退为文字标签。 */
internal fun StickerItem.displayImageUrl(): String? =
    imageUrl?.trim()?.takeIf { it.startsWith("https://") || it.startsWith("http://") }

private const val REF_KEY_PREFIX = "key:"
private const val REF_URL_PREFIX = "url:"

/**
 * 图片加载引用（同时作为位图缓存键）：有 imageObjectKey 时优先走 download-url 换临时签名地址
 * （私有读桶下库内保存的地址可能已过期/403）；没有 key 才使用 imageUrl；都没有则回退文字标签。
 */
internal fun StickerItem.displayImageRef(): String? =
    imageObjectKey?.trim()?.takeIf { it.isNotEmpty() }?.let { REF_KEY_PREFIX + it }
        ?: displayImageUrl()?.let { REF_URL_PREFIX + it }

/** 贴纸图片 HTTP 非 2xx。 */
internal class StickerHttpException(val code: Int) : Exception("HTTP $code")

/** 换取 objectKey 的临时下载地址；[forceRefresh] 为 true 时绕过缓存。 */
internal fun interface StickerUrlResolver {
    suspend fun resolve(objectKey: String, forceRefresh: Boolean): String?
}

/**
 * 按引用取图字节：key 引用先换签名地址再请求；403/401/410（签名过期）时强制换新地址重试一次。
 * 换签名失败或无可用地址时抛出异常，由调用方回退文字标签。
 */
internal class StickerImageFetcher(
    private val resolver: () -> StickerUrlResolver?,
    private val httpGet: suspend (String) -> ByteArray,
) {
    suspend fun fetch(ref: String): ByteArray {
        if (ref.startsWith(REF_URL_PREFIX)) return httpGet(ref.removePrefix(REF_URL_PREFIX))
        val key = ref.removePrefix(REF_KEY_PREFIX)
        val resolver = checkNotNull(resolver()) { "sticker url resolver unavailable" }
        val first = checkNotNull(resolver.resolve(key, false)) { "sticker download url unavailable" }
        return try {
            httpGet(first)
        } catch (e: StickerHttpException) {
            if (e.code != 403 && e.code != 401 && e.code != 410) throw e
            val second = checkNotNull(resolver.resolve(key, true)) { "sticker download url unavailable" }
            httpGet(second)
        }
    }
}

/**
 * 小型内存图片缓存 + 去重加载（项目未引入 Coil，不新增依赖）。
 * 解码失败/网络失败不写缓存，下次进入面板可重试。[fetch] 与 [decode] 可注入以便 JVM 单测。
 */
internal class StickerBitmapCache<T : Any>(
    private val maxEntries: Int = 96,
    private val fetch: suspend (String) -> ByteArray,
    private val decode: (ByteArray) -> T?,
) {
    private val lock = Mutex()
    private val keyLocks = java.util.concurrent.ConcurrentHashMap<String, Mutex>()
    private val entries =
        object : LinkedHashMap<String, T>(16, 0.75f, true) {
            override fun removeEldestEntry(eldest: MutableMap.MutableEntry<String, T>?): Boolean = size > maxEntries
        }

    suspend fun load(url: String): T? {
        lock.withLock { entries[url] }?.let { return it }
        val keyLock = keyLocks.computeIfAbsent(url) { Mutex() }
        return keyLock.withLock {
            lock.withLock { entries[url] }?.let { return@withLock it }
            val decoded =
                try {
                    decode(fetch(url))
                } catch (cancelled: CancellationException) {
                    throw cancelled
                } catch (_: Exception) {
                    null
                } ?: return@withLock null
            lock.withLock { entries[url] = decoded }
            decoded
        }
    }

    suspend fun size(): Int = lock.withLock { entries.size }
}

internal object StickerImageLoader {
    internal const val MAX_BYTES = 2L * 1024 * 1024
    private val client by lazy { OkHttpClient.Builder().callTimeout(java.time.Duration.ofSeconds(15)).build() }

    /** 由 App 启动时注入（EmojiRepository 的 download-url 换签名）；未注入时仅 imageUrl 引用可用。 */
    @Volatile
    var resolver: StickerUrlResolver? = null

    /** 由 App 启动时注入（复用 emojiFileCache 做磁盘持久化，冷启动不再重拉贴纸面板）。 */
    @Volatile
    var diskCache: com.redcode.im.androidapp.data.media.FileResourceCache? = null

    private val fetcher =
        StickerImageFetcher(
            resolver = { resolver },
            httpGet = { url ->
                withContext(Dispatchers.IO) {
                    client.newCall(Request.Builder().url(url).build()).execute().use { response ->
                        if (!response.isSuccessful) throw StickerHttpException(response.code)
                        val body = response.body
                        check(body.contentLength() <= MAX_BYTES) { "sticker too large" }
                        val source = body.source()
                        source.request(MAX_BYTES + 1)
                        check(source.buffer.size <= MAX_BYTES) { "sticker too large" }
                        source.readByteArray()
                    }
                }
            },
        )

    val cache =
        StickerBitmapCache<ImageBitmap>(
            fetch = { ref ->
                withContext(Dispatchers.IO) {
                    val disk = diskCache
                    val cacheKey = "sticker:$ref"
                    disk?.get(cacheKey)?.let { cached ->
                        runCatching { java.io.File(cached.localPath).readBytes() }.getOrNull()?.takeIf { it.isNotEmpty() }?.let { return@withContext it }
                    }
                    val bytes = fetcher.fetch(ref)
                    if (disk != null && bytes.isNotEmpty() && bytes.size <= MAX_BYTES) {
                        runCatching { disk.put(cacheKey, bytes) }
                    }
                    bytes
                }
            },
            decode = { bytes -> decodeSampledSticker(bytes, maxEdge = 256) },
        )

    private fun decodeSampledSticker(bytes: ByteArray, maxEdge: Int): ImageBitmap? {
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
        if (bounds.outWidth <= 0 || bounds.outHeight <= 0) return null
        var sample = 1
        while (bounds.outWidth / sample > maxEdge * 2 || bounds.outHeight / sample > maxEdge * 2) {
            sample *= 2
        }
        val opts = BitmapFactory.Options().apply { inSampleSize = sample }
        return BitmapFactory.decodeByteArray(bytes, 0, bytes.size, opts)?.asImageBitmap()
    }
}

/** 表情格子：优先渲染图片（GIF 显示首帧），无图或加载失败时回退为本地化文字标签。 */
@Composable
fun StickerThumbnail(
    item: StickerItem,
    modifier: Modifier = Modifier,
    fallbackFontSize: TextUnit = 12.sp,
) {
    val ref = item.displayImageRef()
    val bitmap by produceState<ImageBitmap?>(initialValue = null, ref) {
        value = ref?.let { withContext(Dispatchers.IO) { StickerImageLoader.cache.load(it) } }
    }
    val label = item.localizedLabel()
    Box(modifier = modifier, contentAlignment = Alignment.Center) {
        val loaded = bitmap
        if (loaded != null) {
            Image(
                bitmap = loaded,
                contentDescription = label,
                contentScale = ContentScale.Fit,
                modifier = Modifier.fillMaxSize(),
            )
        } else {
            Text(label.take(4), fontSize = fallbackFontSize, maxLines = 1)
        }
    }
}
