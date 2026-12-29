package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.reports.HttpReportRemoteDataSource
import com.redcode.im.androidapp.data.reports.RemoteReportRepository
import com.redcode.im.androidapp.data.reports.ReportTargetType
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class RemoteReportRepositoryTest {
    @Test
    fun uploadAndSubmitReport_usesSignedDirectUploadWithBearerToken() =
        runTest {
            val key = "reports/user-me/20260810/abcdef1234567890.png"
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        {
                          "success":true,
                          "message":"ok",
                          "key":"$key",
                          "signature":{
                            "url":"http://127.0.0.1:19080/reports/$key",
                            "method":"PUT",
                            "headers":{"X-Mock":"1"}
                          }
                        }
                        """.trimIndent(),
                    ),
                    HttpResponse(200, "uploaded"),
                    HttpResponse(200, """{"success":true,"message":"committed"}"""),
                    HttpResponse(200, """{"success":true,"message":"举报已提交，感谢你的反馈","report_id":"report-1"}"""),
                )
            val repository =
                RemoteReportRepository(
                    remoteDataSource = HttpReportRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)),
                    session = MutableStateFlow(session()),
                )
            val bytes = "screenshot".encodeToByteArray()

            val uploadedKey =
                repository.uploadScreenshot(
                    AttachmentUploadPayload(
                        bytes = bytes,
                        fileName = "proof.png",
                        mime = "image/png",
                        size = bytes.size.toLong(),
                    ),
                )
            val message =
                repository.submit(
                    targetType = ReportTargetType.User,
                    targetId = "user-b",
                    content = " 骚扰信息 ",
                    attachmentKeys = listOf(uploadedKey),
                )

            assertEquals(key, uploadedKey)
            assertEquals("举报已提交，感谢你的反馈", message)
            assertEquals("""{"filename":"proof.png","content_type":"image/png","file_size":10}""", transport.requests[0].body)
            assertEquals(HTTPMethod.PUT, transport.requests[1].method)
            assertEquals("http://127.0.0.1:19080/reports/$key", transport.requests[1].url)
            assertEquals("1", transport.requests[1].headers["X-Mock"])
            assertEquals(bytes.toList(), transport.requests[1].bodyBytes?.toList())
            assertEquals("""{"key":"$key","file_size":10}""", transport.requests[2].body)
            assertEquals(
                """{"target_type":"user","target_id":"user-b","content":"骚扰信息","attachment_keys":["$key"]}""",
                transport.requests[3].body,
            )
            assertTrue(
                transport.requests.filterIndexed { index, _ -> index != 1 }
                    .all { it.headers["Authorization"] == "Bearer access-token" },
            )
        }

    @Test
    fun reportRepository_rejectsBlankContentOrMissingScreenshots() =
        runTest {
            val transport = QueueTransport()
            val repository =
                RemoteReportRepository(
                    remoteDataSource = HttpReportRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)),
                    session = MutableStateFlow(session()),
                )

            val blankError =
                runCatching {
                    repository.submit(ReportTargetType.User, "user-b", "   ", listOf("key"))
                }.exceptionOrNull()
            val missingKeysError =
                runCatching {
                    repository.submit(ReportTargetType.User, "user-b", "内容", emptyList())
                }.exceptionOrNull()

            assertEquals("请填写情况说明", blankError?.message)
            assertEquals("请至少上传一张相关截图", missingKeysError?.message)
            assertEquals(emptyList<HttpRequest>(), transport.requests)
        }

    private fun session(): AuthSession =
        AuthSession(
            user = AuthUser(id = "user-me", accountName = "me", displayName = "Me"),
            tokens = TokenPair(accessToken = "access-token", refreshToken = "refresh-token"),
        )

    private class QueueTransport(
        vararg responses: HttpResponse,
    ) : HttpTransport {
        private val responses = ArrayDeque(responses.toList())
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return responses.removeFirst()
        }
    }
}
