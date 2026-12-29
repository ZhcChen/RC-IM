package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.uploads.HttpUploadPolicyRemoteDataSource
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.RecordingTransport
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Test

class HttpUploadPolicyRemoteDataSourceTest {
    @Test
    fun getUploadPolicy_requestsPolicyEndpointAndMapsLimits() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(
                        200,
                        """
                        {
                          "version": "builtin-v1",
                          "max_total_size_mb": 100,
                          "max_attachments_per_message": 10,
                          "max_size_mb_by_part_type": {
                            "image": 5,
                            "video": 100,
                            "audio": 20,
                            "file": 50
                          },
                          "mime_by_part_type": {
                            "image": ["image/jpeg", "image/png"],
                            "video": ["video/mp4"],
                            "audio": ["audio/mp4"],
                            "file": ["application/pdf"]
                          },
                          "mime_whitelist": ["image/jpeg", "image/png", "video/mp4", "audio/mp4", "application/pdf"],
                          "audio_only": {
                            "enabled": true,
                            "force_single_attachment": true,
                            "allow_text": false
                          }
                        }
                        """.trimIndent(),
                    ),
                )
            val dataSource = HttpUploadPolicyRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val policy = dataSource.getUploadPolicy()

            assertEquals(HTTPMethod.GET, transport.lastRequest.method)
            assertEquals("http://10.0.2.2:8010/system/upload-policy", transport.lastRequest.url)
            assertEquals("builtin-v1", policy.version)
            assertEquals(100, policy.maxTotalSizeMb)
            assertEquals(10, policy.maxAttachmentsPerMessage)
            assertEquals(5 * 1024 * 1024L, policy.maxSizeBytes("image"))
            assertEquals(true, policy.isMimeAllowed("image", "image/jpeg"))
            assertEquals(false, policy.isMimeAllowed("image", "text/plain"))
            assertEquals(true, policy.audioOnly.forceSingleAttachment)
        }

    @Test
    fun getUploadPolicy_sendsBearerTokenBecauseTheRouteIsAuthenticated() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, "{}"))
            HttpUploadPolicyRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)) { "tok-123" }.getUploadPolicy()
            assertEquals("Bearer tok-123", transport.lastRequest.headers["Authorization"])
        }
}
