package com.redcode.im.androidapp.data.version

sealed interface VersionCheckResult {
    data class UpToDate(
        val currentVersion: String,
    ) : VersionCheckResult

    data class UpdateAvailable(
        val latest: com.redcode.im.androidapp.core.model.VersionInfo,
    ) : VersionCheckResult
}

interface VersionRepository {
    suspend fun checkLatest(currentVersion: String): VersionCheckResult

    suspend fun downloadLatest(): String

    suspend fun downloadVersion(versionId: String): String
}
