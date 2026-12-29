package com.redcode.im.androidapp.data.emoji

import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.network.APIClient

interface EmojiRemoteDataSource {
    suspend fun fetchMyPacks(token: String): List<StickerPack>

    suspend fun fetchAvailablePacks(token: String): List<StickerPack> = emptyList()

    suspend fun searchPacks(token: String, keyword: String): List<StickerPack> = emptyList()

    suspend fun addUserPack(token: String, packId: String) = Unit

    suspend fun addUserSuite(token: String, suiteId: String) = Unit

    suspend fun removeUserPack(token: String, packId: String) = Unit

    suspend fun fetchSuitePacks(token: String, suiteId: String): List<StickerPack> = emptyList()

    suspend fun fetchDownloadUrl(objectKey: String, token: String, expiresInSeconds: Int = 3_600): String?

    suspend fun downloadBytes(url: String, maxBytes: Long = MAX_STICKER_DOWNLOAD_BYTES): ByteArray

    companion object {
        const val MAX_STICKER_DOWNLOAD_BYTES: Long = 2 * 1024 * 1024
    }
}

class HttpEmojiRemoteDataSource(
    private val apiClient: APIClient,
) : EmojiRemoteDataSource {
    override suspend fun fetchMyPacks(token: String): List<StickerPack> =
        apiClient
            .get<List<BackendEmojiPackWithItems>>(EmojiAPIEndpoint.myPacks, bearerToken = token)
            .map { it.toDomain() }

    override suspend fun fetchAvailablePacks(token: String): List<StickerPack> =
        apiClient
            .get<List<BackendEmojiPack>>(EmojiAPIEndpoint.availablePacks, bearerToken = token)
            .map { it.toSummary() }

    override suspend fun searchPacks(token: String, keyword: String): List<StickerPack> =
        apiClient
            .get<List<BackendEmojiPack>>(EmojiAPIEndpoint.searchPacks(keyword), bearerToken = token)
            .map { it.toSummary() }

    override suspend fun addUserPack(token: String, packId: String) {
        apiClient.postNoResponse(EmojiAPIEndpoint.addPack(packId), Unit, bearerToken = token)
    }

    override suspend fun addUserSuite(token: String, suiteId: String) {
        apiClient.postNoResponse(EmojiAPIEndpoint.addSuite(suiteId), Unit, bearerToken = token)
    }

    override suspend fun removeUserPack(token: String, packId: String) {
        apiClient.sendNoResponse(EmojiAPIEndpoint.removePack(packId), bearerToken = token)
    }

    override suspend fun fetchSuitePacks(token: String, suiteId: String): List<StickerPack> =
        apiClient
            .get<List<BackendEmojiPackWithItems>>(EmojiAPIEndpoint.suitePacks(suiteId), bearerToken = token)
            .map { it.toDomain(isAdded = true) }

    override suspend fun fetchDownloadUrl(objectKey: String, token: String, expiresInSeconds: Int): String? =
        apiClient
            .get<EmojiDownloadUrlResponse>(
                EmojiAPIEndpoint.downloadUrl(objectKey = objectKey, expiresInSeconds = expiresInSeconds),
                bearerToken = token,
            )
            .takeIf { it.success }
            ?.downloadUrl
            ?.takeIf { it.isNotBlank() }

    override suspend fun downloadBytes(url: String, maxBytes: Long): ByteArray {
        return apiClient.downloadBytes(url, maxBytes = maxBytes)
    }
}
