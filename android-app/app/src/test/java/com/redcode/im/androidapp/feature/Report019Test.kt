package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.reports.HttpReportRemoteDataSource
import com.redcode.im.androidapp.data.reports.RemoteReportRepository
import com.redcode.im.androidapp.data.reports.ReportContextAttachment
import com.redcode.im.androidapp.data.reports.ReportContextMessage
import com.redcode.im.androidapp.data.reports.ReportContextOptions
import com.redcode.im.androidapp.data.reports.ReportRepository
import com.redcode.im.androidapp.data.reports.ReportTargetType
import com.redcode.im.androidapp.feature.contacts.ReportContextProvider
import com.redcode.im.androidapp.feature.contacts.ReportViewModel
import com.redcode.im.androidapp.feature.roomprofile.buildReportContextMessages
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.ui.i18n.AppText
import java.time.Instant
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/** 019 FR-033：举报附带最近 20 条聊天记录。 */
@OptIn(ExperimentalCoroutinesApi::class)
class Report019Test {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun includeRecentIsDefaultAndMakesScreenshotsOptional() =
        runTest {
            val repository = RecordingReportRepository()
            val viewModel = ReportViewModel(repository)

            assertTrue(viewModel.uiState.value.includeRecentMessages)
            viewModel.onReasonChange("其他")
            viewModel.onDetailChange("说明")
            assertTrue(viewModel.uiState.value.canSubmit)
            viewModel.submit(ReportTargetType.User, "user-b")
            advanceUntilIdle()

            assertTrue(viewModel.uiState.value.success)
            assertEquals(emptyList<String>(), repository.keys)
            assertEquals(ReportContextOptions(includeRecentMessages = true, roomId = null, contextMessages = null), repository.context)
        }

    @Test
    fun uncheckedStillRequiresScreenshot() =
        runTest {
            val repository = RecordingReportRepository()
            val viewModel = ReportViewModel(repository)
            viewModel.onReasonChange("其他")
            viewModel.onDetailChange("说明")
            viewModel.onIncludeRecentMessagesChange(false)

            assertFalse(viewModel.uiState.value.canSubmit)
            viewModel.submit(ReportTargetType.Room, "room-1")
            advanceUntilIdle()

            assertNull(repository.context)
            assertEquals(AppText.string(R.string.g2_report_add_screenshot), viewModel.uiState.value.errorMessage)
        }

    @Test
    fun clientContextIsPassedWhenProviderReturnsMessages() =
        runTest {
            val repository = RecordingReportRepository()
            val supplied = listOf(ReportContextMessage(messageId = "m1", text = "hola"))
            var asked: Triple<ReportTargetType, String, String?>? = null
            val viewModel =
                ReportViewModel(repository, ReportContextProvider { type, id, room -> asked = Triple(type, id, room); supplied })
            viewModel.onReasonChange("其他")
            viewModel.onDetailChange("说明")
            viewModel.submit(ReportTargetType.Room, "room-1")
            advanceUntilIdle()

            assertEquals(Triple(ReportTargetType.Room, "room-1", "room-1"), asked)
            assertEquals(supplied, repository.context?.contextMessages)
        }

    @Test
    fun noCommonChatAndForbiddenGiveClearMessages() =
        runTest {
            val noChat = ReportViewModel(RecordingReportRepository(NetworkFailure(statusCode = 400, message = "需要截图", code = 42201)))
            noChat.onReasonChange("其他")
            noChat.onDetailChange("说明")
            noChat.submit(ReportTargetType.User, "user-b")
            advanceUntilIdle()
            assertEquals(AppText.string(R.string.v4_019p_report_no_common_chat), noChat.uiState.value.errorMessage)
            assertEquals("说明", noChat.uiState.value.detail)

            val forbidden = ReportViewModel(RecordingReportRepository(NetworkFailure(statusCode = 403, message = "forbidden", code = 40301)))
            forbidden.onReasonChange("其他")
            forbidden.onDetailChange("说明")
            forbidden.submit(ReportTargetType.User, "user-b", contextRoomId = "room-x")
            advanceUntilIdle()
            assertEquals(AppText.string(R.string.v4_019p_report_context_forbidden), forbidden.uiState.value.errorMessage)
        }

