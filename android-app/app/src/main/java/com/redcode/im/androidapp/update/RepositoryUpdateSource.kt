package com.redcode.im.androidapp.update

import com.redcode.im.androidapp.data.version.BackendAppVersion
import com.redcode.im.androidapp.data.version.VersionRemoteDataSource
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

/**
 * 基于现有 `/versions/latest`、`/versions/download` 的版本来源。
 * 不采信响应里的 has_update，只取 version 对象，由 [UpdateController] 用 build_number 对比 versionCode。
 */
class RepositoryUpdateSource(
    private val remote: VersionRemoteDataSource,
    private val currentVersionName: String,
) : UpdateSource {
    override suspend fun fetchLatest(): AppUpdateInfo? =
        remote.latest(currentVersionName).version
            ?.takeIf { it.id.isNotBlank() || it.version.isNotBlank() }
            ?.toUpdateInfo()

    override suspend fun resolveDownloadUrl(info: AppUpdateInfo): String {
        require(info.id.isNotBlank()) { "版本 ID 不能为空" }
        val response = remote.downloadVersion(info.id)
        require(response.success) { response.message.ifBlank { AppText.string(R.string.g4_update_link_generation_failed) } }
        return response.downloadUrl?.takeIf { it.isNotBlank() } ?: error(AppText.string(R.string.g4_update_link_empty))
    }
}

internal fun BackendAppVersion.toUpdateInfo(): AppUpdateInfo =
    AppUpdateInfo(
        id = id,
        version = version,
        buildNumber = buildNumber.toLong(),
        mandatory = mandatory,
        checksum = checksum?.trim()?.takeIf { it.isNotEmpty() },
        fileSize = fileSize?.takeIf { it > 0 },
        downloadUrl = downloadUrl?.takeIf { it.isNotBlank() },
        releaseNotes = releaseNotes?.takeIf { it.isNotBlank() },
    )
