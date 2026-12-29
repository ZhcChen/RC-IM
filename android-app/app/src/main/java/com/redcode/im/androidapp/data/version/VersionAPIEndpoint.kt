package com.redcode.im.androidapp.data.version

import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod

object VersionAPIEndpoint {
    private const val PLATFORM = "android"
    /** 官网/后台分发渠道；Google Play 渠道包使用 `google-play`（见 UpdateDistribution）。 */
    const val DEFAULT_CHANNEL = "stable"

    fun latest(
        currentVersion: String,
        channel: String = DEFAULT_CHANNEL,
    ): APIEndpoint =
        APIEndpoint(
            method = HTTPMethod.GET,
            path = "/versions/latest",
            queryParams =
                mapOf(
                    "platform" to PLATFORM,
                    "channel" to channel,
                    "current_version" to currentVersion,
                ),
        )

    fun latestDownloadUrl(
        expiresInSeconds: Long = DEFAULT_EXPIRES_SECONDS,
        channel: String = DEFAULT_CHANNEL,
    ): APIEndpoint =
        APIEndpoint(
            method = HTTPMethod.GET,
            path = "/versions/latest/download-url",
            queryParams =
                mapOf(
                    "platform" to PLATFORM,
                    "channel" to channel,
                    "expires_in_seconds" to expiresInSeconds.toString(),
                ),
        )

    fun downloadVersion(versionId: String, expiresInSeconds: Long = DEFAULT_EXPIRES_SECONDS): APIEndpoint =
        APIEndpoint(
            method = HTTPMethod.GET,
            path = "/versions/download",
            queryParams =
                mapOf(
                    "id" to versionId,
                    "expires_in_seconds" to expiresInSeconds.toString(),
                ),
        )

    private const val DEFAULT_EXPIRES_SECONDS = 3600L
}
