package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.feedback.FeedbackAttachmentCommitResponse
import com.redcode.im.androidapp.data.feedback.FeedbackAttachmentPurpose
import com.redcode.im.androidapp.data.feedback.FeedbackAttachmentSignatureRequest
import com.redcode.im.androidapp.data.feedback.FeedbackAttachmentSignatureResponse
import com.redcode.im.androidapp.data.feedback.FeedbackCategory
import com.redcode.im.androidapp.data.feedback.FeedbackClientInfoBuilder
import com.redcode.im.androidapp.data.feedback.FeedbackDirectUploadSignature
import com.redcode.im.androidapp.data.feedback.FeedbackLimits
import com.redcode.im.androidapp.data.feedback.FeedbackPayload
import com.redcode.im.androidapp.data.feedback.FeedbackRemoteDataSource
import com.redcode.im.androidapp.data.feedback.InMemoryFeedbackRepository
import com.redcode.im.androidapp.data.feedback.RemoteFeedbackRepository
import com.redcode.im.androidapp.data.feedback.SubmitFeedbackRequest
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class FeedbackRepositoryTest {
    @Test
    fun remoteSubmit_sendsCategoryFieldAndUsesSessionToken() =
        runTest {
            val remote = RecordingFeedbackRemoteDataSource()
            val repository = RemoteFeedbackRepository(remoteDataSource = remote, session = MutableStateFlow(session()))

            val message =
                repository.submit(
                    FeedbackPayload(
                        category = FeedbackCategory.Feature,
                        content = " 支持深色模式 ",
                        contact = "tester@example.com",
                        attachmentKeys = listOf("k1", "k1", " ", "k2", "k3", "k4", "k5"),
                        diagnosticLogKey = "log",
                    ),
                )

            assertEquals("ok", message)
            assertEquals("access-token", remote.lastToken)
            val request = remote.lastRequest!!
            // 019 起分类走独立字段，正文不再带前缀。
            assertEquals("支持深色模式", request.content)
            assertEquals("feature", request.category)
            assertEquals("tester@example.com", request.contact)
            assertEquals(listOf("k1", "k2", "k3", "k4"), request.attachmentKeys)
            assertEquals("log", request.diagnosticLogKey)
        }

    @Test
    fun upload_signsWithSha256ThenUploadsAndCommits() =
        runTest {
            val remote = RecordingFeedbackRemoteDataSource()
            val repository = RemoteFeedbackRepository(remote, MutableStateFlow(session()))
            val bytes = "hello".toByteArray()

            val key = repository.uploadAttachment(FeedbackAttachmentPurpose.DiagnosticLog, bytes, "text/plain")

            assertEquals("feedbacks/u/log.txt", key)
            val sign = remote.lastSignature!!
            assertEquals("diagnostic_log", sign.purpose)
            assertEquals("text/plain", sign.contentType)
            assertEquals(5L, sign.fileSize)
            assertEquals("2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824", sign.hashValue)
            assertEquals(2, sign.hashAlg)
            assertEquals(listOf("upload:text/plain:5", "commit:feedbacks/u/log.txt"), remote.calls)
        }

    @Test
    fun upload_rejectsOversizedBeforeAnyRequestAndWrapsStorageFailure() =
        runTest {
            val remote = RecordingFeedbackRemoteDataSource()
            val repository = RemoteFeedbackRepository(remote, MutableStateFlow(session()))
            assertThrows(IllegalArgumentException::class.java) {
                kotlinx.coroutines.runBlocking { repository.uploadAttachment(FeedbackAttachmentPurpose.DiagnosticLog, ByteArray(5 * 1024 * 1024 + 1), "text/plain") }
            }
            assertEquals(null, remote.lastSignature)

            remote.failUpload = true
            val error =
                assertThrows(IllegalStateException::class.java) {
                    kotlinx.coroutines.runBlocking { repository.uploadAttachment(FeedbackAttachmentPurpose.Screenshot, ByteArray(3), "image/png") }
                }
            assertEquals("附件上传失败，请检查网络后重试", error.message)
            assertTrue(remote.calls.none { it.startsWith("commit") })
        }

    @Test
    fun remoteSubmit_requiresLogin() =
        runTest {
            val repository = RemoteFeedbackRepository(remoteDataSource = RecordingFeedbackRemoteDataSource(), session = MutableStateFlow(null))

            val error =
                assertThrows(IllegalStateException::class.java) {
                    kotlinx.coroutines.runBlocking { repository.submit(FeedbackPayload(FeedbackCategory.Experience, "内容")) }
                }

            assertEquals("请先登录", error.message)
        }

    @Test
    fun remoteSubmit_rejectsBlankOrOversizedContent() =
        runTest {
            val repository = RemoteFeedbackRepository(remoteDataSource = RecordingFeedbackRemoteDataSource(), session = MutableStateFlow(session()))

            val blankError =
                assertThrows(IllegalArgumentException::class.java) {
                    kotlinx.coroutines.runBlocking { repository.submit(FeedbackPayload(FeedbackCategory.Experience, "   ")) }
                }
            assertEquals("反馈内容不能为空", blankError.message)

            val oversizedError =
                assertThrows(IllegalArgumentException::class.java) {
                    kotlinx.coroutines.runBlocking { repository.submit(FeedbackPayload(FeedbackCategory.Experience, "a".repeat(FeedbackLimits.MAX_CONTENT_LENGTH + 1))) }
                }
            assertEquals("反馈内容不能超过 1000 字", oversizedError.message)
        }

    @Test
    fun inMemorySubmit_recordsNormalizedSubmission() =
        runTest {
            val repository = InMemoryFeedbackRepository()

            val message = repository.submit(FeedbackPayload(FeedbackCategory.Performance, " 消息列表卡顿 ", "  "))

            assertEquals("反馈提交成功，感谢您的支持！", message)
            val submission = repository.submissions.single()
            assertEquals(FeedbackCategory.Performance, submission.category)
            assertEquals("消息列表卡顿", submission.content)
            assertEquals(null, submission.contact)
        }

    @Test
    fun clientInfo_hasSixBoundedFieldsWithoutIdentity() {
        val info = FeedbackClientInfoBuilder.build("4.2.0", 420, "15", 35, "Google", "Pixel 8 Pro", "wifi")
        assertEquals("4.2.0", info.appVersion)
        assertEquals("420", info.build)
        assertEquals("android", info.platform)
        assertEquals("Android 15 (SDK 35)", info.os)
        assertEquals("Google Pixel 8 Pro", info.model)
        assertEquals("wifi", info.network)
        val long = FeedbackClientInfoBuilder.build("v".repeat(300), 1, "x", 1, "unknown", "m".repeat(300), "cellular")
        assertEquals(128, long.appVersion.length)
        assertEquals(128, long.model.length)
    }

    private fun session(): AuthSession =
        AuthSession(
            user = AuthUser(id = "user-1", accountName = "tester", displayName = "Tester"),
            tokens = TokenPair(accessToken = "access-token", refreshToken = "refresh-token"),
        )

    private class RecordingFeedbackRemoteDataSource : FeedbackRemoteDataSource {
        var lastToken: String? = null
        var lastRequest: SubmitFeedbackRequest? = null
        var lastSignature: FeedbackAttachmentSignatureRequest? = null
        var failUpload = false
        val calls = mutableListOf<String>()

        override suspend fun submit(token: String, request: SubmitFeedbackRequest): String {
            lastToken = token
            lastRequest = request
            return "ok"
        }

        override suspend fun requestAttachmentSignature(token: String, request: FeedbackAttachmentSignatureRequest): FeedbackAttachmentSignatureResponse {
            lastSignature = request
            val key = if (request.purpose == "diagnostic_log") "feedbacks/u/log.txt" else "feedbacks/u/shot.png"
            return FeedbackAttachmentSignatureResponse(success = true, key = key, signature = FeedbackDirectUploadSignature(url = "https://cos.example.com/$key"))
        }

        override suspend fun uploadAttachment(signature: FeedbackDirectUploadSignature, bytes: ByteArray, contentType: String) {
            if (failUpload) throw RuntimeException("<Error>AccessDenied</Error>")
            calls += "upload:$contentType:${bytes.size}"
        }

        override suspend fun commitAttachment(token: String, key: String): FeedbackAttachmentCommitResponse {
            calls += "commit:$key"
            return FeedbackAttachmentCommitResponse(success = true, key = key)
        }
    }
}
