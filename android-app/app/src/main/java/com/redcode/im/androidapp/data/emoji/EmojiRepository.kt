package com.redcode.im.androidapp.data.emoji

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.StickerItem
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.core.model.attachmentFileName
import com.redcode.im.androidapp.core.model.redCodeDefaultStickerPacks
import com.redcode.im.androidapp.data.media.FileResourceCache
import com.redcode.im.androidapp.ui.i18n.AppText
import java.io.File
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext

interface EmojiRepository {
    /**
     * “我的贴纸”变更计数：本账号添加 / 移除贴纸包成功后递增。“我的贴纸”、贴纸商店、贴纸包详情与
     * 输入框贴纸面板都订阅它重新拉取，任一入口添加的包立即出现在其它入口（011 T032 观察 O2）。
     */
    val stickerPacksVersion: StateFlow<Long> get() = NoStickerPackChanges

    suspend fun loadStickerPacks(): List<StickerPack>

    suspend fun fetchMyStickers(): List<StickerPack> = emptyList()

    suspend fun fetchAvailablePacks(): List<StickerPack> = emptyList()

    suspend fun searchAvailablePacks(keyword: String): List<StickerPack> = emptyList()

    suspend fun addPack(packId: String, isSuite: Boolean = false) = Unit

    suspend fun removePack(packId: String) = Unit

    suspend fun prepareStickerUpload(sticker: StickerItem): AttachmentUploadPayload?

    /** 换取表情图片的临时下载地址（私有读桶）；按 key 短期缓存，[forceRefresh] 绕过缓存。默认实现无签名能力。 */
    suspend fun resolveStickerImageUrl(objectKey: String, forceRefresh: Boolean = false): String? = null

    suspend fun clearLocalState() = Unit
}

private val NoStickerPackChanges: StateFlow<Long> = MutableStateFlow(0L).asStateFlow()

class InMemoryEmojiRepository(
    private val userPacks: List<StickerPack> = redCodeDefaultStickerPacks,
    private val availablePacks: List<StickerPack> = redCodeDefaultStickerPacks,
) : EmojiRepository {
    private val userPacksState = userPacks.toMutableList()
    private val version = MutableStateFlow(0L)
    override val stickerPacksVersion: StateFlow<Long> = version.asStateFlow()

    override suspend fun loadStickerPacks(): List<StickerPack> =
        userPacksState

    override suspend fun fetchMyStickers(): List<StickerPack> =
        userPacksState

    override suspend fun fetchAvailablePacks(): List<StickerPack> {
        val addedIds = userPacksState.map { it.id }.toSet()
        return availablePacks.map { it.copy(isAdded = it.id in addedIds) }
    }

    override suspend fun searchAvailablePacks(keyword: String): List<StickerPack> {
        val normalized = keyword.trim()
        if (normalized.isBlank()) return fetchAvailablePacks()
        return fetchAvailablePacks().filter { pack ->
            pack.name.contains(normalized, ignoreCase = true) ||
                pack.description.orEmpty().contains(normalized, ignoreCase = true)
        }
    }

    override suspend fun addPack(packId: String, isSuite: Boolean) {
        if (userPacksState.any { it.id == packId }) return
        val pack = availablePacks.firstOrNull { it.id == packId } ?: return
        userPacksState += pack.copy(isAdded = true)
        version.value += 1
    }

    override suspend fun removePack(packId: String) {
        if (userPacksState.removeAll { it.id == packId }) version.value += 1
    }

    override suspend fun prepareStickerUpload(sticker: StickerItem): AttachmentUploadPayload? =
        null
}

class RemoteEmojiRepository(
    private val remoteDataSource: EmojiRemoteDataSource,
    private val session: StateFlow<AuthSession?>,
    private val cache: FileResourceCache,
    private val nowMillis: () -> Long = System::currentTimeMillis,
) : EmojiRepository {
    private class SignedUrl(val url: String, val expiresAtMillis: Long)

    private val signedUrlLock = Mutex()
    private val signedUrls = HashMap<String, SignedUrl>()
    private val version = MutableStateFlow(0L)
    override val stickerPacksVersion: StateFlow<Long> = version.asStateFlow()

    override suspend fun resolveStickerImageUrl(objectKey: String, forceRefresh: Boolean): String? {
        if (!forceRefresh) {
            signedUrlLock.withLock { signedUrls[objectKey] }
                ?.takeIf { it.expiresAtMillis > nowMillis() }
                ?.let { return it.url }
        }
        val url =
            remoteDataSource.fetchDownloadUrl(
                objectKey = objectKey,
                token = token(),
                expiresInSeconds = SIGNED_URL_EXPIRES_SECONDS,
            ) ?: return null
        signedUrlLock.withLock {
            signedUrls[objectKey] = SignedUrl(url, nowMillis() + SIGNED_URL_CACHE_TTL_MILLIS)
        }
        return url
    }

    override suspend fun loadStickerPacks(): List<StickerPack> {
        val token = token()
        val packs = remoteDataSource.fetchMyPacks(token).filter { it.items.isNotEmpty() }
        return packs.ifEmpty { redCodeDefaultStickerPacks }
    }

    override suspend fun fetchMyStickers(): List<StickerPack> {
        val token = token()
        return remoteDataSource.fetchMyPacks(token)
    }

    override suspend fun fetchAvailablePacks(): List<StickerPack> {
        val token = token()
        val mine = remoteDataSource.fetchMyPacks(token).map { it.id }.toSet()
        return remoteDataSource.fetchAvailablePacks(token).map { it.copy(isAdded = it.id in mine) }
    }

    override suspend fun searchAvailablePacks(keyword: String): List<StickerPack> {
        val token = token()
        val mine = remoteDataSource.fetchMyPacks(token).map { it.id }.toSet()
        return remoteDataSource.searchPacks(token, keyword).map { it.copy(isAdded = it.id in mine) }
    }

    override suspend fun addPack(packId: String, isSuite: Boolean) {
        val token = token()
        if (isSuite) {
            remoteDataSource.addUserSuite(token, packId)
        } else {
            remoteDataSource.addUserPack(token, packId)
        }
        version.value += 1
    }

    override suspend fun removePack(packId: String) {
        remoteDataSource.removeUserPack(token(), packId)
        version.value += 1
    }

    override suspend fun prepareStickerUpload(sticker: StickerItem): AttachmentUploadPayload? {
        val source = sticker.imageObjectKey?.takeIf { it.isNotBlank() } ?: return null
        val cached =
            cache.getOrPut(key = source) {
                val downloadUrl =
                    remoteDataSource.fetchDownloadUrl(objectKey = source, token = token())
                        ?: error(AppText.string(R.string.g3_sticker_download_unavailable))
                remoteDataSource.downloadBytes(downloadUrl)
            }
        val bytes = withContext(Dispatchers.IO) { File(cached.localPath).readBytes() }
        return AttachmentUploadPayload(
            bytes = bytes,
            fileName = sticker.attachmentFileName(),
            mime = sticker.mime,
        )
    }

    override suspend fun clearLocalState() {
        signedUrlLock.withLock { signedUrls.clear() }
        cache.clear()
    }

    private fun token(): String =
        session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() } ?: error(AppText.string(R.string.g3_login_before_emoji))

    private companion object {
        const val SIGNED_URL_EXPIRES_SECONDS = 3_600

        /** 缓存 TTL 明显小于签名有效期，避免取到即将过期的地址。 */
        const val SIGNED_URL_CACHE_TTL_MILLIS = 30L * 60 * 1000
    }
}
