package com.redcode.im.androidapp.data.media

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.delay
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock

data class CachedAvatar(
    val objectKey: String,
    val localPath: String,
    val size: Long,
)

class AvatarCacheRepository(
    private val remoteDataSource: AvatarRemoteDataSource,
    private val cache: FileResourceCache,
    /** 下载失败后的重试前等待（毫秒），长度即重试次数上限（默认 2 次退避）。 */
    private val retryDelaysMillis: List<Long> = listOf(400L, 1_200L),
    /** 重试用尽仍失败的头像，这段时间内直接返回 null、不再请求，避免列表每次重组都打接口。 */
    private val failureCooldownMillis: Long = 30_000L,
    private val clock: () -> Long = System::currentTimeMillis,
) {
    private val failedAt = java.util.concurrent.ConcurrentHashMap<String, Long>()
    private val keyLocks = java.util.concurrent.ConcurrentHashMap<String, Mutex>()

    suspend fun loadCurrentUserAvatar(
        userId: String,
        objectKey: String?,
        token: String,
        forceRefresh: Boolean = false,
    ): CachedAvatar? =
        loadAvatar(
            objectKey = objectKey,
            token = token,
            forceRefresh = forceRefresh,
            downloadUrl = { remoteDataSource.fetchCurrentUserAvatarDownloadUrl(token = token) },
        )

    suspend fun loadUserAvatar(
        userId: String,
        objectKey: String?,
        token: String,
        forceRefresh: Boolean = false,
    ): CachedAvatar? =
        loadAvatar(
            objectKey = objectKey,
            token = token,
            forceRefresh = forceRefresh,
            downloadUrl = { remoteDataSource.fetchUserAvatarDownloadUrl(userId = userId, token = token) },
        )

    suspend fun loadRoomAvatar(
        roomId: String,
        objectKey: String?,
        token: String,
        forceRefresh: Boolean = false,
    ): CachedAvatar? =
        loadAvatar(
            objectKey = objectKey,
            token = token,
            forceRefresh = forceRefresh,
            downloadUrl = { remoteDataSource.fetchRoomAvatarDownloadUrl(roomId = roomId, token = token) },
        )

    suspend fun clear() {
        cache.clear()
    }

    private suspend fun loadAvatar(
        objectKey: String?,
        token: String,
        forceRefresh: Boolean,
        downloadUrl: suspend () -> String?,
    ): CachedAvatar? {
        val key = objectKey?.trim()?.takeIf { it.isNotBlank() } ?: return null
        if (token.isBlank()) return null
        val lock = keyLocks.computeIfAbsent(key) { Mutex() }
        return lock.withLock {
            if (!forceRefresh) {
                cache.get(key)?.let { return@withLock it.toAvatar() }
            }
            if (!forceRefresh) {
                failedAt[key]?.let { failed ->
                    if (clock() - failed < failureCooldownMillis) return@withLock null
                    failedAt.remove(key)
                }
            }
            var attempt = 0
            while (true) {
                try {
                    // 服务端明确没有头像（无下载地址）不算失败，不重试也不进冷却。
                    val url = downloadUrl()?.takeIf { it.isNotBlank() } ?: return@withLock null
                    val bytes = remoteDataSource.downloadBytes(url)
                    val avatar = cache.put(key = key, bytes = bytes).toAvatar()
                    failedAt.remove(key)
                    return@withLock avatar
                } catch (error: CancellationException) {
                    throw error
                } catch (_: Exception) {
                    if (attempt >= retryDelaysMillis.size) {
                        failedAt[key] = clock()
                        return@withLock null
                    }
                    delay(retryDelaysMillis[attempt])
                    attempt += 1
                }
            }
            @Suppress("UNREACHABLE_CODE")
            null
        }
    }

    private fun CachedFileResource.toAvatar(): CachedAvatar =
        CachedAvatar(objectKey = key, localPath = localPath, size = size)
}
