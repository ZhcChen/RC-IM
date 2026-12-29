package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.feedback.FeedbackAttachmentSignatureRequest
import com.redcode.im.androidapp.data.feedback.FeedbackClientInfo
import com.redcode.im.androidapp.data.feedback.HttpFeedbackRemoteDataSource
import com.redcode.im.androidapp.data.feedback.SubmitFeedbackRequest
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.RecordingTransport
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Test

class HttpFeedbackRemoteDataSourceTest {
    @Test
    fun submit_postsContentAndContactWithBearerToken() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, """{"success":true,"message":"反馈提交成功，感谢您的支持！"}"""))
            val dataSource = HttpFeedbackRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val message = dataSource.submit("access-token", SubmitFeedbackRequest(content = "登录页按钮看不清", contact = "tester@example.com", category = "experience"))

            assertEquals("反馈提交成功，感谢您的支持！", message)
            assertEquals(HTTPMethod.POST, transport.lastRequest.method)
            assertEquals("http://10.0.2.2:8010/feedbacks", transport.lastRequest.url)
            assertEquals("Bearer access-token", transport.lastRequest.headers["Authorization"])
            assertEquals(
                """{"content":"登录页按钮看不清","contact":"tester@example.com","category":"experience"}""",
                transport.lastRequest.body,
            )
        }

    @Test
    fun submit_encodesAttachmentsLogAndExactlySixClientInfoFields() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, """{"success":true,"message":"ok","feedback_id":"f1"}"""))
            val dataSource = HttpFeedbackRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            dataSource.submit(
                "t",
                SubmitFeedbackRequest(
                    content = "卡顿",
                    category = "performance",
                    attachmentKeys = listOf("feedbacks/u/1/shot_a.png"),
                    diagnosticLogKey = "feedbacks/u/1/log_a.txt",
                    clientInfo = FeedbackClientInfo("4.2.0", "420", "android", "Android 15 (SDK 35)", "Google Pixel 8 Pro", "wifi"),
                ),
            )

            val body = Json.parseToJsonElement(transport.lastRequest.body!!).jsonObject
            assertEquals(setOf("content", "category", "attachment_keys", "diagnostic_log_key", "client_info"), body.keys)
            assertEquals(setOf("app_version", "build", "platform", "os", "model", "network"), body["client_info"]!!.jsonObject.keys)
        }

    @Test
    fun submit_omitsBlankContactAsNull() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, """{"success":true,"message":"ok"}"""))
            val dataSource = HttpFeedbackRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            dataSource.submit("access-token", SubmitFeedbackRequest(content = "内容", contact = "   "))

            assertEquals("""{"content":"内容"}""", transport.lastRequest.body)
        }

    @Test
    fun signature_sendsPurposeSizeAndSha256() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, """{"success":true,"key":"feedbacks/u/1/shot.png","signature":{"url":"https://cos.example.com/x","method":"PUT","headers":{"Content-Type":"image/png"}}}"""))
            val dataSource = HttpFeedbackRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val response = dataSource.requestAttachmentSignature("t", FeedbackAttachmentSignatureRequest("screenshot", "image/png", 12, "ab".repeat(32), 2))

            assertEquals("http://10.0.2.2:8010/feedbacks/attachments/signature", transport.lastRequest.url)
            assertEquals(
                """{"purpose":"screenshot","content_type":"image/png","file_size":12,"hash_value":"${"ab".repeat(32)}","hash_alg":2}""",
                transport.lastRequest.body,
            )
            assertEquals("feedbacks/u/1/shot.png", response.key)
            assertEquals("https://cos.example.com/x", response.signature?.url)
        }

    @Test
    fun submit_rejectsUnsuccessfulResponse() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, """{"success":false,"message":"反馈内容不能为空"}"""))
            val dataSource = HttpFeedbackRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val error =
                assertThrows(IllegalArgumentException::class.java) {
                    kotlinx.coroutines.runBlocking { dataSource.submit("access-token", SubmitFeedbackRequest(content = "内容")) }
                }

            assertEquals("反馈内容不能为空", error.message)
        }
}
