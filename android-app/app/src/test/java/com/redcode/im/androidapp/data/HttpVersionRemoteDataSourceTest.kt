package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.version.HttpVersionRemoteDataSource
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.RecordingTransport
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Test

class HttpVersionRemoteDataSourceTest {
    @Test
    fun latest_requestsPlatformChannelAndCurrentVersion() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, """{"has_update":false,"current_version":"2.0.0","version":null}"""))
            val dataSource = HttpVersionRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val response = dataSource.latest("2.0.0")

            assertEquals(false, response.hasUpdate)
            assertEquals("2.0.0", response.currentVersion)
            assertEquals(HTTPMethod.GET, transport.lastRequest.method)
            assertEquals(
                "http://10.0.2.2:8010/versions/latest?platform=android&channel=stable&current_version=2.0.0",
                transport.lastRequest.url,
            )
        }

    @Test
    fun latest_usesConfiguredChannelForGooglePlayBuilds() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, """{"has_update":false,"current_version":"2.0.0","version":null}"""))
            val dataSource =
                HttpVersionRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport), channel = "google-play")

            val response = dataSource.latest("2.0.0")

            assertEquals(null, response.version)
            assertEquals(
                "http://10.0.2.2:8010/versions/latest?platform=android&channel=google-play&current_version=2.0.0",
                transport.lastRequest.url,
            )
        }

    @Test
    fun latest_decodesVersionInfo() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(
                        200,
                        """
                        {
                          "has_update": true,
                          "current_version": "2.0.0",
                          "version": {
                            "id": "version-1",
                            "platform": "android",
                            "version": "2.1.0",
                            "build_number": 21,
                            "channel": "stable",
                            "download_key": "releases/android/stable/2.1.0.apk",
                            "file_size": 12345,
                            "release_notes": "修复已知问题",
                            "mandatory": true,
                            "is_active": true,
                            "created_at": "2026-08-10T00:00:00Z",
                            "updated_at": "2026-08-10T00:00:00Z"
                          }
                        }
                        """.trimIndent(),
                    ),
                )
            val dataSource = HttpVersionRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val response = dataSource.latest("2.0.0")
            val version = response.version!!

            assertEquals(true, response.hasUpdate)
            assertEquals("2.1.0", version.version)
            assertEquals(21, version.buildNumber)
            assertEquals(true, version.mandatory)
            assertEquals("修复已知问题", version.releaseNotes)
        }

    @Test
    fun latestDownloadUrl_requestsExpiryAndReturnsUrl() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(
                        200,
                        """{"success":true,"message":"生成下载链接成功","download_url":"https://storage.test/releases/android.apk"}""",
                    ),
                )
            val dataSource = HttpVersionRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val response = dataSource.latestDownloadUrl()

            assertEquals("https://storage.test/releases/android.apk", response.downloadUrl)
            assertEquals(
                "http://10.0.2.2:8010/versions/latest/download-url?platform=android&channel=stable&expires_in_seconds=3600",
                transport.lastRequest.url,
            )
        }

    @Test
    fun downloadVersion_requestsSpecificVersionAndReturnsUrl() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(
                        200,
                        """{"success":true,"message":"生成下载链接成功","download_url":"https://storage.test/releases/version-1.apk"}""",
                    ),
                )
            val dataSource = HttpVersionRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val response = dataSource.downloadVersion("version-1")

            assertEquals("https://storage.test/releases/version-1.apk", response.downloadUrl)
            assertEquals(
                "http://10.0.2.2:8010/versions/download?id=version-1&expires_in_seconds=3600",
                transport.lastRequest.url,
            )
        }
}
