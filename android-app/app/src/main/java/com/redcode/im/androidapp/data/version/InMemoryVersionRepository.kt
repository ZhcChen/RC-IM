package com.redcode.im.androidapp.data.version

class InMemoryVersionRepository(
    private var checkResult: VersionCheckResult = VersionCheckResult.UpToDate("2.0.0"),
    private var downloadResult: String = "https://example.invalid/redcode-im.apk",
) : VersionRepository {
    override suspend fun checkLatest(currentVersion: String): VersionCheckResult = checkResult

    override suspend fun downloadLatest(): String = downloadResult

    override suspend fun downloadVersion(versionId: String): String = downloadResult

    fun setCheckResult(result: VersionCheckResult) {
        checkResult = result
    }

    fun setDownloadResult(url: String) {
        downloadResult = url
    }
}
