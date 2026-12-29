package com.redcode.im.androidapp.data.version

import com.redcode.im.androidapp.network.APIClient

class HttpVersionRemoteDataSource(
    private val apiClient: APIClient,
    /** `/versions/latest` 的 channel；Play 渠道包传 `google-play`。 */
    private val channel: String = VersionAPIEndpoint.DEFAULT_CHANNEL,
) : VersionRemoteDataSource {
    override suspend fun latest(currentVersion: String): LatestVersionResponse =
        apiClient.get(VersionAPIEndpoint.latest(currentVersion, channel))

    override suspend fun latestDownloadUrl(): LatestVersionDownloadResponse =
        apiClient.get(VersionAPIEndpoint.latestDownloadUrl(channel = channel))

    override suspend fun downloadVersion(versionId: String): VersionDownloadResponse =
        apiClient.get(VersionAPIEndpoint.downloadVersion(versionId))
}
