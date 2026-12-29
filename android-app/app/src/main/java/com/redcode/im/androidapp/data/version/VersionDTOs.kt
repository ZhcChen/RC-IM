package com.redcode.im.androidapp.data.version

import com.redcode.im.androidapp.core.model.VersionInfo
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

@Serializable
data class BackendAppVersion(
    val id: String,
    val platform: String = "",
    val version: String = "",
    @SerialName("build_number")
    val buildNumber: Int = 0,
    val channel: String = "stable",
    @SerialName("download_key")
    val downloadKey: String = "",
    @SerialName("download_url")
    val downloadUrl: String? = null,
    @SerialName("app_store_url")
    val appStoreUrl: String? = null,
    @SerialName("file_size")
    val fileSize: Long? = null,
    val checksum: String? = null,
    val signature: String? = null,
    @SerialName("release_notes")
    val releaseNotes: String? = null,
    val mandatory: Boolean = false,
    @SerialName("is_active")
    val isActive: Boolean = false,
    @SerialName("created_at")
    val createdAt: String = "",
    @SerialName("updated_at")
    val updatedAt: String = "",
    @SerialName("released_at")
    val releasedAt: String? = null,
) {
    fun toDomain(): VersionInfo =
        VersionInfo(
            id = id,
            version = version,
            buildNumber = buildNumber,
            channel = channel,
            releaseNotes = releaseNotes,
            mandatory = mandatory,
            fileSize = fileSize,
        )
}

@Serializable
data class LatestVersionResponse(
    @SerialName("has_update")
    val hasUpdate: Boolean = false,
    @SerialName("current_version")
    val currentVersion: String? = null,
    val version: BackendAppVersion? = null,
)

@Serializable
data class LatestVersionDownloadResponse(
    val success: Boolean,
    val message: String = "",
    val version: BackendAppVersion? = null,
    @SerialName("download_url")
    val downloadUrl: String? = null,
)

@Serializable
data class VersionDownloadResponse(
    val success: Boolean,
    val message: String = "",
    @SerialName("download_url")
    val downloadUrl: String? = null,
)
