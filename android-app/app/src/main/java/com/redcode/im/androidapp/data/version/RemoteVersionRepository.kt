package com.redcode.im.androidapp.data.version

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

class RemoteVersionRepository(
    private val remoteDataSource: VersionRemoteDataSource,
) : VersionRepository {
    override suspend fun checkLatest(currentVersion: String): VersionCheckResult {
        require(currentVersion.isNotBlank()) { AppText.string(R.string.g3_current_version_empty) }
        val response = remoteDataSource.latest(currentVersion)
        val latest = response.version?.takeIf { it.version.isNotBlank() }?.toDomain()
        return if (response.hasUpdate && latest != null) {
            VersionCheckResult.UpdateAvailable(latest)
        } else {
            VersionCheckResult.UpToDate(currentVersion)
        }
    }

    override suspend fun downloadLatest(): String {
        val response = remoteDataSource.latestDownloadUrl()
        require(response.success) { response.message.ifBlank { AppText.string(R.string.g3_download_link_failed) } }
        return response.downloadUrl?.takeIf { it.isNotBlank() }
            ?: error(AppText.string(R.string.g3_download_link_empty))
    }

    override suspend fun downloadVersion(versionId: String): String {
        require(versionId.isNotBlank()) { AppText.string(R.string.g3_version_id_empty) }
        val response = remoteDataSource.downloadVersion(versionId)
        require(response.success) { response.message.ifBlank { AppText.string(R.string.g3_download_link_failed) } }
        return response.downloadUrl?.takeIf { it.isNotBlank() }
            ?: error(AppText.string(R.string.g3_download_link_empty))
    }
}
