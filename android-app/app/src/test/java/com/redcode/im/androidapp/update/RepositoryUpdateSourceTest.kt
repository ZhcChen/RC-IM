package com.redcode.im.androidapp.update

import com.redcode.im.androidapp.data.version.BackendAppVersion
import com.redcode.im.androidapp.data.version.LatestVersionDownloadResponse
import com.redcode.im.androidapp.data.version.LatestVersionResponse
import com.redcode.im.androidapp.data.version.VersionDownloadResponse
import com.redcode.im.androidapp.data.version.VersionRemoteDataSource
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test

class RepositoryUpdateSourceTest {
    private class FakeRemote(
        var latest: LatestVersionResponse,
        var download: VersionDownloadResponse = VersionDownloadResponse(success = true, downloadUrl = "https://signed.example/a.apk"),
    ) : VersionRemoteDataSource {
        var askedVersion: String? = null
        var downloadId: String? = null

        override suspend fun latest(currentVersion: String): LatestVersionResponse {
            askedVersion = currentVersion
            return latest
        }

        override suspend fun latestDownloadUrl(): LatestVersionDownloadResponse = error("unused")

        override suspend fun downloadVersion(versionId: String): VersionDownloadResponse {
            downloadId = versionId
            return download
        }
    }

    private fun backend(
        build: Int = 91,
        checksum: String? = "ABC123",
    ) = BackendAppVersion(
        id = "v1",
        version = "2.0.90",
        buildNumber = build,
        checksum = checksum,
        fileSize = 1234,
        downloadUrl = "https://cos.example/raw.apk",
        releaseNotes = "fixes",
        mandatory = true,
    )

    @Test
    fun mapsFieldsAndIgnoresHasUpdateFlag() =
        runBlocking {
            // 服务端说 has_update=false，但仍应把 version 交给控制器自行对比。
            val remote = FakeRemote(LatestVersionResponse(hasUpdate = false, version = backend()))
            val info = RepositoryUpdateSource(remote, "2.0.89").fetchLatest()!!
            assertEquals("2.0.89", remote.askedVersion)
            assertEquals(91L, info.buildNumber)
            assertTrue(info.mandatory)
            assertEquals("ABC123", info.checksum)
            assertEquals(1234L, info.fileSize)
            assertEquals("fixes", info.releaseNotes)
        }

    @Test
    fun blankChecksumBecomesNull() =
        runBlocking {
            val remote = FakeRemote(LatestVersionResponse(version = backend(checksum = "  ")))
            assertNull(RepositoryUpdateSource(remote, "2.0.89").fetchLatest()!!.checksum)
        }

    @Test
    fun noVersionMeansNothingToUpdate() =
        runBlocking {
            val remote = FakeRemote(LatestVersionResponse(hasUpdate = true, version = null))
            assertNull(RepositoryUpdateSource(remote, "2.0.89").fetchLatest())
        }

    @Test
    fun resolvesSignedUrlViaDownloadEndpoint() =
        runBlocking {
            val remote = FakeRemote(LatestVersionResponse(version = backend()))
            val source = RepositoryUpdateSource(remote, "2.0.89")
            val url = source.resolveDownloadUrl(source.fetchLatest()!!)
            assertEquals("https://signed.example/a.apk", url)
            assertEquals("v1", remote.downloadId)
        }

    @Test
    fun failedOrEmptyDownloadResponseThrows() =
        runBlocking {
            val remote = FakeRemote(LatestVersionResponse(version = backend()))
            val source = RepositoryUpdateSource(remote, "2.0.89")
            val info = source.fetchLatest()!!

            remote.download = VersionDownloadResponse(success = false, message = "denied")
            try {
                source.resolveDownloadUrl(info)
                fail()
            } catch (error: IllegalArgumentException) {
                assertEquals("denied", error.message)
            }
            remote.download = VersionDownloadResponse(success = true, downloadUrl = " ")
            try {
                source.resolveDownloadUrl(info)
                fail()
            } catch (error: IllegalStateException) {
                assertFalse(error.message.isNullOrBlank())
            }
        }
}
