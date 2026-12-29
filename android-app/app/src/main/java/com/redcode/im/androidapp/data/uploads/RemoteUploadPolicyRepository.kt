package com.redcode.im.androidapp.data.uploads

class RemoteUploadPolicyRepository(
    private val remoteDataSource: UploadPolicyRemoteDataSource,
    private val cacheTtlMs: Long = DEFAULT_CACHE_TTL_MS,
    private val now: () -> Long = System::currentTimeMillis,
) : UploadPolicyRepository {
    private var cached: UploadPolicy? = null
    private var loadedAt: Long = 0L

    override suspend fun policy(): UploadPolicy {
        val current = now()
        cached?.let { policy ->
            if (current - loadedAt < cacheTtlMs) return policy
        }
        return remoteDataSource.getUploadPolicy().also { policy ->
            cached = policy
            loadedAt = current
        }
    }

    companion object {
        private const val DEFAULT_CACHE_TTL_MS = 5 * 60 * 1000L
    }
}