    @Test
    fun remoteRepositorySerializesContextFields() =
        runTest {
            val transport = QueueTransport(HttpResponse(200, """{"success":true,"message":"ok","report_id":"r1"}"""), HttpResponse(200, """{"success":true,"message":"ok"}"""))
            val repository =
                RemoteReportRepository(
                    remoteDataSource = HttpReportRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)),
                    session = MutableStateFlow(AuthSession(AuthUser("me", "me", "Me"), TokenPair("t", "r"))),
                )

            repository.submit(
                ReportTargetType.User,
                "user-b",
                " acoso ",
                emptyList(),
                ReportContextOptions(
                    includeRecentMessages = true,
                    roomId = "room-1",
                    contextMessages = listOf(ReportContextMessage(messageId = "m1", senderId = "u1", text = "hola", attachments = listOf(ReportContextAttachment("file", "a.pdf")))),
                ),
            )
            // 未勾选：旧请求体不变；已带的 room_id / context 不发送
            val oldStyle = runCatching { repository.submit(ReportTargetType.User, "user-b", "x", emptyList(), ReportContextOptions(roomId = "room-1")) }.exceptionOrNull()

            assertEquals(
                """{"target_type":"user","target_id":"user-b","content":"acoso","attachment_keys":[],"include_recent_messages":true,"room_id":"room-1",""" +
                    """"context_messages":[{"message_id":"m1","sender_id":"u1","text":"hola","attachments":[{"type":"file","name":"a.pdf"}]}]}""",
                transport.requests[0].body,
            )
            assertTrue(oldStyle is IllegalArgumentException)
            assertEquals(1, transport.requests.size)
        }

    @Test
    fun localContextKeepsLatestTwentyInChronologicalOrder() {
        val messages =
            (1..25).map { index -> message("m$index", index.toLong(), "texto $index") } +
                message("deleted", 30, "borrado", deleted = true) +
                message("pending", 31, "pendiente", status = MessageStatus.Pending) +
                message("system", 32, "sistema", type = "system") +
                message("file", 26, "", parts = listOf(MessagePart(0, MessagePartType.File, attachment = MessageAttachment("k", name = "contrato.pdf"))))

        val context = buildReportContextMessages(messages)

        assertEquals(20, context.size)
        assertEquals("m7", context.first().messageId)
        assertEquals("file", context.last().messageId)
        assertEquals(listOf(ReportContextAttachment("file", "contrato.pdf")), context.last().attachments)
        assertNull(context.last().text)
        assertEquals(Instant.ofEpochSecond(7).toString(), context.first().createdAt)
        val long = buildReportContextMessages(listOf(message("long", 1, "é".repeat(2100))))
        assertEquals(2000, long.single().text?.length)
        // 019 T045：按 Unicode 码点截断（与服务端 `chars().count()` 一致），不切开代理对。
        val emoji = buildReportContextMessages(listOf(message("emoji", 1, "😀".repeat(2100)))).single().text!!
        assertEquals(2000, emoji.codePointCount(0, emoji.length))
        assertFalse(Character.isHighSurrogate(emoji.last()))
    }

    private fun message(
        id: String,
        second: Long,
        text: String,
        deleted: Boolean = false,
        status: MessageStatus = MessageStatus.Sent,
        type: String? = "text",
        parts: List<MessagePart> = emptyList(),
    ) = ChatMessage(
        id = id,
        roomId = "room-1",
        senderId = "u1",
        senderName = "Ana",
        text = text,
        status = status,
        createdAt = Instant.ofEpochSecond(second),
        isDeleted = deleted,
        messageType = type,
        parts = parts,
    )

    private class RecordingReportRepository(private val failure: Throwable? = null) : ReportRepository {
        var keys: List<String>? = null
        var context: ReportContextOptions? = null

        override suspend fun uploadScreenshot(file: AttachmentUploadPayload): String = "reports/mock.png"

        override suspend fun submit(
            targetType: ReportTargetType,
            targetId: String,
            content: String,
            attachmentKeys: List<String>,
            context: ReportContextOptions,
        ): String {
            failure?.let { throw it }
            keys = attachmentKeys
            this.context = context
            return "ok"
        }
    }

    private class QueueTransport(vararg responses: HttpResponse) : HttpTransport {
        private val responses = ArrayDeque(responses.toList())
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return responses.removeFirst()
        }
    }
}
