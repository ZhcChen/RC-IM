package com.redcode.im.androidapp.data.version

interface VersionRemoteDataSource {
    suspend fun latest(currentVersion: String): LatestVersionResponse

    suspend fun latestDownloadUrl(): LatestVersionDownloadResponse

    suspend fun downloadVersion(versionId: String): VersionDownloadResponse
}
