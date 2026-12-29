package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.data.version.BackendAppVersion
import com.redcode.im.androidapp.data.version.LatestVersionDownloadResponse
import com.redcode.im.androidapp.data.version.LatestVersionResponse
import com.redcode.im.androidapp.data.version.RemoteVersionRepository
import com.redcode.im.androidapp.data.version.VersionDownloadResponse
import com.redcode.im.androidapp.data.version.VersionCheckResult
import com.redcode.im.androidapp.data.version.VersionRemoteDataSource
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class VersionRepositoryTest {
    @Test
    fun checkLatest_mapsUpdateAvailable() =
        runTest {
            val remote = RecordingVersionRemoteDataSource(hasUpdate = true, mandatory = false)
            val repository = RemoteVersionRepository(remote)

            val result = repository.checkLatest("2.0.0")

            val update = result as VersionCheckResult.UpdateAvailable
            assertEquals("2.1.0", update.latest.version)
            assertEquals(false, update.latest.mandatory)
            assertEquals("2026-08-10 版本说明", update.latest.releaseNotes)
        }

    @Test
    fun checkLatest_mapsUpToDateWhenNoVersion() =
        runTest {
            val remote = RecordingVersionRemoteDataSource(hasUpdate = false)
            val repository = RemoteVersionRepository(remote)

            val result = repository.checkLatest("2.0.0")

            assertEquals(VersionCheckResult.UpToDate("2.0.0"), result)
        }

    @Test
    fun checkLatest_requiresCurrentVersion() =
        runTest {
            val repository = RemoteVersionRepository(RecordingVersionRemoteDataSource(hasUpdate = false))

            val error =
                assertThrows(IllegalArgumentException::class.java) {
                    kotlinx.coroutines.runBlocking { repository.checkLatest("  ") }
                }

            assertEquals("当前版本不能为空", error.message)
        }

    @Test
    fun downloadLatest_returnsUrl() =
        runTest {
            val remote = RecordingVersionRemoteDataSource(hasUpdate = true)
            remote.downloadResponse =
                LatestVersionDownloadResponse(
                    success = true,
                    message = "ok",
                    downloadUrl = "https://storage.test/releases/android.apk",
                )
            val repository = RemoteVersionRepository(remote)

            val url = repository.downloadLatest()

            assertEquals("https://storage.test/releases/android.apk", url)
        }

    @Test
    fun downloadLatest_rejectsUnsuccessfulResponse() =
        runTest {
            val remote = RecordingVersionRemoteDataSource(hasUpdate = true)
            remote.downloadResponse = LatestVersionDownloadResponse(success = false, message = "暂无可用版本")
            val repository = RemoteVersionRepository(remote)

            val error =
                assertThrows(IllegalArgumentException::class.java) {
                    kotlinx.coroutines.runBlocking { repository.downloadLatest() }
                }

            assertEquals("暂无可用版本", error.message)
        }

    @Test
    fun downloadVersion_returnsUrl() =
        runTest {
            val remote = RecordingVersionRemoteDataSource(hasUpdate = true)
            remote.versionDownloadResponse =
                VersionDownloadResponse(
                    success = true,
                    message = "ok",
                    downloadUrl = "https://storage.test/releases/version-1.apk",
                )
            val repository = RemoteVersionRepository(remote)

            val url = repository.downloadVersion("version-1")

            assertEquals("https://storage.test/releases/version-1.apk", url)
            assertEquals("version-1", remote.lastVersionId)
        }

    @Test
    fun downloadVersion_rejectsUnsuccessfulAndBlankId() =
        runTest {
            val remote = RecordingVersionRemoteDataSource(hasUpdate = true)
            val repository = RemoteVersionRepository(remote)

            val blankError =
                assertThrows(IllegalArgumentException::class.java) {
                    kotlinx.coroutines.runBlocking { repository.downloadVersion(" ") }
                }
            assertEquals("版本 ID 不能为空", blankError.message)

            remote.versionDownloadResponse =
                VersionDownloadResponse(success = false, message = "版本不存在")
            val failureError =
                assertThrows(IllegalArgumentException::class.java) {
                    kotlinx.coroutines.runBlocking { repository.downloadVersion("version-1") }
                }
            assertEquals("版本不存在", failureError.message)
        }

    private class RecordingVersionRemoteDataSource(
        private val hasUpdate: Boolean,
        private val mandatory: Boolean = false,
    ) : VersionRemoteDataSource {
        var downloadResponse =
            LatestVersionDownloadResponse(
                success = true,
                message = "ok",
                downloadUrl = "https://storage.test/releases/android.apk",
            )
        var versionDownloadResponse =
            VersionDownloadResponse(
                success = true,
                message = "ok",
                downloadUrl = "https://storage.test/releases/android.apk",
            )
        var lastVersionId = ""

        override suspend fun latest(currentVersion: String): LatestVersionResponse =
            LatestVersionResponse(
                hasUpdate = hasUpdate,
                currentVersion = currentVersion,
                version =
                    if (hasUpdate) {
                        BackendAppVersion(
                            id = "version-1",
                            platform = "android",
                            version = "2.1.0",
                            buildNumber = 21,
                            channel = "stable",
                            downloadKey = "releases/android/stable/2.1.0.apk",
                            releaseNotes = "2026-08-10 版本说明",
                            mandatory = mandatory,
                            isActive = true,
                        )
                    } else {
                        null
                    },
            )

        override suspend fun latestDownloadUrl(): LatestVersionDownloadResponse = downloadResponse

        override suspend fun downloadVersion(versionId: String): VersionDownloadResponse {
            lastVersionId = versionId
            return versionDownloadResponse
        }
    }
}
