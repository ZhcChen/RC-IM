package com.redcode.im.androidapp.persistence

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.AttachmentUploadProtection
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatMessageQuote
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.MessageDeletedReason
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.FriendRequestStatus
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageReactionSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.MessageSystemEvent
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.core.model.friendRemarkMap
import com.redcode.im.androidapp.core.model.retainedNoticeFor
import com.redcode.im.androidapp.core.model.VideoThumbnailPayload
import com.redcode.im.androidapp.data.chat.BackendMessageAttachment
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.data.chat.BackendChatFoldersResponse
import com.redcode.im.androidapp.data.chat.BackendChatMessagePreview
import com.redcode.im.androidapp.data.chat.BackendChatSummary
import com.redcode.im.androidapp.data.chat.BackendMessagePart
import com.redcode.im.androidapp.data.chat.BackendUnreadCount
import com.redcode.im.androidapp.data.chat.ChatRemoteDataSource
import com.redcode.im.androidapp.data.chat.DirectUploadSignature
import com.redcode.im.androidapp.data.chat.MessageAttachmentCommitResponse
import com.redcode.im.androidapp.data.chat.MessageAttachmentSignatureResponse
import com.redcode.im.androidapp.data.chat.PendingAcceptanceResult
import com.redcode.im.androidapp.data.chat.PendingAttachmentAcceptanceUnknownException
import com.redcode.im.androidapp.data.chat.PendingAttachmentReconciliation
import com.redcode.im.androidapp.data.chat.toWireName
import com.redcode.im.androidapp.e2ee.E2eeMessageSource
import com.redcode.im.androidapp.e2ee.IncomingChatMessageResolver
import com.redcode.im.androidapp.e2ee.OutgoingTextMessageRouter
import com.redcode.im.androidapp.e2ee.AttachmentMessageRouter
import com.redcode.im.androidapp.e2ee.PlaintextAttachmentMessageRouter
import com.redcode.im.androidapp.e2ee.E2eeAttachmentPart
import com.redcode.im.androidapp.e2ee.E2eePreparedAttachment
import com.redcode.im.androidapp.data.contacts.BackendFriendInfo
import com.redcode.im.androidapp.data.media.FileResourceCache
import com.redcode.im.androidapp.data.contacts.BackendFriendRequest
import com.redcode.im.androidapp.data.contacts.BackendUser
import com.redcode.im.androidapp.data.contacts.EnsurePrivateChatResponse
import com.redcode.im.androidapp.data.contacts.FriendRemoteDataSource
import java.io.File
import java.nio.file.Files
import java.time.Instant
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.Job
import kotlinx.coroutines.async
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class RoomRepositoryTest {
    @Test fun reconnectMergeKeepsPagedHistoryPendingSendsAndDeduplicates() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        local.appendOlderMessages("room-1", (1..220).map { message("old-$it", it.toLong()) })
        local.appendOlderMessages("room-1", listOf(message("local-pending", 221).copy(status = MessageStatus.Pending)))
        val remote = FakeChatRemoteDataSource()
        // 服务端最新一页（100 条）：old-121～old-219 与 m1；old-220 在离线期间被删除（窗口内本地多余行）。
        remote.latestPage = (121..219).map { backendMessage("old-$it", it.toLong()) } + backendMessage("m1", 1_000_000)
        val repo = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        repo.recoverRecentMessages("room-1")
        repo.recoverRecentMessages("room-1")
        val result = local.messages("room-1").first()
        assertEquals(221, result.size)
        assertEquals(1, result.count { it.id == "m1" })
        assertEquals(MessageStatus.Pending, result.single { it.id == "local-pending" }.status)
        // 窗口之前的已分页历史保留；窗口内服务端不再返回的行以服务端为准删除（019 T045）。
        assertTrue(result.any { it.id == "old-1" })
        assertTrue(result.any { it.id == "old-120" })
        assertFalse(result.any { it.id == "old-220" })
    }

    // region 019 T045：离线对账与保留原文擦除

    private val fullRetention = com.redcode.im.androidapp.data.entitlements.Entitlements(viewRecalled = true, peerHistoryView = true)

    private fun backendMessage(id: String, millis: Long, deleted: Boolean = false, reason: Int? = null, content: String = id) =
        BackendChatMessage(
            id = id,
            roomId = "room-1",
            senderId = "user-1",
            senderNickname = "Alice",
            content = content,
            createdAt = Instant.ofEpochMilli(millis).toString(),
            isDeleted = deleted,
            deletedReason = reason,
        )

    @Test fun reconnectReconcile_shortPageIsWholeHistory_keepsRetainedDeletedRowsAndPending() = runTest {
        val local = RoomChatRepository(FakeChatDao(), entitlements = { fullRetention })
        local.appendOlderMessages("room-1", (1..5).map { message("m$it", it.toLong()) })
        local.appendOlderMessages("room-1", listOf(message("local-x", 6).copy(status = MessageStatus.Failed)))
        val remote = FakeChatRemoteDataSource()
        // m2 离线期间被对方清空（权益者收到 is_deleted=true, deleted_reason=3 带原文）；m4 被他端“仅自己删除”（服务端不再返回）。
        remote.latestPage =
            listOf(
                backendMessage("m1", 1),
                backendMessage("m2", 2, deleted = true, reason = com.redcode.im.androidapp.core.model.MessageDeletedReason.CLEARED, content = "原文"),
                backendMessage("m3", 3),
                backendMessage("m5", 5),
            )
        CachedRemoteChatRepository(remote, MutableStateFlow(session()), local).recoverRecentMessages("room-1")
        val result = local.messages("room-1").first().associateBy { it.id }
        assertEquals(setOf("m1", "m2", "m3", "m5", "local-x"), result.keys)
        assertEquals("原文", result.getValue("m2").retainedText)
        assertEquals(
            com.redcode.im.androidapp.core.model.RetainedNotice.PeerClearedChat,
            result.getValue("m2").retainedNoticeFor(fullRetention),
        )
    }

    @Test fun reconnectReconcile_emptyPage_doesNotDeleteLocalHistory() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        local.appendOlderMessages("room-1", (1..3).map { message("m$it", it.toLong()) })
        val remote = FakeChatRemoteDataSource().apply { latestPage = emptyList() }
        CachedRemoteChatRepository(remote, MutableStateFlow(session()), local).recoverRecentMessages("room-1")
        assertEquals(3, local.messages("room-1").first().size)
    }

    @Test fun refreshChats_truncatesLocalHistoryAtHistoryClearedAndChatDeleted() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        local.appendOlderMessages("room-1", (1..4).map { message("a$it", it * 1000L) })
        local.appendOlderMessages("room-2", (1..4).map { message("b$it", it * 1000L).copy(roomId = "room-2") })
        local.appendOlderMessages("room-2", listOf(message("local-b", 500).copy(roomId = "room-2", status = MessageStatus.Pending)))
        val remote = FakeChatRemoteDataSource()
        remote.chatSummariesOverride =
            listOf(
                BackendChatSummary(roomId = "room-1", roomType = "group", historyClearedAt = Instant.ofEpochMilli(2000).toString()),
                // 删除聊天晚于本地最新消息：本地会话缓存清空（待发送的不动）。
                BackendChatSummary(roomId = "room-2", roomType = "direct", chatDeletedAt = "1970-01-01T00:00:09+00:00", historyClearedAt = "1970-01-01T00:00:01Z"),
            )
        CachedRemoteChatRepository(remote, MutableStateFlow(session()), local).refreshChats()
        assertEquals(listOf("a3", "a4"), local.messages("room-1").first().map { it.id })
        assertEquals(listOf("local-b"), local.messages("room-2").first().map { it.id })
    }

    @Test fun wipeUnentitledRetained_followsCurrentEntitlements_isIdempotent_andResetsSummaryPreview() = runTest {
        var current = fullRetention
        val local = RoomChatRepository(FakeChatDao(), entitlements = { current })
        val image = MessagePart(0, MessagePartType.Image, attachment = MessageAttachment(key = "obj/a.jpg", thumbnailKey = "obj/a_t.jpg"))
        fun retained(id: String, reason: Int, millis: Long) =
            message(id, millis).copy(isDeleted = true, deletedReason = reason, retainedText = "原文-$id", text = "消息已删除", parts = listOf(image))
        val reasons = com.redcode.im.androidapp.core.model.MessageDeletedReason
        local.appendOlderMessages(
            "room-1",
            listOf(retained("recall", reasons.RECALL, 1), retained("cleared", reasons.CLEARED, 2), retained("both", reasons.DELETED_FOR_BOTH, 3)),
        )
        local.upsertSummary(ChatSummary(roomId = "room-1", title = "A", roomType = ChatRoomType.Direct, lastMessagePreview = "原文-cleared", updatedAt = Instant.ofEpochMilli(2), lastMessageId = "cleared"))

        // 全部开通：不擦。
        assertTrue(local.wipeUnentitledRetainedContent(current).isEmpty())
        // 只剩撤回权益：对方清空（3）的保留原文擦除，撤回与为对方删除（任一项即可）保留。
        current = com.redcode.im.androidapp.data.entitlements.Entitlements(viewRecalled = true)
        val wiped = local.wipeUnentitledRetainedContent(current)
        assertEquals(listOf("cleared"), wiped.map { it.id })
        assertEquals(setOf("obj/a.jpg", "obj/a_t.jpg"), retainedAttachmentCacheKeys(wiped))
        val afterFirst = local.messages("room-1").first().associateBy { it.id }
        assertEquals(null, afterFirst.getValue("cleared").retainedText)
        assertTrue(afterFirst.getValue("cleared").parts.isEmpty())
        assertEquals("原文-recall", afterFirst.getValue("recall").retainedText)
        assertFalse(local.findSummary("room-1")!!.lastMessagePreview.contains("原文"))
        // 幂等：再跑一次没有可擦的。
        assertTrue(local.wipeUnentitledRetainedContent(current).isEmpty())
        // 全部到期：剩下的都擦。
        current = com.redcode.im.androidapp.data.entitlements.Entitlements.None
        assertEquals(setOf("recall", "both"), local.wipeUnentitledRetainedContent(current).map { it.id }.toSet())
        assertTrue(local.messages("room-1").first().all { it.retainedText == null && it.parts.isEmpty() })
    }

    @Test fun writes_dropUnentitledRetained_andSyncDoesNotCarryStaleRetainedText() = runTest {
        var current = fullRetention
        val local = RoomChatRepository(FakeChatDao(), entitlements = { current })
        val reasons = com.redcode.im.androidapp.core.model.MessageDeletedReason
        val deleted = message("d1", 1).copy(isDeleted = true, deletedReason = reasons.CLEARED, retainedText = "原文", text = "消息已删除")
        local.upsertMessage(deleted)
        assertEquals("原文", local.findMessage("d1")?.retainedText)
        // 服务端这次不再带原文（权益已在服务端收窄）：不沿用本地残留。
        local.replaceMessages("room-1", listOf(deleted.copy(retainedText = null)))
        assertEquals(null, local.findMessage("d1")?.retainedText)
        assertEquals(reasons.CLEARED, local.findMessage("d1")?.deletedReason)
        // 本地权益未开通：即使服务端带了原文也不落库。
        current = com.redcode.im.androidapp.data.entitlements.Entitlements.None
        local.upsertMessage(deleted)
        assertEquals(null, local.findMessage("d1")?.retainedText)
        local.applyIncomingMessage(deleted.copy(id = "d2"), currentUserId = "me")
        assertEquals(null, local.findMessage("d2")?.retainedText)
    }

    // endregion

    @Test fun reconnectResponseCannotWriteAfterAccountSwitch() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val state = MutableStateFlow<AuthSession?>(session())
        val remote = FakeChatRemoteDataSource()
        remote.beforeLoadMessages = { state.value = session().copy(user = AuthUser("other", "other", "Other")) }
        val repo = CachedRemoteChatRepository(remote, state, local)
        val result = runCatching { repo.recoverRecentMessages("room-1") }
        assertTrue(result.exceptionOrNull() is kotlinx.coroutines.CancellationException)
        assertTrue(local.messages("room-1").first().isEmpty())
    }

    @Test
    fun markReadSkipsUnconfirmedMessagesAndDoesNotRequestWithoutServerCursor() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        val serverId = "00000000-0000-4000-8000-000000000001"
        local.upsertMessage(message(serverId, 1))
        val unconfirmed = listOf(MessageStatus.Pending, MessageStatus.Interrupted, MessageStatus.Failed, MessageStatus.Sent)
        unconfirmed.forEachIndexed { index, status ->
            local.upsertMessage(message("local-$index", (index + 2).toLong()).copy(status = status))
            repository.markRead("room-1")
            assertEquals(serverId, remote.markedReadMessageId)
        }
        // A non-local id alone is not proof that sending has completed.
        local.upsertMessage(message("server-pending", 10).copy(status = MessageStatus.Pending))
        repository.markRead("room-1")
        assertEquals(serverId, remote.markedReadMessageId)
        local.removeMessage(serverId)
        remote.markedReadMessageId = ""
        val callsBefore = remote.tokens.size
        repository.markRead("room-1")
        assertEquals("", remote.markedReadMessageId)
        assertEquals(callsBefore, remote.tokens.size)
    }

    @Test
    fun cancelledRetry_restoresUnknownRecordBeforeReturningCancellation() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        val original = message("local-cancel", 1).copy(status = MessageStatus.Interrupted, senderId = "user-me")
        local.upsertMessage(original)
        val started = CompletableDeferred<Unit>()
        val waiting = CompletableDeferred<Unit>()
        remote.beforeSend = { started.complete(Unit); waiting.await() }
        val pending = async { repository.resendMessage(original.id) }
        started.await()
        assertEquals(MessageStatus.Pending, local.findMessage(original.id)?.status)
        pending.cancelAndJoin()
        assertTrue(pending.isCancelled)
        assertEquals(original, local.findMessage(original.id))
    }
    @Test
    fun accountSwitchDuringUpload_doesNotSendOriginalMessageAsNewAccount() = runTest {
        val file = File.createTempFile("retry-account", ".bin")
        try {
            file.writeBytes("payload".encodeToByteArray())
            val local = RoomChatRepository(FakeChatDao())
            val state = MutableStateFlow(session())
            val remote = FakeChatRemoteDataSource().apply { realUploadSignature = true }
            val repository = CachedRemoteChatRepository(remote, state, local)
            val original = message("local-switch", 12).copy(senderId = "user-me", status = MessageStatus.Interrupted,
                parts = listOf(MessagePart(0, MessagePartType.File,
                    attachment = MessageAttachment("local/file.bin", name = "file.bin", localPath = file.path, uploadProtection = AttachmentUploadProtection.Plaintext))))
            local.upsertMessage(original)
            remote.beforeUpload = { state.value = state.value!!.copy(user = state.value!!.user.copy(id = "other"), tokens = TokenPair("other-token", "other-refresh")) }
            assertTrue(runCatching { repository.resendMessage(original.id) }.isFailure)
            assertEquals(0, remote.richSendCalls)
            assertEquals(original, local.findMessage(original.id))
        } finally { file.delete() }
    }

    @Test
    fun firstUploadRejectsMismatchedSenderWithoutCreatingPending() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)

        assertTrue(runCatching {
            repository.uploadAndSendAttachment("room-1", "other", "Other", AttachmentUploadPayload("file".encodeToByteArray(), "a.bin"), MessagePartType.File)
        }.isFailure)
        assertTrue(local.messages("room-1").first().isEmpty())
        assertTrue(remote.signaturePartTypes.isEmpty())
    }

    @Test
    fun accountSwitchInAcceptanceCallbackDoesNotCreateSummaryOrStartUpload() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val state = MutableStateFlow(session())
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, state, local)
        var accepted = false

        assertTrue(runCatching {
            repository.uploadAndSendAttachmentWithAcceptance(
                "room-1", "user-me", "Me", AttachmentUploadPayload("file".encodeToByteArray(), "a.bin"), MessagePartType.File,
                onPendingAcceptance = { result ->
                    accepted = result is PendingAcceptanceResult.Accepted
                    state.value = session().copy(user = AuthUser("other", "other", "Other"))
                },
            )
        }.isFailure)
        assertTrue(accepted)
        assertTrue(local.chats.first().isEmpty())
        assertTrue(remote.signaturePartTypes.isEmpty())
    }

    @Test
    fun accountSwitchDuringFirstUploadDoesNotRestoreClearedMessages() = runTest {
        for (stage in listOf("signature", "upload", "send")) {
            val local = RoomChatRepository(FakeChatDao())
            val state = MutableStateFlow(session())
            val remote = FakeChatRemoteDataSource().apply { realUploadSignature = true }
            val repository = CachedRemoteChatRepository(remote, state, local)
            val switchAccount: suspend () -> Unit = {
                state.value = session().copy(user = AuthUser("other", "other", "Other"), tokens = TokenPair("other-token", "other-refresh"))
                local.clear()
            }
            when (stage) {
                "signature" -> remote.beforeSignature = switchAccount
                "upload" -> remote.beforeUpload = switchAccount
                else -> remote.beforeRichSend = switchAccount
            }

            assertTrue(runCatching {
                repository.uploadAndSendAttachment("room-1", "user-me", "Me", AttachmentUploadPayload("file".encodeToByteArray(), "a.bin"), MessagePartType.File)
            }.isFailure)
            assertTrue("$stage 不应写回旧消息", local.messages("room-1").first().isEmpty())
            if (stage != "send") assertEquals(0, remote.richSendCalls)
            if (stage != "send") assertTrue(remote.commitKeys.isEmpty())
            assertFalse(remote.tokens.contains("other-token"))
        }
    }

    @Test
    fun retryPersistsEncryptionBeforeUploadAndRejectsPlaintextAfterRestart() = runTest {
        val file = File.createTempFile("retry-protection", ".bin")
        try {
            file.writeBytes("payload".encodeToByteArray())
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource().apply { realUploadSignature = true; failNextUpload = true }
            val original = message("local-protection", 1).copy(
                senderId = "user-me",
                status = MessageStatus.Interrupted,
                parts = listOf(MessagePart(0, MessagePartType.File, attachment = MessageAttachment(
                    "local/file.bin", localPath = file.path, uploadProtection = AttachmentUploadProtection.NotStarted,
                ))),
            )
            local.upsertMessage(original)
            remote.beforeUpload = {
                assertEquals(AttachmentUploadProtection.Encrypted, local.findMessage(original.id)?.parts?.single()?.attachment?.uploadProtection)
            }
            val encrypted = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local, attachmentRouter = CachedRecordingAttachmentRouter())
            assertTrue(runCatching { encrypted.resendMessage(original.id) }.isFailure)
            val failed = local.findMessage(original.id)!!
            assertEquals(AttachmentUploadProtection.Encrypted, failed.parts.single().attachment?.uploadProtection)

            remote.beforeUpload = { error("不能上传明文") }
            val plaintext = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            assertTrue(runCatching { plaintext.resendMessage(original.id) }.isFailure)
            assertEquals(failed, local.findMessage(original.id))
            assertEquals(0, remote.richSendCalls)
            assertEquals(null, remote.uploadedBytes)
        } finally {
            file.delete()
        }
    }

    @Test
    fun legacyAttachmentWithoutProtectionCannotBeRetriedAsPlaintext() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        val original = message("local-legacy", 1).copy(
            senderId = "user-me",
            status = MessageStatus.Failed,
            parts = listOf(MessagePart(0, MessagePartType.File, attachment = MessageAttachment("messages/room-1/files/unknown.bin"))),
        )
        local.upsertMessage(original)

        assertTrue(runCatching { repository.resendMessage(original.id) }.isFailure)
        assertEquals(original, local.findMessage(original.id))
        assertEquals(0, remote.richSendCalls)
    }

    @Test
    fun audioUploadFailureSurvivesRepositoryRecreationAndRetriesOriginalFile() = runTest {
        val file = File.createTempFile("retry-voice", ".m4a")
        try {
            val bytes = "original recording".encodeToByteArray()
            file.writeBytes(bytes)
            val local = RoomChatRepository(FakeChatDao())
            val state = MutableStateFlow(session())
            val remote = FakeChatRemoteDataSource().apply {
                realUploadSignature = true
                failNextUpload = true
            }
            val first = CachedRemoteChatRepository(remote, state, local)
            assertTrue(runCatching {
                first.uploadAndSendAttachment(
                    roomId = "room-1", senderId = "user-me", senderName = "Me",
                    file = AttachmentUploadPayload(
                        bytes = bytes, fileName = "voice.m4a", mime = "audio/mp4",
                        durationMs = 2113, localPath = file.absolutePath,
                    ),
                    type = MessagePartType.Audio, text = "voice caption",
                )
            }.isFailure)
            val failed = local.messages("room-1").first().single()
            assertEquals(MessageStatus.Failed, failed.status)
            assertEquals("voice caption", failed.text)
            assertEquals(listOf(0), failed.parts.map { it.position })
            assertEquals(file.absolutePath, failed.parts.single().attachment?.localPath)
            assertEquals(bytes.toList(), file.readBytes().toList())
            assertEquals(0, remote.richSendCalls)

            val recreated = CachedRemoteChatRepository(remote, state, local)
            val sent = recreated.resendMessage(failed.id)

            assertEquals("m2", sent?.id)
            assertEquals(listOf("audio", "audio"), remote.signaturePartTypes)
            assertEquals(bytes.toList(), remote.uploadedBytes?.toList())
            assertEquals(1, remote.commitKeys.size)
            assertEquals(1, remote.richSendCalls)
            assertEquals("voice caption", remote.lastRichContent)
            assertEquals(MessagePartType.Audio, remote.lastRichParts.single().type)
            assertEquals(listOf(0), remote.lastRichParts.map { it.position })
            assertEquals(2113, remote.lastRichParts.single().attachment?.durationMs)
            assertTrue(remote.lastRichParts.single().attachment?.key?.startsWith("messages/") == true)
            assertEquals(listOf("m2"), local.messages("room-1").first().map { it.id })
            assertEquals(bytes.toList(), file.readBytes().toList())
        } finally {
            file.delete()
        }
    }

    @Test
    fun attachmentRetryPreservesPrunedQuoteAndOriginalRecordOnUploadFailure() = runTest {
        val file = File.createTempFile("retry", ".bin")
        try {
            file.writeBytes("payload".encodeToByteArray())
            val dao = FakeChatDao()
            val local = RoomChatRepository(dao)
            val remote = FakeChatRemoteDataSource().apply { realUploadSignature = true }
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            val original = message("local-attachment", 12).copy(senderId = "user-me", status = MessageStatus.Interrupted,
                quotedMessage = ChatMessageQuote("pruned-quote", "room-1", "peer", "Peer", "snapshot"),
                isEdited = true, editedAt = Instant.ofEpochMilli(10),
                parts = listOf(MessagePart(0, MessagePartType.File,
                    attachment = MessageAttachment("local/file.bin", name = "file.bin", localPath = file.path, uploadProtection = AttachmentUploadProtection.Plaintext))))
            local.upsertMessage(original)
            remote.beforeUpload = {
                assertEquals(original.copy(status = MessageStatus.Pending), local.findMessage(original.id))
            }
            remote.failNextUpload = true
            assertTrue(runCatching { repository.resendMessage(original.id) }.isFailure)
            assertEquals(original, local.findMessage(original.id))
            assertFalse(dao.statusUpdates.contains("Failed"))
            assertEquals(0, remote.richSendCalls)
            repository.resendMessage(original.id)
            assertEquals("pruned-quote", remote.lastQuotedMessageId)
            assertEquals(null, local.findMessage(original.id))
            assertEquals(listOf("m2"), local.messages("room-1").first().map { it.id })

            local.upsertMessage(original)
            remote.failNextFetchChats = true
            assertTrue(runCatching { repository.resendMessage(original.id) }.isFailure)
            assertEquals(null, local.findMessage(original.id))
            assertEquals(listOf("m2"), local.messages("room-1").first().map { it.id })
        } finally { file.delete() }
    }

    @Test
    fun interruptedMessageFromOtherAccountCannotClaimOrSend() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        val other = message("local-other", 1).copy(senderId = "other-account", status = MessageStatus.Interrupted)
        local.upsertMessage(other)
        assertTrue(runCatching { repository.resendMessage(other.id) }.isFailure)
        assertEquals(other, local.findMessage(other.id))
        assertEquals(0, remote.plaintextSendCalls)
        assertEquals(0, remote.richSendCalls)
    }
    @Test
    fun startupRecoveryRunsOnceAndKeepsNewInFlightMessages() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val interrupted = message("local-old", 1).copy(status = MessageStatus.Pending,
            quotedMessage = ChatMessageQuote("quote", "room-1", "peer", "Peer", "quoted"),
            parts = listOf(MessagePart(0, MessagePartType.File,
                attachment = MessageAttachment("local/file", localPath = "/cache/file"))))
        local.upsertMessage(interrupted)
        local.upsertMessage(message("local-failed", 4).copy(status = MessageStatus.Failed))
        local.upsertMessage(message("local-sent", 5))
        local.upsertMessage(message("server-pending", 2).copy(status = MessageStatus.Pending))
        val startup = ProcessStartupRecovery()
        startup.awaitRecovery { local.recoverInterruptedMessages() }
        assertEquals(interrupted.copy(status = MessageStatus.Interrupted), local.findMessage("local-old"))
        assertEquals(MessageStatus.Pending, local.findMessage("server-pending")?.status)
        assertEquals(MessageStatus.Failed, local.findMessage("local-failed")?.status)
        assertEquals(MessageStatus.Sent, local.findMessage("local-sent")?.status)
        local.upsertMessage(message("local-live", 3).copy(status = MessageStatus.Pending))
        startup.awaitRecovery { local.recoverInterruptedMessages() }
        local.replaceMessagesForRefresh("room-1", emptyList())
        assertEquals(MessageStatus.Interrupted, local.findMessage("local-old")?.status)
        assertEquals(MessageStatus.Pending, local.findMessage("local-live")?.status)
    }

    @Test
    fun interruptedRetryIsClaimedOnceAndMissingAttachmentIsRetained() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        val waiting = CompletableDeferred<Unit>()
        val started = CompletableDeferred<Unit>()
        remote.beforeSend = { started.complete(Unit); waiting.await() }
        local.upsertMessage(message("local-text", 1).copy(status = MessageStatus.Interrupted, senderId = "user-me"))
        val first = async { repository.resendMessage("local-text") }
        started.await()
        repository.refreshMessages("room-1")
        assertEquals(MessageStatus.Pending, local.findMessage("local-text")?.status)
        assertEquals(null, repository.resendMessage("local-text"))
        waiting.complete(Unit)
        first.await()
        assertEquals(1, remote.plaintextSendCalls)
        val missing = message("local-missing", 2).copy(status = MessageStatus.Interrupted, senderId = "user-me",
            parts = listOf(MessagePart(0, MessagePartType.File,
                attachment = MessageAttachment("local/file", localPath = "/missing/file"))))
        local.upsertMessage(missing)
        assertTrue(runCatching { repository.resendMessage(missing.id) }.isFailure)
        assertEquals(missing, local.findMessage(missing.id))
        assertEquals(0, remote.richSendCalls)
    }

    @Test
    fun startupRecoveryCanRetryFailureWithoutOpeningSendingGate() = runTest {
        val startup = ProcessStartupRecovery()
        var calls = 0
        assertTrue(runCatching { startup.awaitRecovery { calls++; error("db unavailable") } }.isFailure)
        startup.awaitRecovery { calls++ }
        startup.awaitRecovery { calls++ }
        assertEquals(2, calls)
    }

    @Test
    @OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
    fun concurrentStartupWaitersShareBarrier() = runTest {
        val startup = ProcessStartupRecovery()
        val started = CompletableDeferred<Unit>()
        val release = CompletableDeferred<Unit>()
        var calls = 0
        val first = async { startup.awaitRecovery { calls++; started.complete(Unit); release.await() } }
        started.await()
        val second = async { startup.awaitRecovery { calls++ } }
        runCurrent()
        assertEquals(false, second.isCompleted)
        release.complete(Unit)
        first.await()
        second.await()
        assertEquals(1, calls)
    }
    @Test
    fun roomChatRepository_inactiveRoomKeepsLatestFiftyMessages() =
        runTest {
            val repository = RoomChatRepository(FakeChatDao())

            repository.activateRoom("room-1")
            repository.applyIncomingMessage(
                message("failed-local", -1).copy(status = MessageStatus.Failed),
                currentUserId = "user-me",
            )
            repeat(230) { index ->
                repository.applyIncomingMessage(message("m-$index", index.toLong()), currentUserId = "user-me")
            }
            assertEquals(231, repository.messages("room-1").first().size)

            repository.deactivateRoom("room-1")
            assertEquals(201, repository.messages("room-1").first().size)
            assertEquals(0, repository.trackedRoomWriteCount())

            repeat(20) { index ->
                repository.applyIncomingMessage(message("late-$index", (300 + index).toLong()), currentUserId = "user-me")
            }

            val retained = repository.messages("room-1").first()
            assertEquals(201, retained.size)
            assertTrue(retained.any { it.id == "failed-local" })
            assertEquals("late-19", retained.last().id)
            assertEquals(0, repository.trackedRoomWriteCount())
        }

    @Test
    fun roomChatRepository_oldEntryDeactivationDoesNotDeactivateRapidReopen() =
        runTest {
            val repository = RoomChatRepository(FakeChatDao())
            repository.activateRoom("room-1")
            repository.activateRoom("room-1")
            repeat(230) { index ->
                repository.applyIncomingMessage(message("m-$index", index.toLong()), currentUserId = "user-me")
            }

            repository.deactivateRoom("room-1")

            assertEquals(230, repository.messages("room-1").first().size)
            repository.deactivateRoom("room-1")
            assertEquals(200, repository.messages("room-1").first().size)
        }

    @Test
    fun roomChatRepository_sendsTrimsMarksReadAndPrunes() =
        runTest {
            val dao = FakeChatDao()
            val repository = RoomChatRepository(dao, maxMessagesPerRoom = 2)
            repository.upsertSummary(
                ChatSummary(
                    roomId = "room-1",
                    title = "Room",
                    roomType = ChatRoomType.Group,
                    lastMessagePreview = "seed",
                    unreadCount = 7,
                    updatedAt = Instant.ofEpochMilli(1),
                ),
            )

            val sent = repository.sendText("room-1", "user-1", "Alice", "  hello  ")
            repository.replaceMessages(
                "room-1",
                listOf(message("m1", 1), message("m2", 2), message("m3", 3), sent),
            )
            repository.markRead("room-1")

            assertEquals("hello", sent.text)
            assertEquals(listOf("m3", sent.id), repository.messages("room-1").first().map { it.id })
            assertEquals(0, repository.chats.first().single().unreadCount)
        }

    @Test
    fun roomChatRepository_rejectsBlankAndClears() =
        runTest {
            val repository = RoomChatRepository(FakeChatDao())

            val error = runCatching { repository.sendText("room-1", "user-1", "Alice", " ") }.exceptionOrNull()
            repository.clear()

            assertTrue(error is IllegalArgumentException)
            assertEquals(emptyList<ChatSummary>(), repository.chats.first())
        }

    @Test
    fun roomChatRepository_friendSystemNoticeDoesNotCountUnread() =
        runTest {
            val repository = RoomChatRepository(FakeChatDao())
            repository.applyIncomingMessage(
                ChatMessage(
                    id = "sys-1",
                    roomId = "room-friend",
                    senderId = "user-other",
                    senderName = "Ana",
                    text = "你与 Ana 已成为好友，开始聊天吧！",
                    status = MessageStatus.Sent,
                    createdAt = Instant.ofEpochMilli(10),
                ),
                currentUserId = "user-me",
            )
            assertEquals(0, repository.chats.first().single().unreadCount)

            repository.applyIncomingMessage(
                ChatMessage(
                    id = "real-1",
                    roomId = "room-friend",
                    senderId = "user-other",
                    senderName = "Ana",
                    text = "hola",
                    status = MessageStatus.Sent,
                    createdAt = Instant.ofEpochMilli(20),
                ),
                currentUserId = "user-me",
            )
            assertEquals(1, repository.chats.first().single().unreadCount)
        }

    @Test
    fun roomChatRepository_groupAnnouncementSystemMessageDoesNotCountUnreadAndKeepsType() =
        runTest {
            val repository = RoomChatRepository(FakeChatDao())
            val raw = "Ana actualizó el anuncio del grupo"
            repository.applyIncomingMessage(
                ChatMessage(
                    id = "sys-ann",
                    roomId = "room-group",
                    senderId = "user-admin",
                    senderName = "Ana",
                    text = raw,
                    status = MessageStatus.Sent,
                    createdAt = Instant.ofEpochMilli(10),
                    messageType = "system",
                    parts =
                        listOf(
                            MessagePart(
                                position = 0,
                                type = MessagePartType.Text,
                                text = raw,
                                systemEvent = MessageSystemEvent("group_announcement", "updated", "user-admin"),
                            ),
                        ),
                ),
                currentUserId = "user-me",
            )
            val summary = repository.chats.first().single()
            assertEquals(0, summary.unreadCount)
            assertEquals("Ana 更新了群公告", summary.lastMessagePreview)

            // 普通文字消息即使句式相同也不按系统消息处理，正常计未读、原样预览。
            repository.applyIncomingMessage(
                ChatMessage(
                    id = "text-ann",
                    roomId = "room-group",
                    senderId = "user-other",
                    senderName = "Luis",
                    text = raw,
                    status = MessageStatus.Sent,
                    createdAt = Instant.ofEpochMilli(20),
                    messageType = "text",
                ),
                currentUserId = "user-me",
            )
            val next = repository.chats.first().single()
            assertEquals(1, next.unreadCount)
            assertEquals(raw, next.lastMessagePreview)
        }

    @Test
    fun roomChatRepository_realtimeSelfAndOlderMessagesKeepUnreadAndPreviewStable() =
        runTest {
            val repository = RoomChatRepository(FakeChatDao())
            repository.applyIncomingMessage(
                ChatMessage(
                    id = "self-message",
                    roomId = "room-new",
                    senderId = "user-me",
                    senderName = "Me",
                    text = "mine",
                    status = MessageStatus.Sent,
                    createdAt = Instant.ofEpochMilli(10),
                ),
                currentUserId = "user-me",
            )
            repository.applyIncomingMessage(
                ChatMessage(
                    id = "older-message",
                    roomId = "room-new",
                    senderId = "user-other",
                    senderName = "Other",
                    text = "older",
                    status = MessageStatus.Sent,
                    createdAt = Instant.ofEpochMilli(1),
                ),
                currentUserId = "user-me",
            )

            val summary = repository.chats.first().single()
            assertEquals("mine", summary.lastMessagePreview)
            assertEquals(1, summary.unreadCount)
        }

    @Test
    fun roomChatRepository_updatesPinnedMutedSummaryState() =
        runTest {
            val repository = RoomChatRepository(FakeChatDao())
            repository.replaceSummaries(
                listOf(
                    ChatSummary(
                        roomId = "room-a",
                        title = "A",
                        roomType = ChatRoomType.Group,
                        lastMessagePreview = "a",
                        updatedAt = Instant.ofEpochMilli(1),
                    ),
                    ChatSummary(
                        roomId = "room-b",
                        title = "B",
                        roomType = ChatRoomType.Group,
                        lastMessagePreview = "b",
                        updatedAt = Instant.ofEpochMilli(2),
                    ),
                ),
            )

            repository.setChatPinned("room-a", pinned = true)
            repository.setChatMuted("room-a", muted = true)

            val summaries = repository.chats.first()
            assertEquals(listOf("room-a", "room-b"), summaries.map { it.roomId })
            assertEquals(true, summaries.first().isPinned)
            assertEquals(true, summaries.first().isMuted)
        }

    @Test
    fun roomChatRepository_searchesCachedMessagesLocally() =
        runTest {
            val repository = RoomChatRepository(FakeChatDao())
            repository.replaceMessages(
                "room-1",
                listOf(
                    ChatMessage(
                        id = "m1",
                        roomId = "room-1",
                        senderId = "user-a",
                        senderName = "Alice",
                        text = "hello project",
                        status = MessageStatus.Sent,
                        createdAt = Instant.ofEpochMilli(1),
                    ),
                    ChatMessage(
                        id = "m2",
                        roomId = "room-1",
                        senderId = "user-b",
                        senderName = "Bob",
                        text = "quoted reply",
                        status = MessageStatus.Sent,
                        createdAt = Instant.ofEpochMilli(2),
                        quotedMessage =
                            ChatMessageQuote(
                                id = "m1",
                                roomId = "room-1",
                                senderId = "user-a",
                                senderName = "Alice",
                                text = "indexed quote",
                            ),
                    ),
                    ChatMessage(
                        id = "m3",
                        roomId = "room-1",
                        senderId = "user-c",
                        senderName = "Carol",
                        text = "消息已删除",
                        status = MessageStatus.Sent,
                        createdAt = Instant.ofEpochMilli(3),
                        isDeleted = true,
                    ),
                ),
            )

            val byText = repository.searchMessages("room-1", "hello")
            val bySender = repository.searchMessages("room-1", "bob")
            val byQuote = repository.searchMessages("room-1", "indexed")
            val deleted = repository.searchMessages("room-1", "删除")

            assertEquals(listOf("m1"), byText.map { it.id })
            assertEquals(listOf("m2"), bySender.map { it.id })
            assertEquals(listOf("m2"), byQuote.map { it.id })
            assertEquals(emptyList<ChatMessage>(), deleted)
        }

    @Test
    fun roomContactsRepository_searchesUpsertsRemovesAndClears() =
        runTest {
            val repository = RoomContactsRepository(FakeContactDao())

            assertEquals(emptyList<Contact>(), repository.search(" "))
            repository.syncContacts(listOf(Contact("user-b", "bob", "Bob"), Contact("user-a", "alice", "Alice")))
            repository.addLocalContact(Contact("user-c", "charlie", "Charlie"))
            repository.addLocalContact(Contact("user-c", "charlie2", "Charlie B"))
            repository.syncContacts(listOf(Contact("user-a", "alice", "Alice")))

            assertEquals(listOf("alice"), repository.contacts.first().map { it.accountName })
            repository.addLocalContact(Contact("user-c", "charlie2", "Charlie B"))
            assertEquals("charlie2", repository.search("Charlie B").single().accountName)

            repository.remove("user-a")
            assertEquals(listOf("charlie2"), repository.contacts.first().map { it.accountName })

            repository.clear()
            assertEquals(emptyList<Contact>(), repository.contacts.first())
        }

    @Test
    fun cachedRemoteChatRepository_persistsRemoteSummariesMessagesAndReadState() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)

            repository.refreshChats()
            repository.refreshMessages("room-1")
            val sent = repository.sendText("room-1", "ignored", "ignored", "  hello  ", quotedMessageId = "m1")
            repository.markRead("room-1")

            assertEquals("Room 1", repository.chats.first().single().title)
            assertEquals(listOf("m1", sent.id), repository.messages("room-1").first().map { it.id })
            assertEquals("access-token", remote.tokens.distinct().single())
            // 水位线已读：上报最新一条他人消息 m1，不报自己刚发的 m2。
            assertEquals("m1", remote.markedReadMessageId)
            assertEquals("m1", remote.lastQuotedMessageId)
            assertEquals("m1", sent.quotedMessage?.id)
            assertEquals(0, repository.chats.first().single().unreadCount)

            repository.clearLocalState()
            assertEquals(emptyList<ChatSummary>(), repository.chats.first())
            assertEquals(emptyList<ChatMessage>(), repository.messages("room-1").first())
        }

    @Test
    fun cachedRemoteChatRepository_refreshReplacesStaleRoomCacheWithLatestPage() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            local.replaceMessages(
                "room-1",
                listOf(
                    message("old-1", 1),
                    message("old-2", 2),
                    message("old-3", 3),
                ),
            )

            repository.refreshMessages("room-1")

            assertEquals(listOf("m1"), repository.messages("room-1").first().map { it.id })
        }

    @Test
    fun cachedRemoteChatRepository_refreshKeepsPendingAndFailedLocalMessages() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            local.replaceMessages(
                "room-1",
                listOf(
                    message("old-1", 1).copy(status = MessageStatus.Pending),
                    message("old-2", 2).copy(status = MessageStatus.Failed),
                    message("old-3", 3),
                ),
            )

            repository.refreshMessages("room-1")

            assertEquals(
                listOf("old-1", "old-2", "m1"),
                repository.messages("room-1").first().map { it.id },
            )
        }

    @Test
    fun cachedRemoteChatRepository_refreshFailureKeepsExistingRoomCache() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            remote.failNextLoad = true
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            local.replaceMessages("room-1", listOf(message("old-1", 1)))

            val error = runCatching { repository.refreshMessages("room-1") }.exceptionOrNull()

            assertEquals("load failed", error?.message)
            assertEquals(listOf("old-1"), repository.messages("room-1").first().map { it.id })
        }

    @Test
    fun cachedRemoteChatRepository_singleUnresolvableMessageIsSkippedWhileE2eeFailureStillFailsPage() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            remote.latestPage =
                listOf("m1", "m-bad", "m3").mapIndexed { index, id ->
                    BackendChatMessage(
                        id = id,
                        roomId = "room-1",
                        senderId = "user-a",
                        content = if (index == 1) "" else "body $id",
                        messageType = if (index == 2) "hologram" else "text",
                        createdAt = "2026-07-04T00:00:0${index}Z",
                        rawJson = """{"id":"$id"}""",
                    )
                }
            var failE2ee = false
            val resolver =
                object : IncomingChatMessageResolver {
                    override suspend fun resolve(message: BackendChatMessage, source: E2eeMessageSource, cachedMessage: ChatMessage?): ChatMessage {
                        if (message.id == "m-bad") {
                            if (failE2ee) throw com.redcode.im.androidapp.e2ee.E2eeIncomingMessageException("decrypt failed")
                            throw IllegalStateException("unexpected shape")
                        }
                        return message.toDomain()
                    }
                }
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local, incomingResolver = resolver)

            repository.refreshMessages("room-1")

            val messages = repository.messages("room-1").first()
            assertEquals(listOf("m1", "m3"), messages.map { it.id })
            // 原始类型与原始 JSON 随消息落库。
            assertEquals("hologram", messages.last().messageType)
            assertEquals("""{"id":"m3"}""", messages.last().rawJson)

            // 解密失败保持原语义：整页失败、本地缓存不变。
            failE2ee = true
            val error = runCatching { repository.refreshMessages("room-1") }.exceptionOrNull()
            assertTrue(error is com.redcode.im.androidapp.e2ee.E2eeIncomingMessageException)
            assertEquals(listOf("m1", "m3"), repository.messages("room-1").first().map { it.id })
        }

    @Test
    fun cachedRemoteChatRepository_refreshKeepsLocalMessagesNewerThanLatestPage() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            val newer =
                message("newer-1", 1)
                    .copy(createdAt = Instant.parse("2026-07-05T00:00:00Z"))
            local.replaceMessages("room-1", listOf(message("old-1", 1), newer))

            repository.refreshMessages("room-1")

            assertEquals(listOf("m1", "newer-1"), repository.messages("room-1").first().map { it.id })
        }

    @OptIn(ExperimentalCoroutinesApi::class)
    @Test
    fun cachedRemoteChatRepository_refreshDoesNotLoseWebSocketMessageArrivingBeforeReplace() =
        runTest {
            val replaceEntered = CompletableDeferred<Unit>()
            val allowReplace = CompletableDeferred<Unit>()
            val local =
                RoomChatRepository(
                    FakeChatDao(
                        beforeRefreshReplace = {
                            replaceEntered.complete(Unit)
                            allowReplace.await()
                        },
                    ),
                )
            val repository = CachedRemoteChatRepository(FakeChatRemoteDataSource(), MutableStateFlow(session()), local)

            val refresh = async { repository.refreshMessages("room-1") }
            replaceEntered.await()
            val incoming =
                async {
                    local.applyIncomingMessage(
                        message("ws-during-refresh", 1).copy(createdAt = Instant.parse("2026-07-05T00:00:00Z")),
                        currentUserId = "user-me",
                    )
                }
            runCurrent()
            allowReplace.complete(Unit)
            refresh.await()
            incoming.await()

            assertEquals(
                listOf("m1", "ws-during-refresh"),
                repository.messages("room-1").first().map { it.id },
            )
        }

    @OptIn(ExperimentalCoroutinesApi::class)
    @Test
    fun cachedRemoteChatRepository_emptyRefreshSerializesWebSocketFromRemoteFetch() =
        runTest {
            val loadEntered = CompletableDeferred<Unit>()
            val allowLoad = CompletableDeferred<Unit>()
            val remote =
                FakeChatRemoteDataSource().apply {
                    latestPage = emptyList()
                    beforeLoadMessages = {
                        loadEntered.complete(Unit)
                        allowLoad.await()
                    }
                }
            val local = RoomChatRepository(FakeChatDao())
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)

            val refresh = async { repository.refreshMessages("room-1") }
            loadEntered.await()
            val incoming =
                async {
                    local.applyIncomingMessage(
                        message("ws-during-empty-refresh", 1),
                        currentUserId = "user-me",
                    )
                }
            runCurrent()

            assertFalse(incoming.isCompleted)
            allowLoad.complete(Unit)
            refresh.await()
            incoming.await()
            assertEquals(
                listOf("ws-during-empty-refresh"),
                repository.messages("room-1").first().map { it.id },
            )
        }

    @Test
    fun cachedRemoteChatRepository_refreshProtectsNewerIdAtSameTimestamp() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val repository = CachedRemoteChatRepository(FakeChatRemoteDataSource(), MutableStateFlow(session()), local)
            local.replaceMessages(
                "room-1",
                listOf(
                    message("z-realtime", 1).copy(createdAt = Instant.parse("2026-07-04T00:00:00Z")),
                ),
            )

            repository.refreshMessages("room-1")

            assertEquals(
                listOf("m1", "z-realtime"),
                repository.messages("room-1").first().map { it.id },
            )
        }

    @OptIn(ExperimentalCoroutinesApi::class)
    @Test
    fun roomChatRepository_refreshSerializesMessageMutations() =
        runTest {
            data class MutationCase(
                val mutate: suspend (RoomChatRepository) -> Unit,
                val matches: (ChatMessage) -> Boolean,
            )

            val cases =
                listOf(
                    MutationCase(
                        mutate = { it.updateMessageEdited("room-1", "m1", "edited", Instant.ofEpochMilli(10)) },
                        matches = { it.isEdited && it.text == "edited" },
                    ),
                    MutationCase(
                        mutate = { it.markMessageDeleted("room-1", "m1") },
                        matches = { it.isDeleted },
                    ),
                    MutationCase(
                        mutate = { it.updateMessagePin("room-1", "m1", true, Instant.ofEpochMilli(10), "user-me") },
                        matches = { it.isPinned && it.pinnedBy == "user-me" },
                    ),
                    MutationCase(
                        mutate = {
                            it.updateMessageReactions(
                                "room-1",
                                "m1",
                                listOf(MessageReactionSummary("👍", 1, true)),
                            )
                        },
                        matches = { it.reactions.singleOrNull()?.reactionKey == "👍" },
                    ),
                )

            cases.forEach { case ->
                val replaceEntered = CompletableDeferred<Unit>()
                val allowReplace = CompletableDeferred<Unit>()
                val local =
                    RoomChatRepository(
                        FakeChatDao(
                            beforeRefreshReplace = {
                                replaceEntered.complete(Unit)
                                allowReplace.await()
                            },
                        ),
                    )
                local.upsertMessage(message("m1", 1))

                val refresh = async { local.replaceMessagesForRefresh("room-1", listOf(message("m1", 2))) }
                replaceEntered.await()
                val mutation = async { case.mutate(local) }
                runCurrent()

                assertFalse(mutation.isCompleted)
                allowReplace.complete(Unit)
                refresh.await()
                mutation.await()
                assertTrue(case.matches(requireNotNull(local.findMessage("m1"))))
            }
        }

    @Test
    fun cachedRemoteChatRepository_syncsUnreadCountsAndSingleRoom() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)

            repository.refreshChats()
            assertEquals(3, repository.chats.first().single().unreadCount)

            repository.refreshUnreadCounts()
            assertEquals(7, repository.chats.first().single().unreadCount)

            repository.refreshUnreadCount("room-1")
            assertEquals(9, repository.chats.first().single().unreadCount)
            assertEquals("access-token", remote.tokens.distinct().single())
        }

    @Test
    fun cachedRemoteChatRepositoryDecryptsBeforeWritingRoomCache() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val resolver = CachedRecordingIncomingResolver()
            val repository =
                CachedRemoteChatRepository(
                    FakeChatRemoteDataSource(),
                    MutableStateFlow(session()),
                    local,
                    incomingResolver = resolver,
                )

            repository.refreshMessages("room-1")

            assertEquals("decrypted before cache", local.messages("room-1").first().single().text)
            assertEquals(listOf(E2eeMessageSource.History), resolver.sources)
        }

    @Test
    fun cachedRemoteChatRepository_marksFailedAndResendsFromRoomCache() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            remote.failNextSend = true

            val error = runCatching { repository.sendText("room-1", "user-me", "Me", " retry ") }.exceptionOrNull()
            val failed = repository.messages("room-1").first().single()
            val resent = repository.resendMessage(failed.id)

            assertEquals("send failed", error?.message)
            assertEquals(failed.id, (error as com.redcode.im.androidapp.data.chat.MessageSendFailure).localMessageId)
            assertEquals("send failed", error.cause?.message)
            assertEquals(MessageStatus.Failed, failed.status)
            assertEquals("m2", resent?.id)
            assertEquals(listOf("m2"), repository.messages("room-1").first().map { it.id })
        }

    // region 016 P4：明文发送幂等键与自动重试

    private fun noDelayPolicy(delays: MutableList<Long> = mutableListOf()) =
        com.redcode.im.androidapp.data.chat.MessageSendRetryPolicy(delay = { delays += it })

    @Test
    fun cachedRemoteSendTextCarriesIdempotencyKeyDerivedFromLocalPendingId() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local, sendRetryPolicy = noDelayPolicy())
            var pendingId: String? = null
            remote.beforeSend = { pendingId = local.messages("room-1").first().single().id }

            repository.sendText("room-1", "user-me", "Me", "hola")

            val key = remote.sendIdempotencyKeys.single()!!
            assertEquals(key, java.util.UUID.fromString(key).toString())
            assertEquals(com.redcode.im.androidapp.data.chat.MessageSendIdempotency.keyFor(pendingId!!), key)
            assertEquals("local-$key", pendingId)
        }

    @Test
    fun cachedRemoteSendRetries502AndNetworkErrorWithSameKeyAndShowsSingleMessage() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val delays = mutableListOf<Long>()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local, sendRetryPolicy = noDelayPolicy(delays))
            remote.sendFailures += com.redcode.im.androidapp.network.NetworkFailure(statusCode = 502, message = "bad gateway")
            remote.sendFailures += java.net.SocketTimeoutException("timeout")

            val sent = repository.sendText("room-1", "user-me", "Me", "hola")

            assertEquals("m2", sent.id)
            assertEquals(3, remote.plaintextSendCalls)
            assertEquals(1, remote.sendIdempotencyKeys.toSet().size)
            assertEquals(listOf(500L, 1000L), delays)
            assertEquals(listOf("m2"), repository.messages("room-1").first().map { it.id })
        }

    @Test
    fun cachedRemoteSendDoesNotRetryClientErrorAndMarksFailed() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local, sendRetryPolicy = noDelayPolicy())
            remote.sendFailures += com.redcode.im.androidapp.network.NetworkFailure(statusCode = 400, message = "bad request")

            val error = runCatching { repository.sendText("room-1", "user-me", "Me", "hola") }.exceptionOrNull()

            assertTrue(error is com.redcode.im.androidapp.data.chat.MessageSendFailure)
            assertEquals(1, remote.plaintextSendCalls)
            assertEquals(MessageStatus.Failed, local.messages("room-1").first().single().status)
        }

    @Test
    fun cachedRemoteSendGivesUpAfterMaxAttemptsThenManualResendReusesKey() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local, sendRetryPolicy = noDelayPolicy())
            repeat(3) { remote.sendFailures += com.redcode.im.androidapp.network.NetworkFailure(statusCode = 503, message = "unavailable") }

            assertTrue(runCatching { repository.sendText("room-1", "user-me", "Me", "hola") }.isFailure)
            val failed = local.messages("room-1").first().single()
            assertEquals(MessageStatus.Failed, failed.status)
            assertEquals(3, remote.plaintextSendCalls)

            val resent = repository.resendMessage(failed.id)

            assertEquals("m2", resent?.id)
            assertEquals(4, remote.sendIdempotencyKeys.size)
            assertEquals(1, remote.sendIdempotencyKeys.toSet().size)
            assertEquals(listOf("m2"), repository.messages("room-1").first().map { it.id })
        }

    @Test
    fun pendingRecordRestoredByNewRepositoryInstanceResendsWithOriginalKey() =
        runTest {
            val dao = FakeChatDao()
            val remote = FakeChatRemoteDataSource().apply { failNextSend = true }
            val first = CachedRemoteChatRepository(remote, MutableStateFlow(session()), RoomChatRepository(dao), sendRetryPolicy = noDelayPolicy())
            assertTrue(runCatching { first.sendText("room-1", "user-me", "Me", "hola") }.isFailure)

            // 模拟 App 重启：同一份本地存储、新的仓库实例。
            val restartedLocal = RoomChatRepository(dao)
            val restarted = CachedRemoteChatRepository(remote, MutableStateFlow(session()), restartedLocal, sendRetryPolicy = noDelayPolicy())
            val failed = restartedLocal.messages("room-1").first().single()
            restarted.resendMessage(failed.id)

            assertEquals(2, remote.sendIdempotencyKeys.size)
            assertEquals(1, remote.sendIdempotencyKeys.toSet().size)
            assertEquals(com.redcode.im.androidapp.data.chat.MessageSendIdempotency.keyFor(failed.id), remote.sendIdempotencyKeys.first())
        }

    @Test
    fun replayedResponseAfterRealtimeArrivalMergesIntoSingleMessage() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local, sendRetryPolicy = noDelayPolicy())
            remote.sendFailures += com.redcode.im.androidapp.network.NetworkFailure(statusCode = 502, message = "bad gateway")
            // 首次请求其实已落库：重试前 WS 先推来同一条服务端消息，重试返回首次那条（同 id）。
            remote.beforeSendResponse = {
                local.applyIncomingMessage(
                    ChatMessage(
                        id = "m2", roomId = "room-1", senderId = "user-me", senderName = "me", text = "hola",
                        status = MessageStatus.Sent, createdAt = Instant.parse("2026-07-04T00:00:01Z"),
                    ),
                    currentUserId = "user-me",
                )
            }

            repository.sendText("room-1", "user-me", "Me", "hola")

            assertEquals(2, remote.plaintextSendCalls)
            assertEquals(listOf("m2"), repository.messages("room-1").first().map { it.id })
        }

    @Test
    fun richAndLinkPreviewSendsCarryIdempotencyKey() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local, sendRetryPolicy = noDelayPolicy())

            repository.sendTextWithLinkPreview("room-1", "user-me", "Me", "mira https://a.mx", linkPreviewToken = "tok", draftPreview = null)
            repository.sendAttachmentReference(
                "room-1", "user-me", "Me", text = "foto",
                parts = listOf(MessagePart(position = 0, type = MessagePartType.Image, attachment = MessageAttachment(key = "messages/room-1/a.png", name = "a.png"))),
            )

            assertEquals(2, remote.richSendCalls)
            assertEquals(2, remote.sendIdempotencyKeys.filterNotNull().toSet().size)
        }

    // endregion

    // region 011 T027 2b：链接预览 token 与贴纸 extra 的发送路径

    @Test
    fun cachedRemoteSendsLinkPreviewTokenOnTextPartWithoutTopLevelContent() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            val draft = com.redcode.im.androidapp.core.model.MessageLinkPreview(url = "https://a.mx", title = "A")

            repository.sendTextWithLinkPreview("room-1", "user-me", "Me", " mira https://a.mx ", linkPreviewToken = "tok", draftPreview = draft)

            assertEquals(0, remote.plaintextSendCalls)
            assertEquals(1, remote.richSendCalls)
            assertEquals(null, remote.lastRichContent)
            val part = remote.lastRichParts.single()
            assertEquals(MessagePartType.Text, part.type)
            assertEquals("mira https://a.mx", part.text)
            assertEquals("tok", part.linkPreviewToken)
            assertEquals(listOf("m2"), local.messages("room-1").first().map { it.id })
        }

    @Test
    fun cachedRemoteEncryptedRoomDropsLinkPreviewToken() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val outgoing = CachedRecordingOutgoingRouter()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local, outgoingRouter = outgoing)

            val sent = repository.sendTextWithLinkPreview("room-1", "user-me", "Me", "https://a.mx", linkPreviewToken = "tok")

            assertEquals("m-encrypted", sent.id)
            assertEquals(listOf("room-1:null:https://a.mx:false"), outgoing.calls)
            assertEquals(0, remote.richSendCalls)
            assertEquals(0, remote.plaintextSendCalls)
            assertTrue(sent.parts.isEmpty())
        }

    @Test
    fun cachedRemoteStickerUploadCarriesStickerOnImagePartWithoutText() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource().apply { realUploadSignature = true }
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            val sticker = com.redcode.im.androidapp.core.model.MessageSticker("0b8a3c1e-7d2f-4c55-9a61-3f0e2d1c4b5a", "9f1e2d3c-4b5a-4c69-8d7e-6f5a4b3c2d1e")

            repository.uploadAndSendSticker(
                "room-1", "user-me", "Me",
                AttachmentUploadPayload("webp".encodeToByteArray(), "s.webp", mime = "image/webp"),
                sticker,
            )

            assertEquals(1, remote.richSendCalls)
            assertEquals(null, remote.lastRichContent)
            val part = remote.lastRichParts.single()
            assertEquals(MessagePartType.Image, part.type)
            assertEquals(sticker, part.sticker)
            assertTrue(part.attachment?.key?.startsWith("messages/") == true)
        }

    // endregion

    @Test
    fun cachedRemoteChatRepositoryUsesEncryptedTextRouterWithoutPlaintextSend() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val outgoing = CachedRecordingOutgoingRouter()
            val repository =
                CachedRemoteChatRepository(
                    remote,
                    MutableStateFlow(session()),
                    local,
                    outgoingRouter = outgoing,
                )

            val sent = repository.sendText("room-1", "user-me", "Me", " secret ")

            assertEquals("m-encrypted", sent.id)
            assertEquals(listOf("room-1:null:secret:false"), outgoing.calls)
            assertEquals(0, remote.plaintextSendCalls)
            assertEquals("secret", local.messages("room-1").first().single().text)
        }

    @Test
    fun cachedRemoteChatRepositoryUsesEncryptedAttachmentRouterWithoutRichSend() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val attachmentRouter = CachedRecordingAttachmentRouter()
            val repository =
                CachedRemoteChatRepository(
                    remote,
                    MutableStateFlow(session()),
                    local,
                    attachmentRouter = attachmentRouter,
                )

            val sent =
                repository.uploadAndSendAttachment(
                    "room-1",
                    "user-me",
                    "Me",
                    AttachmentUploadPayload("secret".encodeToByteArray(), "secret.bin"),
                    MessagePartType.File,
                    text = "encrypted caption",
                )

            assertEquals("m-encrypted-attachment", sent.id)
            assertEquals(0, remote.richSendCalls)
            assertEquals(listOf("room-1:1:false"), attachmentRouter.sendCalls)
            assertEquals(listOf("encrypted caption"), attachmentRouter.sentTexts)
            assertEquals(listOf(0), attachmentRouter.preparedPositions)
            assertEquals(listOf("ciphertext".encodeToByteArray().size.toLong()), remote.commitSizes)
            assertEquals("m-encrypted-attachment", local.messages("room-1").first().single().id)
        }

    @Test
    fun accountSwitchDuringEncryptedSendDoesNotRememberOrRestoreOldMessage() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val state = MutableStateFlow(session())
        val remote = FakeChatRemoteDataSource()
        val resolver = CachedRecordingIncomingResolver()
        val attachmentRouter = CachedRecordingAttachmentRouter(beforeSend = {
            state.value = session().copy(user = AuthUser("other", "other", "Other"))
            local.clear()
        })
        val repository = CachedRemoteChatRepository(remote, state, local, incomingResolver = resolver, attachmentRouter = attachmentRouter)

        assertTrue(runCatching {
            repository.uploadAndSendAttachment("room-1", "user-me", "Me", AttachmentUploadPayload("secret".encodeToByteArray(), "secret.bin"), MessagePartType.File)
        }.isFailure)
        assertTrue(resolver.remembered.isEmpty())
        assertTrue(local.messages("room-1").first().isEmpty())
        assertEquals(0, remote.richSendCalls)
    }

    @Test
    fun cachedEncryptedAttachmentRetryUsesStoredObjectKey() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource()
        val attachmentRouter = CachedRecordingAttachmentRouter(failFirstSend = true)
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local, attachmentRouter = attachmentRouter)

        val failure = runCatching {
            repository.uploadAndSendAttachment("room-1", "user-me", "Me", AttachmentUploadPayload("secret".encodeToByteArray(), "secret.bin"), MessagePartType.File)
        }.exceptionOrNull()
        assertTrue(failure is IllegalStateException)
        val failed = repository.messages("room-1").first().single()
        val key = failed.parts.single().attachment!!.key
        val resent = repository.resendMessage(failed.id)

        assertEquals("m-encrypted-attachment", resent?.id)
        assertEquals(listOf(listOf(key), listOf(key)), attachmentRouter.sentObjectKeys)
        assertEquals(listOf("room-1:1:false", "room-1:0:true"), attachmentRouter.sendCalls)
        assertEquals(0, remote.richSendCalls)
    }

    @Test
    fun cachedEncryptedRemoteReferenceCannotFallBackToPlaintext() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource()
        val encrypted = CachedRemoteChatRepository(
            remote, MutableStateFlow(session()), local,
            attachmentRouter = CachedRecordingAttachmentRouter(failFirstSend = true),
        )
        assertTrue(runCatching {
            encrypted.uploadAndSendAttachment("room-1", "user-me", "Me", AttachmentUploadPayload("secret".encodeToByteArray(), "secret.bin"), MessagePartType.File)
        }.isFailure)
        val failed = local.messages("room-1").first().single()
        assertEquals(AttachmentUploadProtection.Encrypted, failed.parts.single().attachment?.uploadProtection)

        val plaintext = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        assertTrue(runCatching { plaintext.resendMessage(failed.id) }.isFailure)
        assertEquals(failed, local.findMessage(failed.id))
        assertEquals(0, remote.richSendCalls)
    }

    @Test
    fun cachedRemoteChatRepositoryUsesActualBytesWhenProviderSizeDiffers() =
        runTest {
            val bytes = "image-bytes".encodeToByteArray()
            val root = Files.createTempDirectory("redcode-chat-cache").toFile()
            try {
                val local = RoomChatRepository(FakeChatDao())
                val remote = FakeChatRemoteDataSource()
                val repository =
                    CachedRemoteChatRepository(
                        remoteDataSource = remote,
                        session = MutableStateFlow(session()),
                        localRepository = local,
                        attachmentFileCache = FileResourceCache(root),
                    )

                val sent =
                    repository.uploadAndSendAttachment(
                        roomId = "room-1",
                        senderId = "user-me",
                        senderName = "Me",
                        file = AttachmentUploadPayload(bytes = bytes, fileName = "a.png", mime = "image/png", size = 999L),
                        type = MessagePartType.Image,
                    )

                assertEquals(listOf(bytes.size.toLong()), remote.commitSizes)
                val attachment = sent.parts.single().attachment!!
                assertEquals(bytes.size.toLong(), attachment.size)
                assertEquals(bytes.toList(), File(attachment.localPath!!).readBytes().toList())
            } finally {
                root.deleteRecursively()
            }
        }

    @Test
    fun cachedRemoteChatRepository_keepsSourceFilesWhenUploadCacheIsAvailable() = runTest {
        val root = Files.createTempDirectory("redcode-pending-source").toFile()
        try {
            val source = File(root, "pasted.png").apply { writeBytes("image".encodeToByteArray()) }
            val thumbnail = File(root, "cover.jpg").apply { writeBytes("thumbnail".encodeToByteArray()) }
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource().apply { realUploadSignature = true; failNextSend = true }
            val repository = CachedRemoteChatRepository(
                remote, MutableStateFlow(session()), local,
                attachmentFileCache = FileResourceCache(File(root, "cache")),
                plaintextThumbnailMode = { true },
            )
            val result = runCatching {
                repository.uploadAndSendAttachment(
                    "room-1", "user-me", "Me",
                    AttachmentUploadPayload(source.readBytes(), source.name, "image/png", localPath = source.path,
                        videoThumbnail = VideoThumbnailPayload(thumbnail.readBytes(), localPath = thumbnail.path)),
                    MessagePartType.Image,
                )
            }

            assertTrue(result.isFailure)
            val attachment = local.messages("room-1").first().single().parts.single().attachment!!
            assertEquals(source.path, attachment.localPath)
            assertEquals(thumbnail.path, attachment.thumbnailLocalPath)
            assertTrue(source.isFile)
            assertTrue(thumbnail.isFile)
        } finally {
            root.deleteRecursively()
        }
    }

    @Test
    fun cachedRemoteChatRepository_uploadsVideoThumbnailBeforeMainAttachment() =
        runTest {
            val videoFile = File.createTempFile("video", ".mp4")
            val coverFile = File.createTempFile("cover", ".jpg")
            try {
                val local = RoomChatRepository(FakeChatDao())
                val remote = FakeChatRemoteDataSource()
                val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local, plaintextThumbnailMode = { true })
                val progress = mutableListOf<Float>()

                val sent =
                    repository.uploadAndSendAttachment(
                        roomId = "room-1",
                        senderId = "user-me",
                        senderName = "Me",
                        file =
                            AttachmentUploadPayload(
                                bytes = "video".encodeToByteArray(),
                                fileName = "a.mp4",
                                mime = "video/mp4",
                                localPath = videoFile.absolutePath,
                                videoThumbnail =
                                    VideoThumbnailPayload(
                                        bytes = "cover".encodeToByteArray(),
                                        fileName = "cover.jpg",
                                        mime = "image/jpeg",
                                        localPath = coverFile.absolutePath,
                                    ),
                            ),
                        type = MessagePartType.Video,
                        text = null,
                        onProgress = { _, value -> progress += value },
                    )

                assertEquals(listOf("image", "video"), remote.signaturePartTypes)
                assertEquals(listOf("thumbnail", null), remote.signaturePurposes)
                assertEquals(2, remote.commitKeys.size)
                val part = sent.parts.single()
                assertTrue(part.attachment?.key?.startsWith("messages/room-1/videos_") == true)
                assertTrue(part.attachment?.thumbnailKey?.startsWith("messages/room-1/thumbnails_") == true)
                assertEquals(coverFile.absolutePath, part.attachment?.thumbnailLocalPath)
                assertTrue(progress.any { it >= 1f })
                assertTrue(progress.any { it > 0f && it < 1f })
            } finally {
                videoFile.delete()
                coverFile.delete()
            }
        }

    @Test
    fun thumbnailUploadTimeoutDegradesToNoCoverAndStillSendsVideo() = runTest {
        val remote = FakeChatRemoteDataSource().apply {
            realUploadSignature = true
            uploadFailure = { bytes -> if (bytes.decodeToString() == "cover") java.io.InterruptedIOException("timeout") else null }
        }
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), RoomChatRepository(FakeChatDao()), plaintextThumbnailMode = { true })
        val sent = repository.uploadAndSendAttachment("room-1", "user-me", "Me",
            AttachmentUploadPayload("video".encodeToByteArray(), "video.mp4", mime = "video/mp4",
                videoThumbnail = VideoThumbnailPayload("cover".encodeToByteArray(), fileName = "cover.jpg", mime = "image/jpeg")), MessagePartType.Video)
        assertEquals("video", remote.uploadedBytes?.decodeToString())
        assertEquals(null, sent.parts.single().attachment?.thumbnailKey)
        assertEquals(1, remote.richSendCalls)
    }

    @Test
    fun mainUploadTimeoutStillFailsAfterThumbnailSucceeds() = runTest {
        val remote = FakeChatRemoteDataSource().apply {
            realUploadSignature = true
            uploadFailure = { bytes -> if (bytes.decodeToString() == "video") java.io.InterruptedIOException("timeout") else null }
        }
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), RoomChatRepository(FakeChatDao()), plaintextThumbnailMode = { true })
        val error = runCatching {
            repository.uploadAndSendAttachment("room-1", "user-me", "Me",
                AttachmentUploadPayload("video".encodeToByteArray(), "video.mp4", mime = "video/mp4",
                    videoThumbnail = VideoThumbnailPayload("cover".encodeToByteArray(), fileName = "cover.jpg", mime = "image/jpeg")), MessagePartType.Video)
        }.exceptionOrNull()
        assertTrue(error is java.io.InterruptedIOException)
        assertEquals(0, remote.richSendCalls)
    }

    @Test
    fun invalidThumbnailCacheAndDownloadAreRejectedThenExplicitRetryRecovers() = runTest {
        val root = Files.createTempDirectory("thumbnail-validation").toFile()
        try {
            val key = "messages/room-1/thumbnails_20261027/preview.jpg"
            val cache = FileResourceCache(root)
            cache.put(key, "broken cache".encodeToByteArray())
            val remote = FakeChatRemoteDataSource()
            val valid = "decoded fixture".encodeToByteArray()
            remote.downloadPayload = "invalid response".encodeToByteArray()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), RoomChatRepository(FakeChatDao()),
                attachmentFileCache = cache, plaintextThumbnailMode = { true },
                thumbnailValidator = { it.contentEquals(valid) })
            val attachment = MessageAttachment(key, thumbnailKey = key)
            assertTrue(runCatching { repository.downloadAndCacheAttachment("room-1", attachment) }.isFailure)
            assertEquals(null, cache.get(key))
            remote.downloadPayload = valid
            val result = repository.downloadAndCacheAttachment("room-1", attachment, forceRefresh = true)
            assertEquals(valid.toList(), File(result.localPath!!).readBytes().toList())
        } finally { root.deleteRecursively() }
    }

    @Test
    fun cachedThumbnailIsNotUploadedOrReferencedInRelayMode() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local, plaintextThumbnailMode = { false })
        val sent = repository.uploadAndSendAttachment("room-1", "user-me", "Me",
            AttachmentUploadPayload("video".encodeToByteArray(), "video.mp4", mime = "video/mp4",
                thumbnailKey = "messages/room-1/thumbnails_old/cached.jpg",
                videoThumbnail = VideoThumbnailPayload("preview".encodeToByteArray())), MessagePartType.Video)
        assertEquals(listOf("video"), remote.signaturePartTypes)
        assertEquals(null, remote.lastRichParts.single().attachment?.thumbnailKey)
        assertEquals(null, sent.parts.single().attachment?.thumbnailKey)
    }

    @Test
    fun encryptedAttachmentNeverUploadsPlaintextThumbnail() = runTest {
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), RoomChatRepository(FakeChatDao()),
            attachmentRouter = CachedRecordingAttachmentRouter())
        repository.uploadAndSendAttachment("room-1", "user-me", "Me",
            AttachmentUploadPayload("secret".encodeToByteArray(), "video.mp4", mime = "video/mp4",
                thumbnailKey = "messages/room-1/thumbnails_old/cached.jpg",
                videoThumbnail = VideoThumbnailPayload("secret preview".encodeToByteArray())), MessagePartType.Video)
        assertEquals(listOf("video"), remote.signaturePartTypes)
        assertEquals(1, remote.commitKeys.size)
        assertEquals(0, remote.richSendCalls)
    }

    @Test
    fun thumbnailModeChangeBeforeTransferStopsPlaintextUpload() = runTest {
        var allowed = true
        val remote = FakeChatRemoteDataSource().apply {
            realUploadSignature = true
            beforeSignature = { allowed = false }
        }
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), RoomChatRepository(FakeChatDao()),
            plaintextThumbnailMode = { allowed })
        assertTrue(runCatching {
            repository.uploadAndSendAttachment("room-1", "user-me", "Me",
                AttachmentUploadPayload("video".encodeToByteArray(), "video.mp4", mime = "video/mp4",
                    videoThumbnail = VideoThumbnailPayload("secret preview".encodeToByteArray())), MessagePartType.Video)
        }.isFailure)
        assertEquals(listOf("thumbnail"), remote.signaturePurposes)
        assertEquals(null, remote.uploadedBytes)
        assertTrue(remote.commitKeys.isEmpty())
        assertEquals(0, remote.richSendCalls)
    }

    @Test
    fun failedMainUploadReusesCommittedThumbnailOnRetry() = runTest {
        val video = File.createTempFile("thumbnail-retry", ".mp4")
        val cover = File.createTempFile("thumbnail-retry", ".jpg")
        try {
            video.writeBytes("video".encodeToByteArray()); cover.writeBytes("preview".encodeToByteArray())
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource().apply {
                realUploadSignature = true
                var uploads = 0
                beforeUpload = { if (++uploads == 2) error("main upload failed") }
            }
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local, plaintextThumbnailMode = { true })
            assertTrue(runCatching {
                repository.uploadAndSendAttachment("room-1", "user-me", "Me",
                    AttachmentUploadPayload(video.readBytes(), "video.mp4", mime = "video/mp4", localPath = video.path,
                        videoThumbnail = VideoThumbnailPayload(cover.readBytes(), localPath = cover.path)), MessagePartType.Video)
            }.isFailure)
            val failed = local.messages("room-1").first().single()
            assertTrue(failed.parts.single().attachment?.thumbnailKey != null)
            remote.beforeUpload = null
            repository.resendMessage(failed.id)
            assertEquals(listOf("thumbnail", null, null), remote.signaturePurposes)
            assertEquals(2, remote.commitKeys.size)
            assertEquals(remote.commitKeys.first(), remote.lastRichParts.single().attachment?.thumbnailKey)
        } finally { video.delete(); cover.delete() }
    }

    @Test
    fun cachedRemoteChatRepository_sendsAttachmentCaptionFromPendingTextWithoutChangingPartPosition() =
        runTest {
            val dao = FakeChatDao()
            val local = RoomChatRepository(dao)
            val remote = FakeChatRemoteDataSource()
            var pendingText: String? = null
            var pendingPartPositions: List<Int> = emptyList()
            var pendingAccepted = false
            remote.beforeSignature = {
                assertTrue(pendingAccepted)
                val pending = local.messages("room-1").first().single { it.status == MessageStatus.Pending }
                pendingText = pending.text
                pendingPartPositions = pending.parts.map { it.position }
            }
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)

            repository.uploadAndSendAttachment(
                roomId = "room-1",
                senderId = "user-me",
                senderName = "Me",
                file = AttachmentUploadPayload("attachment".encodeToByteArray(), "report.pdf", "application/pdf"),
                type = MessagePartType.File,
                text = " caption ",
                onPendingAccepted = {
                    assertTrue(dao.pendingMessage("room-1")?.toDomain()?.status == MessageStatus.Pending)
                    pendingAccepted = true
                },
            )

            assertTrue(pendingAccepted)
            assertEquals("caption", pendingText)
            assertEquals(listOf(0), pendingPartPositions)
            assertEquals("caption", remote.lastRichContent)
            assertEquals(listOf(0), remote.lastRichParts.map { it.position })
            assertEquals(listOf(MessagePartType.File), remote.lastRichParts.map { it.type })
        }

    @Test
    fun cachedRemoteChatRepository_doesNotAcceptAttachmentWhenPendingWriteFailsBeforeCommit() = runTest {
        val writeFailure = IllegalStateException("pending write failed")
        val dao = FakeChatDao(beforePendingCommit = { throw writeFailure })
        val local = RoomChatRepository(dao)
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        var acceptance: PendingAcceptanceResult? = null

        val result = runCatching {
            repository.uploadAndSendAttachmentWithAcceptance(
                roomId = "room-1",
                senderId = "user-me",
                senderName = "Me",
                file = AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png"),
                type = MessagePartType.Image,
                onPendingAcceptance = { acceptance = it },
            )
        }

        assertEquals(writeFailure, result.exceptionOrNull())
        assertTrue(acceptance is PendingAcceptanceResult.NotAccepted)
        assertEquals(writeFailure, (acceptance as PendingAcceptanceResult.NotAccepted).writeFailure)
        assertTrue(local.messages("room-1").first().isEmpty())
        assertTrue(remote.signaturePurposes.isEmpty())
    }

    @Test
    fun cachedRemoteChatRepository_acceptsCommittedPendingRecordWhenDaoThrowsAfterCommit() = runTest {
        val writeFailure = IllegalStateException("write returned an error after commit")
        val dao = FakeChatDao(pendingCommitFailure = writeFailure)
        val local = RoomChatRepository(dao)
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        var acceptance: PendingAcceptanceResult? = null
        var acceptedStoredSource = false

        val result = runCatching {
            repository.uploadAndSendAttachmentWithAcceptance(
                roomId = "room-1",
                senderId = "user-me",
                senderName = "Me",
                file = AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png"),
                type = MessagePartType.Image,
                onPendingAcceptance = {
                    acceptance = it
                    val pending = dao.pendingMessage("room-1")?.toDomain()
                    acceptedStoredSource = pending?.parts?.single()?.attachment?.localPath == "/tmp/pasted.png"
                },
            )
        }

        assertEquals(writeFailure, result.exceptionOrNull())
        assertTrue(acceptance is PendingAcceptanceResult.Accepted)
        assertTrue(acceptedStoredSource)
        assertEquals(MessageStatus.Interrupted, local.messages("room-1").first().single().status)
        assertTrue(remote.signaturePurposes.isEmpty())
    }

    @Test
    fun cachedRemoteChatRepository_reportsUnknownAndStopsBeforeUploadWhenVerificationFails() = runTest {
        val writeFailure = IllegalStateException("write result unknown")
        val verificationFailure = IllegalStateException("verification query failed")
        var findMessageCalls = 0
        val dao =
            FakeChatDao(
                pendingCommitFailure = writeFailure,
                beforeFindMessage = {
                    findMessageCalls += 1
                    if (findMessageCalls == 2) throw verificationFailure
                },
            )
        val local = RoomChatRepository(dao)
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        var acceptance: PendingAcceptanceResult? = null

        val result = runCatching {
            repository.uploadAndSendAttachmentWithAcceptance(
                roomId = "room-1",
                senderId = "user-me",
                senderName = "Me",
                file = AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png"),
                type = MessagePartType.Image,
                onPendingAcceptance = { acceptance = it },
            )
        }
        val unknown = result.exceptionOrNull() as? PendingAttachmentAcceptanceUnknownException

        assertTrue(acceptance is PendingAcceptanceResult.Unknown)
        assertEquals(writeFailure, (acceptance as PendingAcceptanceResult.Unknown).writeFailure)
        assertEquals(verificationFailure, (acceptance as PendingAcceptanceResult.Unknown).verificationFailure)
        assertEquals(writeFailure, unknown?.cause)
        assertTrue(unknown?.suppressed?.contains(verificationFailure) == true)
        assertEquals("/tmp/pasted.png", local.messages("room-1").first().single().parts.single().attachment?.localPath)
        assertTrue(remote.signaturePurposes.isEmpty())
    }

    @Test
    fun cachedRemoteChatRepository_retainsAttachmentWhenPersistedHandoffDoesNotMatch() = runTest {
        for (changeSender in listOf(true, false)) {
            var findCalls = 0
            lateinit var dao: FakeChatDao
            dao = FakeChatDao(
                pendingCommitFailure = IllegalStateException("write result unknown"),
                beforeFindMessage = {
                    findCalls += 1
                    if (findCalls == 2) {
                        val pending = requireNotNull(dao.pendingMessage("room-1"))
                        dao.upsertMessage(if (changeSender) pending.copy(senderId = "other") else
                            pending.copy(partsJson = pending.partsJson.replace("/tmp/pasted.png", "/tmp/other.png")))
                    }
                },
            )
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), RoomChatRepository(dao))
            var acceptance: PendingAcceptanceResult? = null

            val result = runCatching {
                repository.uploadAndSendAttachmentWithAcceptance(
                    roomId = "room-1", senderId = "user-me", senderName = "Me",
                    file = AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png"),
                    type = MessagePartType.Image, onPendingAcceptance = { acceptance = it },
                )
            }

            assertTrue(result.exceptionOrNull() is PendingAttachmentAcceptanceUnknownException)
            assertTrue(acceptance is PendingAcceptanceResult.Unknown)
            assertTrue(remote.signaturePurposes.isEmpty())
            assertTrue(runCatching { repository.reconcilePendingAttachment("room-1", "user-me", acceptance!!.messageId) }.isFailure)
            assertTrue(remote.signaturePurposes.isEmpty())
        }
    }

    @Test
    @OptIn(ExperimentalCoroutinesApi::class)
    fun cachedRemoteChatRepository_blocksConcurrentAttachmentAfterUnknownHandoff() = runTest {
        val commitStarted = CompletableDeferred<Unit>()
        val releaseCommit = CompletableDeferred<Unit>()
        var findCalls = 0
        var commitCalls = 0
        val dao = FakeChatDao(
            beforePendingCommit = {
                commitCalls++
                commitStarted.complete(Unit)
                releaseCommit.await()
            },
            pendingCommitFailure = IllegalStateException("write result unknown"),
            beforeFindMessage = {
                findCalls++
                if (findCalls == 2) error("verification query failed")
            },
        )
        val local = RoomChatRepository(dao)
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        val file = AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png")
        var acceptance: PendingAcceptanceResult? = null
        val first = async {
            runCatching {
                repository.uploadAndSendAttachmentWithAcceptance(
                    "room-1", "user-me", "Me", file, MessagePartType.Image,
                    onPendingAcceptance = { acceptance = it },
                )
            }
        }
        commitStarted.await()
        val second = async {
            runCatching {
                repository.uploadAndSendAttachmentWithAcceptance(
                    "room-1", "user-me", "Me", file, MessagePartType.Image,
                    onPendingAcceptance = {},
                )
            }
        }
        runCurrent()
        assertFalse(second.isCompleted)
        releaseCommit.complete(Unit)

        assertTrue(first.await().exceptionOrNull() is PendingAttachmentAcceptanceUnknownException)
        assertEquals("附件状态无法确认，请勿重试", second.await().exceptionOrNull()?.message)
        assertEquals(1, commitCalls)
        assertEquals(1, local.messages("room-1").first().size)
        assertTrue(remote.signaturePurposes.isEmpty())
        val messageId = requireNotNull(acceptance).messageId
        dao.updateMessageStatus(messageId, MessageStatus.Interrupted.name)
        assertEquals("附件状态无法确认，请勿重试", runCatching { repository.resendMessage(messageId) }.exceptionOrNull()?.message)
        assertEquals(MessageStatus.Interrupted, local.findMessage(messageId)?.status)
        dao.updateMessageStatus(messageId, MessageStatus.Pending.name)
        assertEquals(PendingAttachmentReconciliation.Accepted, repository.reconcilePendingAttachment("room-1", "user-me", messageId))
    }

    @Test
    fun cachedRemoteChatRepository_clearDuringRoutingPreventsPlaintextFallback() = runTest {
        for (mode in listOf("attachment", "text")) {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val routingStarted = CompletableDeferred<Unit>()
            val releaseRouting = CompletableDeferred<Unit>()
            val attachmentRouter = object : AttachmentMessageRouter by PlaintextAttachmentMessageRouter {
                override suspend fun send(
                    roomId: String, peerUserId: String?, parts: List<E2eeAttachmentPart>, text: String?,
                    retry: Boolean, quotedMessageId: String?, retryObjectKeys: List<String>,
                ): String? {
                    routingStarted.complete(Unit)
                    releaseRouting.await()
                    return null
                }
            }
            val textRouter = object : OutgoingTextMessageRouter {
                override suspend fun send(roomId: String, peerUserId: String?, text: String, retry: Boolean, quotedMessageId: String?): String? {
                    routingStarted.complete(Unit)
                    releaseRouting.await()
                    return null
                }
            }
            val repository = CachedRemoteChatRepository(
                remote, MutableStateFlow(session()), local, outgoingRouter = textRouter, attachmentRouter = attachmentRouter,
            )
            val original = message("local-retry", 1).copy(
                senderId = "user-me", status = MessageStatus.Interrupted,
                parts = if (mode == "text") emptyList() else listOf(MessagePart(
                    0, MessagePartType.File, attachment = MessageAttachment(
                        "messages/room-1/file.bin", uploadProtection = AttachmentUploadProtection.Plaintext,
                    ),
                )),
            )
            local.upsertMessage(original)
            val send = async { runCatching { repository.resendMessage(original.id) } }
            routingStarted.await()
            repository.clearLocalState()
            releaseRouting.complete(Unit)

            assertTrue("mode=$mode", send.await().exceptionOrNull() is kotlinx.coroutines.CancellationException)
            assertEquals("mode=$mode", 0, remote.richSendCalls + remote.plaintextSendCalls)
            assertTrue(local.messages("room-1").first().isEmpty())
        }
    }

    @Test
    @OptIn(ExperimentalCoroutinesApi::class)
    fun cachedRemoteChatRepository_clearedRetryDoesNotWaitForRoomLockToRestore() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        val sendStarted = CompletableDeferred<Unit>()
        val releaseSend = CompletableDeferred<Unit>()
        remote.beforeSend = { sendStarted.complete(Unit); releaseSend.await(); error("send failed") }
        local.upsertMessage(message("local-retry", 1).copy(senderId = "user-me", status = MessageStatus.Interrupted))
        val send = async { runCatching { repository.resendMessage("local-retry") } }
        sendStarted.await()
        repository.clearLocalState()
        val roomLocked = CompletableDeferred<Unit>()
        val releaseRoom = CompletableDeferred<Unit>()
        val holder = async { local.withRoomWriteLock("room-1") { roomLocked.complete(Unit); releaseRoom.await() } }
        roomLocked.await()
        try {
            releaseSend.complete(Unit)
            runCurrent()
            assertTrue(send.isCompleted)
            assertEquals("send failed", send.await().exceptionOrNull()?.message)
        } finally {
            releaseRoom.complete(Unit)
            holder.await()
        }
        assertTrue(local.messages("room-1").first().isEmpty())
    }

    @Test
    fun cachedRemoteChatRepository_clearDuringSendDoesNotRestoreMessage() = runTest {
        for (mode in listOf("first", "retry_attachment", "retry_text")) {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource().apply { realUploadSignature = true }
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            val sendStarted = CompletableDeferred<Unit>()
            val releaseSend = CompletableDeferred<Unit>()
            val beforeSend: suspend () -> Unit = { sendStarted.complete(Unit); releaseSend.await() }
            if (mode == "retry_text") remote.beforeSend = beforeSend else remote.beforeRichSend = beforeSend
            if (mode != "first") {
                val original = message("local-retry", 1).copy(
                    senderId = "user-me", status = MessageStatus.Interrupted,
                    parts = if (mode == "retry_text") emptyList() else listOf(MessagePart(
                        0, MessagePartType.File, attachment = MessageAttachment(
                            "messages/room-1/file.bin", uploadProtection = AttachmentUploadProtection.Plaintext,
                        ),
                    )),
                )
                local.upsertMessage(original)
            }
            val send = async {
                runCatching {
                    if (mode == "first") {
                        repository.uploadAndSendAttachment(
                            "room-1", "user-me", "Me", AttachmentUploadPayload("image".encodeToByteArray(), "a.png", "image/png"),
                            MessagePartType.Image,
                        )
                    } else repository.resendMessage("local-retry")
                }
            }
            sendStarted.await()
            repository.clearLocalState()
            releaseSend.complete(Unit)

            assertTrue("mode=$mode", send.await().exceptionOrNull() is kotlinx.coroutines.CancellationException)
            assertTrue("mode=$mode", local.messages("room-1").first().isEmpty())
            assertTrue("mode=$mode", local.chats.first().isEmpty())
        }
    }

    @Test
    fun cachedRemoteChatRepository_clearDuringSummaryRefreshDoesNotRestoreSummary() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource().apply { realUploadSignature = true }
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        val refreshStarted = CompletableDeferred<Unit>()
        val releaseRefresh = CompletableDeferred<Unit>()
        remote.beforeFetchChats = { refreshStarted.complete(Unit); releaseRefresh.await() }
        val send = async {
            runCatching {
                repository.uploadAndSendAttachment(
                    "room-1", "user-me", "Me", AttachmentUploadPayload("image".encodeToByteArray(), "a.png", "image/png"),
                    MessagePartType.Image,
                )
            }
        }
        refreshStarted.await()
        repository.clearLocalState()
        releaseRefresh.complete(Unit)

        assertTrue(send.await().exceptionOrNull() is kotlinx.coroutines.CancellationException)
        assertTrue(local.messages("room-1").first().isEmpty())
        assertTrue(local.chats.first().isEmpty())
    }

    @Test
    @OptIn(ExperimentalCoroutinesApi::class)
    fun cachedRemoteChatRepository_clearDoesNotWaitForAttachmentRoomLock() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        val roomLocked = CompletableDeferred<Unit>()
        val releaseRoom = CompletableDeferred<Unit>()
        val holder = async {
            local.withRoomWriteLock("room-1") {
                roomLocked.complete(Unit)
                releaseRoom.await()
            }
        }
        roomLocked.await()
        val send = async {
            runCatching {
                repository.uploadAndSendAttachmentWithAcceptance(
                    "room-1", "user-me", "Me",
                    AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png"),
                    MessagePartType.Image, onPendingAcceptance = {},
                )
            }
        }
        try {
            runCurrent()
            assertFalse(send.isCompleted)
            val clear = async { repository.clearLocalState() }
            runCurrent()
            assertTrue(clear.isCompleted)
            clear.await()
        } finally {
            releaseRoom.complete(Unit)
            holder.await()
        }
        assertTrue(send.await().exceptionOrNull() is kotlinx.coroutines.CancellationException)
        assertTrue(local.messages("room-1").first().isEmpty())
        assertTrue(remote.signaturePurposes.isEmpty())
    }

    @Test
    @OptIn(ExperimentalCoroutinesApi::class)
    fun cachedRemoteChatRepository_clearWaitsForAttachmentProtectionWrite() = runTest {
        val writeStarted = CompletableDeferred<Unit>()
        val releaseWrite = CompletableDeferred<Unit>()
        var writeCalls = 0
        val dao = FakeChatDao(beforeUpsertMessage = {
            if (++writeCalls == 2) {
                writeStarted.complete(Unit)
                releaseWrite.await()
            }
        })
        val local = RoomChatRepository(dao)
        val state = MutableStateFlow<AuthSession?>(session())
        val remote = FakeChatRemoteDataSource().apply { realUploadSignature = true }
        val repository = CachedRemoteChatRepository(remote, state, local)
        val send = async {
            runCatching {
                repository.uploadAndSendAttachmentWithAcceptance(
                    "room-1", "user-me", "Me",
                    AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png"),
                    MessagePartType.Image, onPendingAcceptance = {},
                )
            }
        }
        writeStarted.await()
        state.value = null
        val clear = async { repository.clearLocalState() }
        runCurrent()
        assertFalse(clear.isCompleted)
        releaseWrite.complete(Unit)
        send.await()
        clear.await()

        assertTrue(local.messages("room-1").first().isEmpty())
        assertEquals(null, remote.uploadedBytes)
        assertEquals(0, remote.richSendCalls)
    }

    @Test
    @OptIn(ExperimentalCoroutinesApi::class)
    fun cachedRemoteChatRepository_clearWaitsForAttachmentHandoff() = runTest {
        val commitStarted = CompletableDeferred<Unit>()
        val releaseCommit = CompletableDeferred<Unit>()
        val dao = FakeChatDao(beforePendingCommit = {
            commitStarted.complete(Unit)
            releaseCommit.await()
        })
        val local = RoomChatRepository(dao)
        val remote = FakeChatRemoteDataSource()
        val state = MutableStateFlow<AuthSession?>(session())
        val repository = CachedRemoteChatRepository(remote, state, local)
        val send = async {
            runCatching {
                repository.uploadAndSendAttachmentWithAcceptance(
                    "room-1", "user-me", "Me",
                    AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png"),
                    MessagePartType.Image, onPendingAcceptance = {},
                )
            }
        }
        commitStarted.await()
        state.value = null
        val clear = async { repository.clearLocalState() }
        runCurrent()
        assertFalse(clear.isCompleted)
        releaseCommit.complete(Unit)
        send.await()
        clear.await()

        assertTrue(local.messages("room-1").first().isEmpty())
        assertTrue(remote.signaturePurposes.isEmpty())
    }

    @Test
    fun cachedRemoteChatRepository_reconcilesCommittedUnknownWithoutStartingUpload() = runTest {
        var findCalls = 0
        val dao = FakeChatDao(
            pendingCommitFailure = IllegalStateException("write result unknown"),
            beforeFindMessage = {
                findCalls += 1
                if (findCalls == 2) error("verification query failed")
            },
        )
        val local = RoomChatRepository(dao)
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        var acceptance: PendingAcceptanceResult? = null
        runCatching {
            repository.uploadAndSendAttachmentWithAcceptance(
                roomId = "room-1", senderId = "user-me", senderName = "Me",
                file = AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png"),
                type = MessagePartType.Image, onPendingAcceptance = { acceptance = it },
            )
        }
        val messageId = requireNotNull(acceptance).messageId

        assertEquals(PendingAttachmentReconciliation.Accepted, repository.reconcilePendingAttachment("room-1", "user-me", messageId))
        assertEquals(MessageStatus.Interrupted, local.findMessage(messageId)?.status)
        assertTrue(remote.signaturePurposes.isEmpty())
        dao.updateMessageStatus(messageId, MessageStatus.Sent.name)
        assertEquals(PendingAttachmentReconciliation.Accepted, repository.reconcilePendingAttachment("room-1", "user-me", messageId))
        assertEquals(MessageStatus.Sent, local.findMessage(messageId)?.status)
    }

    @Test
    fun cachedRemoteChatRepository_keepsReconciliationResultWhenCallerIsCancelled() = runTest {
        var findCalls = 0
        var reconciliationJob: Job? = null
        val dao = FakeChatDao(
            pendingCommitFailure = IllegalStateException("write result unknown"),
            beforeFindMessage = {
                findCalls += 1
                if (findCalls == 2) error("verification query failed")
            },
            afterPendingStatusUpdate = { reconciliationJob?.cancel() },
        )
        val local = RoomChatRepository(dao)
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        var acceptance: PendingAcceptanceResult? = null
        runCatching {
            repository.uploadAndSendAttachmentWithAcceptance(
                roomId = "room-1", senderId = "user-me", senderName = "Me",
                file = AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png"),
                type = MessagePartType.Image, onPendingAcceptance = { acceptance = it },
            )
        }
        val messageId = requireNotNull(acceptance).messageId
        val job = async {
            reconciliationJob = currentCoroutineContext()[Job]
            repository.reconcilePendingAttachment("room-1", "user-me", messageId)
        }
        runCurrent()
        job.join()

        assertTrue(job.isCancelled)
        assertEquals(MessageStatus.Interrupted, local.findMessage(messageId)?.status)
        assertEquals(PendingAttachmentReconciliation.Accepted, repository.reconcilePendingAttachment("room-1", "user-me", messageId))
        assertTrue(remote.signaturePurposes.isEmpty())
    }

    @Test
    @OptIn(ExperimentalCoroutinesApi::class)
    fun cachedRemoteChatRepository_cancelReconciliationWhileWaitingForRoomLock() = runTest {
        var findCalls = 0
        val dao = FakeChatDao(
            pendingCommitFailure = IllegalStateException("write result unknown"),
            beforeFindMessage = { if (++findCalls == 2) error("verification query failed") },
        )
        val local = RoomChatRepository(dao)
        val loadStarted = CompletableDeferred<Unit>()
        val releaseLoad = CompletableDeferred<Unit>()
        val remote = FakeChatRemoteDataSource().apply {
            beforeLoadMessages = {
                loadStarted.complete(Unit)
                releaseLoad.await()
            }
        }
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        var acceptance: PendingAcceptanceResult? = null
        runCatching {
            repository.uploadAndSendAttachmentWithAcceptance(
                "room-1", "user-me", "Me",
                AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png"),
                MessagePartType.Image, onPendingAcceptance = { acceptance = it },
            )
        }
        val refresh = async { repository.refreshMessages("room-1") }
        loadStarted.await()
        val reconcile = async { repository.reconcilePendingAttachment("room-1", "user-me", requireNotNull(acceptance).messageId) }
        try {
            runCurrent()
            reconcile.cancel()
            runCurrent()
            assertTrue(reconcile.isCompleted)
            val clear = async { repository.clearLocalState() }
            runCurrent()
            assertTrue(clear.isCompleted)
            clear.await()
        } finally {
            releaseLoad.complete(Unit)
            refresh.cancelAndJoin()
        }
    }

    @Test
    fun cachedRemoteChatRepository_keepsReconciliationResultAcrossAccountChangeAfterUpdate() = runTest {
        var findCalls = 0
        val initial = session()
        val state = MutableStateFlow<AuthSession?>(initial)
        val dao = FakeChatDao(
            pendingCommitFailure = IllegalStateException("write result unknown"),
            beforeFindMessage = { if (++findCalls == 2) error("verification query failed") },
            afterPendingStatusUpdate = { state.value = session().copy(user = AuthUser("other", "other", "Other")) },
        )
        val local = RoomChatRepository(dao)
        val repository = CachedRemoteChatRepository(FakeChatRemoteDataSource(), state, local)
        var acceptance: PendingAcceptanceResult? = null
        runCatching {
            repository.uploadAndSendAttachmentWithAcceptance(
                "room-1", "user-me", "Me",
                AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png"),
                MessagePartType.Image, onPendingAcceptance = { acceptance = it },
            )
        }
        val messageId = requireNotNull(acceptance).messageId
        assertTrue(runCatching { repository.reconcilePendingAttachment("room-1", "user-me", messageId) }.isFailure)
        assertEquals(MessageStatus.Interrupted, local.findMessage(messageId)?.status)
        state.value = initial
        assertEquals(PendingAttachmentReconciliation.Accepted, repository.reconcilePendingAttachment("room-1", "user-me", messageId))
    }

    @Test
    fun cachedRemoteChatRepository_reconcilesUnknownConservativelyAcrossFailures() = runTest {
        for (scenario in listOf("missing", "status", "query", "account", "room", "cleared")) {
            var findCalls = 0
            var failVerification = true
            val dao = FakeChatDao(
                pendingCommitFailure = IllegalStateException("write result unknown"),
                beforeFindMessage = {
                    findCalls += 1
                    if (findCalls == 2 || (findCalls > 2 && scenario == "query" && failVerification)) error("verification query failed")
                },
            )
            val local = RoomChatRepository(dao)
            val remote = FakeChatRemoteDataSource()
            val state = MutableStateFlow<AuthSession?>(session())
            val repository = CachedRemoteChatRepository(remote, state, local)
            var acceptance: PendingAcceptanceResult? = null
            runCatching {
                repository.uploadAndSendAttachmentWithAcceptance(
                    roomId = "room-1", senderId = "user-me", senderName = "Me",
                    file = AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png"),
                    type = MessagePartType.Image, onPendingAcceptance = { acceptance = it },
                )
            }
            val messageId = requireNotNull(acceptance).messageId
            when (scenario) {
                "missing" -> dao.clearMessages()
                "status" -> dao.updateMessageStatus(messageId, MessageStatus.Sent.name)
                "account" -> state.value = session().copy(user = AuthUser("other", "other", "Other"))
                "cleared" -> repository.clearLocalState()
            }

            val result = runCatching {
                repository.reconcilePendingAttachment(if (scenario == "room") "other-room" else "room-1", "user-me", messageId)
            }
            assertTrue("scenario=$scenario", result.isFailure)
            if (scenario == "missing") assertTrue(runCatching { repository.reconcilePendingAttachment("room-1", "user-me", messageId) }.isFailure)
            if (scenario == "status") assertEquals(MessageStatus.Sent, local.findMessage(messageId)?.status)
            if (scenario == "query") {
                failVerification = false
                assertEquals(PendingAttachmentReconciliation.Accepted, repository.reconcilePendingAttachment("room-1", "user-me", messageId))
            }
            assertTrue("scenario=$scenario", remote.signaturePurposes.isEmpty())
        }
    }

    @Test
    fun cachedRemoteChatRepository_notifiesAfterCommitBeforePropagatingCancellation() = runTest {
        var uploadJob: Job? = null
        val dao = FakeChatDao(afterPendingCommit = { uploadJob?.cancel() })
        val local = RoomChatRepository(dao)
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        var acceptance: PendingAcceptanceResult? = null
        var acceptedStoredSource = false

        val upload = async {
            uploadJob = currentCoroutineContext()[Job]
            repository.uploadAndSendAttachmentWithAcceptance(
                roomId = "room-1",
                senderId = "user-me",
                senderName = "Me",
                file = AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png"),
                type = MessagePartType.Image,
                onPendingAcceptance = {
                    acceptance = it
                    val pending = dao.pendingMessage("room-1")?.toDomain()
                    acceptedStoredSource = pending?.parts?.single()?.attachment?.localPath == "/tmp/pasted.png"
                },
            )
        }
        runCurrent()
        upload.join()

        assertTrue(upload.isCancelled)
        assertTrue(acceptance is PendingAcceptanceResult.Accepted)
        assertTrue(acceptedStoredSource)
        assertEquals(MessageStatus.Interrupted, local.messages("room-1").first().single().status)
        assertTrue(remote.signaturePurposes.isEmpty())
    }

    @Test
    fun cancelledAcceptedUpload_isFailedBeforeSendAndKeepsRetrySource() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource().apply { realUploadSignature = true }
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        val started = CompletableDeferred<Unit>()
        val wait = CompletableDeferred<Unit>()
        remote.beforeUpload = { started.complete(Unit); wait.await() }
        val upload = async {
            repository.uploadAndSendAttachmentWithAcceptance(
                roomId = "room-1",
                senderId = "user-me",
                senderName = "Me",
                file = AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png"),
                type = MessagePartType.Image,
                onPendingAcceptance = {},
            )
        }
        started.await()
        upload.cancelAndJoin()

        // 发送请求尚未发出（仍在上传阶段）时取消：服务端不可能已收到消息，直接标记失败即可重试，
        // 不能显示“可能已送达”的 Interrupted 提示（用户在气泡上取消上传会走这条路径）。
        val failed = local.messages("room-1").first().single()
        assertEquals(MessageStatus.Failed, failed.status)
        assertEquals("/tmp/pasted.png", failed.parts.single().attachment?.localPath)
        assertEquals(0, remote.richSendCalls)
    }

    @Test
    fun cancelledAcceptedSend_isInterruptedAfterAttachmentUpload() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource().apply { realUploadSignature = true }
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        val started = CompletableDeferred<Unit>()
        val wait = CompletableDeferred<Unit>()
        remote.beforeRichSend = { started.complete(Unit); wait.await() }
        val upload = async {
            repository.uploadAndSendAttachmentWithAcceptance(
                roomId = "room-1",
                senderId = "user-me",
                senderName = "Me",
                file = AttachmentUploadPayload("image".encodeToByteArray(), "pasted.png", "image/png", localPath = "/tmp/pasted.png"),
                type = MessagePartType.Image,
                onPendingAcceptance = {},
            )
        }
        started.await()
        upload.cancelAndJoin()

        val interrupted = local.messages("room-1").first().single()
        assertEquals(MessageStatus.Interrupted, interrupted.status)
        assertTrue(interrupted.parts.single().attachment!!.key.startsWith("messages/"))
        assertEquals("/tmp/pasted.png", interrupted.parts.single().attachment?.localPath)
    }

    @Test
    fun pendingStatusRecovery_doesNotOverwriteChangedRecord() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val pending = message("local-status", 1).copy(status = MessageStatus.Pending, senderId = "user-me")
        local.upsertMessage(pending.copy(status = MessageStatus.Sent))
        local.updatePendingMessageStatus(pending, MessageStatus.Interrupted)
        assertEquals(MessageStatus.Sent, local.findMessage(pending.id)?.status)

        local.upsertMessage(pending.copy(senderId = "another-account"))
        local.updatePendingMessageStatus(pending, MessageStatus.Interrupted)
        assertEquals(MessageStatus.Pending, local.findMessage(pending.id)?.status)
    }

    @Test
    fun cachedRemoteChatRepository_retryAfterRichSendFailureKeepsCaptionAndPartPosition() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource().apply { failNextSend = true }
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)

        val error = runCatching {
            repository.uploadAndSendAttachment(
                roomId = "room-1",
                senderId = "user-me",
                senderName = "Me",
                file = AttachmentUploadPayload("attachment".encodeToByteArray(), "report.pdf", "application/pdf"),
                type = MessagePartType.File,
                text = "caption",
            )
        }.exceptionOrNull()
        val failed = local.messages("room-1").first().single()
        val firstSendContent = remote.lastRichContent
        val resent = repository.resendMessage(failed.id)

        assertEquals("send failed", error?.message)
        assertEquals("caption", failed.text)
        assertEquals(listOf(0), failed.parts.map { it.position })
        assertEquals("caption", firstSendContent)
        assertEquals("m2", resent?.id)
        assertEquals(2, remote.richSendCalls)
        assertEquals("caption", remote.lastRichContent)
        assertEquals(listOf(0), remote.lastRichParts.map { it.position })
    }

    @Test
    fun cachedRemoteChatRepository_sendsAttachmentWithoutCaptionAsNullContent() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)

            repository.sendAttachmentReference(
                roomId = "room-1",
                senderId = "user-me",
                senderName = "Me",
                text = null,
                parts =
                    listOf(
                        MessagePart(
                            position = 0,
                            type = MessagePartType.File,
                            attachment =
                                MessageAttachment(
                                    key = "messages/room-1/files_20260705/a.pdf",
                                    name = "a.pdf",
                                ),
                        ),
                    ),
            )

            assertEquals(null, remote.lastRichContent)
            assertEquals(listOf(MessagePartType.File), remote.lastRichParts.map { it.type })
        }

    @Test
    fun cachedRemoteChatRepository_loadOlderIgnoresDuplicateRemotePage() =
        runTest {
            val messageId = "00000000-0000-4000-8000-000000000002"
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            remote.latestPage =
                listOf(
                    BackendChatMessage(
                        id = messageId,
                        roomId = "room-1",
                        senderId = "user-a",
                        content = "seed",
                        createdAt = "2026-07-04T00:00:00Z",
                    ),
                )
            remote.olderPage = remote.latestPage.orEmpty()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)

            repository.refreshMessages("room-1")
            val loaded = repository.loadOlderMessages("room-1")

            assertEquals(false, loaded)
            assertEquals(messageId, remote.lastBeforeId)
            assertEquals(listOf(messageId), repository.messages("room-1").first().map { it.id })
        }

    @Test
    fun cachedRemoteChatRepository_loadOlderAppendsHistoryWithoutLosingLatest() =
        runTest {
            val latestId = "00000000-0000-4000-8000-000000000002"
            val olderId = "00000000-0000-4000-8000-000000000001"
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            remote.latestPage =
                listOf(
                    BackendChatMessage(
                        id = latestId,
                        roomId = "room-1",
                        senderId = "user-a",
                        senderUsername = "alice",
                        content = "latest",
                        createdAt = "2026-07-04T00:00:00Z",
                    ),
                )
            remote.olderPage =
                listOf(
                    BackendChatMessage(
                        id = olderId,
                        roomId = "room-1",
                        senderId = "user-a",
                        senderUsername = "alice",
                        content = "older",
                        createdAt = "2026-07-03T00:00:00Z",
                    ),
                )
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)

            repository.refreshMessages("room-1")
            val loaded = repository.loadOlderMessages("room-1")

            assertEquals(true, loaded)
            assertEquals(latestId, remote.lastBeforeId)
            assertEquals(listOf(olderId, latestId), repository.messages("room-1").first().map { it.id })
        }

    @Test
    fun cachedRemoteChatRepository_loadOlderDoesNotRequestWithoutUuidCursor() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource().apply { latestPage = emptyList() }
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            repository.refreshMessages("room-1")
            local.applyIncomingMessage(
                ChatMessage(
                    id = "local-failed-attachment",
                    roomId = "room-1",
                    senderId = "user-me",
                    senderName = "Me",
                    text = "failed",
                    status = MessageStatus.Failed,
                    createdAt = Instant.parse("2026-07-03T00:00:00Z"),
                ),
                currentUserId = "user-me",
            )

            val loaded = repository.loadOlderMessages("room-1")

            assertEquals(false, loaded)
            assertEquals(null, remote.lastBeforeId)
        }

    @Test
    fun cachedRemoteChatRepository_loadOlderSkipsLocalPlaceholderForUuidCursor() =
        runTest {
            val latestId = "00000000-0000-4000-8000-000000000002"
            val olderId = "00000000-0000-4000-8000-000000000001"
            val localId = "local-failed-attachment"
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource().apply {
                latestPage =
                    listOf(
                        BackendChatMessage(
                            id = latestId,
                            roomId = "room-1",
                            senderId = "user-a",
                            content = "latest",
                            createdAt = "2026-07-04T00:00:00Z",
                        ),
                    )
                olderPage =
                    listOf(
                        BackendChatMessage(
                            id = olderId,
                            roomId = "room-1",
                            senderId = "user-a",
                            content = "older",
                            createdAt = "2026-07-02T00:00:00Z",
                        ),
                    )
            }
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            repository.refreshMessages("room-1")
            local.applyIncomingMessage(
                ChatMessage(
                    id = localId,
                    roomId = "room-1",
                    senderId = "user-me",
                    senderName = "Me",
                    text = "failed",
                    status = MessageStatus.Failed,
                    createdAt = Instant.parse("2026-07-03T00:00:00Z"),
                ),
                currentUserId = "user-me",
            )

            val loaded = repository.loadOlderMessages("room-1")

            assertEquals(true, loaded)
            assertEquals(latestId, remote.lastBeforeId)
            assertEquals(listOf(olderId, localId, latestId), repository.messages("room-1").first().map { it.id })
        }

    @Test
    fun messageContext_isReturnedSortedButNeverWrittenToLocalCache() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            repository.refreshMessages("room-1")
            remote.aroundPage =
                listOf(
                    BackendChatMessage(id = "far-3", roomId = "room-1", senderId = "user-a", content = "newer", createdAt = "2026-01-01T00:00:03Z"),
                    BackendChatMessage(id = "far-2", roomId = "room-1", senderId = "user-a", content = "target", createdAt = "2026-01-01T00:00:02Z", isPinned = true),
                    BackendChatMessage(id = "far-1", roomId = "room-1", senderId = "user-a", content = "older", createdAt = "2026-01-01T00:00:01Z"),
                )

            val context = repository.fetchMessageContext("room-1", "far-2")

            assertEquals(listOf("far-1", "far-2", "far-3"), context.map { it.id })
            assertEquals("far-2" to com.redcode.im.androidapp.data.chat.MESSAGE_CONTEXT_LIMIT, remote.aroundRequests.single())
            // 上下文窗口与缓存不连续：缓存仍只有原来的最新消息。
            assertEquals(listOf("m1"), local.messages("room-1").first().map { it.id })
        }

    @Test
    fun messageContext_404AndMissingTargetMapToUnavailable() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)

            val notFound = runCatching { repository.fetchMessageContext("room-1", "gone") }.exceptionOrNull()
            assertTrue(notFound is com.redcode.im.androidapp.data.chat.MessageUnavailableException)

            // 旧服务端忽略 around_id、返回最新一页：目标不在结果中同样视为不可定位。
            remote.aroundPage = listOf(BackendChatMessage(id = "latest", roomId = "room-1", senderId = "user-a", content = "x", createdAt = "2026-01-01T00:00:00Z"))
            val ignored = runCatching { repository.fetchMessageContext("room-1", "gone") }.exceptionOrNull()
            assertTrue(ignored is com.redcode.im.androidapp.data.chat.MessageUnavailableException)
        }

    @Test
    fun pinnedMessages_resolveServerListAndNullWhenUnsupported() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)

            assertEquals(null, repository.fetchPinnedMessages("room-1"))
            remote.pinnedList =
                listOf(
                    BackendChatMessage(id = "p2", roomId = "room-1", senderId = "user-a", content = "第二条完整内容", createdAt = "2026-01-01T00:00:02Z", isPinned = true, pinnedAt = "2026-01-03T00:00:00Z"),
                    BackendChatMessage(id = "p1", roomId = "room-1", senderId = "user-a", content = "第一条", createdAt = "2026-01-01T00:00:01Z", isPinned = true, pinnedAt = "2026-01-02T00:00:00Z"),
                )
            val pinned = repository.fetchPinnedMessages("room-1").orEmpty()
            assertEquals(listOf("p2", "p1"), pinned.map { it.id })
            assertEquals("第二条完整内容", pinned.first().text)
            assertTrue(local.messages("room-1").first().isEmpty())
        }

    @Test
    fun realtimeCache_delegatesEveryEventToLocalStore() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val repository = CachedRemoteChatRepository(FakeChatRemoteDataSource(), MutableStateFlow(session()), local)
            val cache = com.redcode.im.androidapp.realtime.RoomRealtimeChatCache(chatRepository = repository, localRepository = local)
            val incoming =
                com.redcode.im.androidapp.core.model.ChatMessage(
                    id = "rt-1",
                    roomId = "room-rt",
                    senderId = "peer",
                    senderName = "Peer",
                    text = "hola",
                    status = com.redcode.im.androidapp.core.model.MessageStatus.Sent,
                    createdAt = java.time.Instant.parse("2026-11-20T10:00:00Z"),
                )
            cache.applyIncomingMessage(incoming, currentUserId = "user-me")
            assertEquals(listOf("rt-1"), local.messages("room-rt").first().map { it.id })
            cache.updateMessageEdit("room-rt", "rt-1", "editado", java.time.Instant.parse("2026-11-20T10:01:00Z"))
            assertEquals("editado", local.messages("room-rt").first().single().text)
            cache.applyReactionUpdate("room-rt", "rt-1", "👍", "peer", added = true, currentUserId = "user-me")
            cache.markRead("room-rt")
            cache.setMarkedUnread("room-rt", marked = true)
            cache.markAllRead()
            cache.markMessageRecalledByAdmin("room-rt", "rt-1")
            cache.markMessageDeleted("room-rt", "rt-1")
            cache.refreshChats()
            cache.refreshChatFolders()
            cache.removeRoom("room-rt")
            assertTrue(local.messages("room-rt").first().isEmpty())
        }

    // ---- 撤回 / 删除 / 编辑会话末条时更新列表预览（与 iOS / macOS 018 T092 对齐） ----

    private class PreviewFixture(
        val local: RoomChatRepository,
        val remote: FakeChatRemoteDataSource,
        val cache: com.redcode.im.androidapp.realtime.RoomRealtimeChatCache,
    ) {
        var fetches = 0
        /** 重读 `/chats` 前一刻的列表预览（证明占位先于服务端结果生效）。 */
        val previewsBeforeFetch = mutableListOf<String?>()
    }

    private suspend fun previewFixture(
        scope: kotlinx.coroutines.CoroutineScope? = null,
        entitlements: com.redcode.im.androidapp.data.entitlements.Entitlements = com.redcode.im.androidapp.data.entitlements.Entitlements.None,
    ): PreviewFixture {
        val local = RoomChatRepository(FakeChatDao(), entitlements = { entitlements })
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        val cache = com.redcode.im.androidapp.realtime.RoomRealtimeChatCache(chatRepository = repository, localRepository = local, reconcileScope = scope)
        val fixture = PreviewFixture(local, remote, cache)
        remote.beforeFetchChats = {
            fixture.fetches += 1
            fixture.previewsBeforeFetch += local.findSummary("room-1")?.lastMessagePreview
        }
        local.appendOlderMessages("room-1", listOf(message("m1", 1), message("m2", 2).copy(text = "原文-末条")))
        local.upsertSummary(
            ChatSummary(
                roomId = "room-1",
                title = "A",
                roomType = ChatRoomType.Direct,
                lastMessagePreview = "原文-末条",
                updatedAt = Instant.ofEpochMilli(2),
                lastMessageId = "m2",
                lastMessageSenderId = "user-1",
                lastMessageSenderName = "Alice",
                lastMessageType = "text",
            ),
        )
        return fixture
    }

    private val deletedPlaceholder get() = com.redcode.im.androidapp.ui.i18n.AppText.string(com.redcode.im.androidapp.R.string.message_deleted)

    @Test fun recallLastMessage_placeholderThenResyncFromServer() = runTest {
        val f = previewFixture()
        f.cache.markMessageRecalled("room-1", "m2", reason = MessageDeletedReason.RECALL, retain = false)
        assertEquals(1, f.fetches)
        // 先换占位、去掉旧末条发送者与类型，再按服务端重读。
        assertEquals(listOf(deletedPlaceholder), f.previewsBeforeFetch)
        assertEquals("seed", f.local.findSummary("room-1")!!.lastMessagePreview)
    }

    @Test fun recallLastMessage_placeholderDropsSenderAndType() = runTest {
        val f = previewFixture()
        f.remote.failNextFetchChats = true
        f.cache.markMessageRecalled("room-1", "m2", reason = MessageDeletedReason.RECALL, retain = false)
        // 重读失败只记日志，占位保留。
        val summary = f.local.findSummary("room-1")!!
        assertEquals(deletedPlaceholder, summary.lastMessagePreview)
        assertNull(summary.lastMessageSenderId)
        assertNull(summary.lastMessageSenderName)
        assertNull(summary.lastMessageType)
        assertEquals("m2", summary.lastMessageId)
        assertEquals(Instant.ofEpochMilli(2), summary.updatedAt)
    }

    @Test fun recallNonLastMessage_keepsPreviewAndDoesNotResync() = runTest {
        val f = previewFixture()
        f.cache.markMessageRecalled("room-1", "m1", reason = MessageDeletedReason.RECALL, retain = false)
        f.cache.markMessageRecalledByAdmin("room-1", "m1")
        assertEquals(0, f.fetches)
        assertEquals("原文-末条", f.local.findSummary("room-1")!!.lastMessagePreview)
        assertTrue(f.local.findMessage("m1")!!.isDeleted)
    }

    @Test fun adminRecallLastMessage_usesAdminPlaceholder() = runTest {
        val f = previewFixture()
        f.cache.markMessageRecalledByAdmin("room-1", "m2")
        assertEquals(listOf(com.redcode.im.androidapp.ui.i18n.AppText.string(com.redcode.im.androidapp.R.string.message_recalled_by_admin)), f.previewsBeforeFetch)
        assertEquals(1, f.fetches)
        // 撤回事件带 deleted_reason = 2 也走管理员占位。
        val g = previewFixture()
        g.cache.markMessageRecalled("room-1", "m2", reason = MessageDeletedReason.ADMIN_RECALL, retain = true)
        assertEquals(listOf(com.redcode.im.androidapp.ui.i18n.AppText.string(com.redcode.im.androidapp.R.string.message_recalled_by_admin)), g.previewsBeforeFetch)
    }

    @Test fun recallLastMessage_entitledAccountKeepsOriginalOnlyInChat() = runTest {
        val f = previewFixture(entitlements = fullRetention)
        f.remote.failNextFetchChats = true
        f.cache.markMessageRecalled("room-1", "m2", reason = MessageDeletedReason.RECALL, retain = true)
        // 会话页保留原文；列表预览与服务端末条口径一致，不保留原文。
        assertEquals("原文-末条", f.local.findMessage("m2")!!.retainedText)
        assertEquals(deletedPlaceholder, f.local.findSummary("room-1")!!.lastMessagePreview)
    }

    @Test fun deletedForPeerRetained_replacesLastPreview_peerClearKeepsIt() = runTest {
        val f = previewFixture(entitlements = fullRetention)
        f.cache.markHistoryRetained("room-1", until = Instant.ofEpochMilli(5), reason = MessageDeletedReason.DELETED_FOR_BOTH)
        assertEquals(listOf(deletedPlaceholder), f.previewsBeforeFetch)
        assertEquals(1, f.fetches)

        // 对方清空（3）且保留：服务端仍把它当末条，预览不动、不重读。
        val g = previewFixture(entitlements = fullRetention)
        g.cache.markHistoryRetained("room-1", until = Instant.ofEpochMilli(5), reason = MessageDeletedReason.CLEARED)
        assertEquals(0, g.fetches)
        assertEquals("原文-末条", g.local.findSummary("room-1")!!.lastMessagePreview)

        // 截止时间早于末条：末条不受影响。
        val h = previewFixture(entitlements = fullRetention)
        h.cache.markHistoryRetained("room-1", until = Instant.ofEpochMilli(1), reason = MessageDeletedReason.DELETED_FOR_BOTH)
        assertEquals(0, h.fetches)
        assertEquals("原文-末条", h.local.findSummary("room-1")!!.lastMessagePreview)
    }

    @Test fun editLastMessage_updatesPreview_nonLastKeepsIt() = runTest {
        val f = previewFixture()
        f.cache.updateMessageEdit("room-1", "m1", "改过的第一条", Instant.ofEpochMilli(10))
        assertEquals("原文-末条", f.local.findSummary("room-1")!!.lastMessagePreview)
        f.cache.updateMessageEdit("room-1", "m2", "改过的末条", Instant.ofEpochMilli(11))
        val summary = f.local.findSummary("room-1")!!
        assertEquals("改过的末条", summary.lastMessagePreview)
        assertEquals("Alice", summary.lastMessageSenderName)
        assertEquals(0, f.fetches)
    }

    @Test fun batchRecallOfLastMessages_coalescesIntoOneResync() = runTest {
        // backgroundScope 的任务不会被 advanceUntilIdle 推进，这里直接用测试作用域。
        val f = previewFixture(scope = this)
        // 批量撤回：每撤回一条，末条都会变；连续事件只发一次 `/chats`。
        f.cache.markMessageRecalled("room-1", "m2", reason = MessageDeletedReason.RECALL, retain = false)
        f.local.updateSummary("room-1") { it.copy(lastMessageId = "m1", lastMessagePreview = "m1") }
        f.cache.markMessageRecalled("room-1", "m1", reason = MessageDeletedReason.RECALL, retain = false)
        f.cache.removeMessages("room-1", listOf("m1"))
        assertEquals(0, f.fetches)
        advanceUntilIdle()
        assertEquals(1, f.fetches)
        // 请求完成后再来的事件另排一次。
        f.local.updateSummary("room-1") { it.copy(lastMessageId = "m2", lastMessagePreview = "x") }
        f.cache.markMessageRecalledByAdmin("room-1", "m2")
        advanceUntilIdle()
        assertEquals(2, f.fetches)
    }

    /** 011 T044：`room_updated` 等列表事件走同一个合并入口——连续多条只发一次 `/chats`，且不阻塞后续事件处理。 */
    @Test fun roomUpdatedBurst_coalescesIntoOneResyncWithoutBlocking() = runTest {
        val f = previewFixture(scope = this)
        val processor =
            com.redcode.im.androidapp.realtime.RealtimeEventProcessor(
                chatCache = f.cache,
                contactsRepository = com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository(),
                currentUserIdProvider = { "user-me" },
            )
        fun event(type: String) =
            com.redcode.im.androidapp.realtime.WebSocketServerEvent(
                type = type,
                payload = kotlinx.serialization.json.buildJsonObject { put("type", kotlinx.serialization.json.JsonPrimitive(type)); put("room_id", kotlinx.serialization.json.JsonPrimitive("room-1")) },
            )
        processor.handle(event("room_updated"))
        processor.handle(event("room_updated"))
        processor.handle(event("room_created"))
        processor.handle(event("friend_profile_updated"))
        // 事件处理已返回，请求还在去抖窗口里（串行事件循环不再被同步重读阻塞）。
        assertEquals(0, f.fetches)
        advanceUntilIdle()
        assertEquals(1, f.fetches)
        assertNull(processor.lastError)
    }

    /**
     * 011 T032 观察 O1：历史接口不带回应，本地计数只靠 WS 增量。旧服务端对重复添加同一回应也会广播 add，
     * 增量被累加两次（👍 2，库里 1 行，重启不恢复）；事件之后按服务端汇总校正。
     */
    @Test
    fun realtimeReactionUpdate_duplicatedAddIsCorrectedByServerSummary() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            val cache = com.redcode.im.androidapp.realtime.RoomRealtimeChatCache(chatRepository = repository, localRepository = local)
            local.upsertMessage(message("m-voice", 1))
            remote.serverReactions = listOf(MessageReactionSummary("👍", 1L, hasSelf = false))

            repeat(2) { cache.applyReactionUpdate("room-1", "m-voice", "👍", "peer", added = true, currentUserId = "user-me") }

            assertEquals(listOf(MessageReactionSummary("👍", 1L, hasSelf = false)), local.findMessage("m-voice")!!.reactions)
            assertEquals(listOf("room-1:m-voice", "room-1:m-voice"), remote.fetchedReactions)
        }

    @Test
    fun realtimeReactionUpdate_correctsStaleCachedCountAndHasSelf() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            val cache = com.redcode.im.androidapp.realtime.RoomRealtimeChatCache(chatRepository = repository, localRepository = local)
            // 以前累加错的缓存（重启后仍是 2），下一次该消息有回应事件时整体校正为服务端值。
            local.upsertMessage(message("m-1", 1).copy(reactions = listOf(MessageReactionSummary("👍", 2L, hasSelf = false))))
            remote.serverReactions =
                listOf(MessageReactionSummary("👍", 1L, hasSelf = false), MessageReactionSummary("❤️", 2L, hasSelf = true))

            cache.applyReactionUpdate("room-1", "m-1", "❤️", "peer", added = true, currentUserId = "user-me")

            assertEquals(remote.serverReactions, local.findMessage("m-1")!!.reactions)
        }

    @Test
    fun realtimeReactionUpdate_keepsDeltaWhenSummaryUnavailableOrFails() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            val cache = com.redcode.im.androidapp.realtime.RoomRealtimeChatCache(chatRepository = repository, localRepository = local)
            local.upsertMessage(message("m-1", 1))

            // 服务端不支持（null）：保留增量结果。
            remote.serverReactions = null
            cache.applyReactionUpdate("room-1", "m-1", "👍", "peer", added = true, currentUserId = "user-me")
            assertEquals(listOf(MessageReactionSummary("👍", 1L, hasSelf = false)), local.findMessage("m-1")!!.reactions)

            // 请求失败：不抛出、不影响事件处理，保留增量结果。
            remote.failFetchReactions = true
            cache.applyReactionUpdate("room-1", "m-1", "👍", "peer-2", added = true, currentUserId = "user-me")
            assertEquals(listOf(MessageReactionSummary("👍", 2L, hasSelf = false)), local.findMessage("m-1")!!.reactions)
        }

    @Test
    fun realtimeReactionUpdate_skipsServerSummaryForUncachedMessageOrOtherRoom() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            val cache = com.redcode.im.androidapp.realtime.RoomRealtimeChatCache(chatRepository = repository, localRepository = local)
            local.upsertMessage(message("m-1", 1))
            remote.serverReactions = listOf(MessageReactionSummary("👍", 1L))

            cache.applyReactionUpdate("room-1", "not-cached", "👍", "peer", added = true, currentUserId = "user-me")
            cache.applyReactionUpdate("room-2", "m-1", "👍", "peer", added = true, currentUserId = "user-me")

            assertEquals(emptyList<String>(), remote.fetchedReactions)
        }

    @Test
    fun refreshMessageReactions_dropsResultAfterAccountSwitch() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val state = MutableStateFlow<AuthSession?>(session())
            val repository = CachedRemoteChatRepository(remote, state, local)
            local.upsertMessage(message("m-1", 1))
            remote.serverReactions = listOf(MessageReactionSummary("👍", 5L))
            remote.beforeFetchReactions = { state.value = session().copy(user = AuthUser("other", "other", "Other")) }

            repository.refreshMessageReactions("room-1", "m-1")

            assertTrue(local.findMessage("m-1")!!.reactions.isEmpty())
        }

    @Test
    fun realtimePinUpdate_notifiesPinnedChangesEvenWhenMessageIsNotCached() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val repository = CachedRemoteChatRepository(FakeChatRemoteDataSource(), MutableStateFlow(session()), local)
            val cache = com.redcode.im.androidapp.realtime.RoomRealtimeChatCache(chatRepository = repository, localRepository = local)
            val changes = mutableListOf<String>()
            val collector =
                launch(kotlinx.coroutines.test.UnconfinedTestDispatcher(testScheduler)) {
                    repository.pinnedMessageChanges.collect { changes += it }
                }

            cache.updateMessagePin("room-1", "not-cached", pinned = true, pinnedAt = java.time.Instant.EPOCH, pinnedBy = "u1")

            assertEquals(listOf("room-1"), changes)
            assertTrue(local.messages("room-1").first().isEmpty())
            collector.cancel()
        }

    @Test
    fun unpinningMessageOutsideCache_doesNotInsertIsolatedMessage() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
            repository.refreshMessages("room-1")

            repository.setMessagePinned("room-1", "far-away", pinned = false)

            assertEquals(false, remote.pinned)
            assertEquals(listOf("m1"), local.messages("room-1").first().map { it.id })
        }

    @Test
    fun cachedRemoteChatRepository_persistsMessageActions() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)

            repository.refreshMessages("room-1")
            repository.setMessagePinned("room-1", "m1", pinned = true)
            repository.setReaction("room-1", "m1", "👍", selected = true)
            repository.setMessagePinned("room-1", "m1", pinned = false)

            val message = repository.messages("room-1").first().single()
            assertEquals(false, message.isPinned)
            assertEquals(null, message.pinnedBy)
            assertEquals("👍", message.reactions.single().reactionKey)
            assertEquals(1L, message.reactions.single().count)
            assertEquals(true, message.reactions.single().hasSelf)
            assertEquals(false, remote.pinned)
            assertEquals("👍", remote.lastReactionKey)

            repository.deleteMessage("room-1", "m1")
            assertEquals(true, repository.messages("room-1").first().single().isDeleted)
        }

    @Test
    fun cachedRemoteChatRepository_persistsChatSummaryActions() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)

            repository.refreshChats()
            repository.setChatPinned("room-1", pinned = true)
            repository.setChatMuted("room-1", muted = true)

            val summary = repository.chats.first().single()
            assertEquals(true, summary.isPinned)
            assertEquals(true, summary.isMuted)
            assertEquals(true, remote.roomPinned)
            assertEquals(2, remote.lastNotificationSettings)
            assertEquals("access-token", remote.tokens.distinct().single())
        }

    @Test
    fun cachedRemoteChatRepository_completesArchiveClearForwardAndDelegates() =
        runTest {
            val local = RoomChatRepository(FakeChatDao())
            val remote = FakeChatRemoteDataSource()
            val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)

            repository.refreshChats()
            repository.refreshMessages("room-1")

            repository.setChatArchived("room-1", archived = true)
            assertEquals(listOf("room-1"), remote.archivedRooms)
            assertEquals(emptyList<ChatSummary>(), repository.chats.first())

            repository.setChatArchived("room-1", archived = false)
            assertEquals(listOf("room-1"), remote.restoredRooms)
            assertEquals("Room 1", repository.chats.first().single().title)

            assertEquals(1L, repository.clearMessages("room-1"))
            assertEquals(emptyList<ChatMessage>(), repository.messages("room-1").first())
            assertEquals("暂无消息", repository.chats.first().single().lastMessagePreview)

            repository.refreshChats()
            repository.refreshMessages("room-1")
            val forwarded = repository.forwardMessage(targetRoomId = "room-1", originalMessageId = "m1")
            assertEquals("m-forwarded", forwarded.id)
            assertEquals("m-forwarded", repository.messages("room-1").first().last().id)

            repository.fetchMessageReads("room-1", "m1")
            repository.favoriteMessage("room-1", "m1", favorite = true)
            repository.fetchFavorites()
            repository.searchMessagesGlobal(query = "seed", roomId = null, limit = 10)
            repository.searchSuggestions("se")
            repository.fetchTrendingKeywords()

            assertEquals(1, remote.readsCalls)
            assertEquals(1, remote.favoriteCalls)
            assertEquals(1, remote.favoritesCalls)
            assertEquals(1, remote.globalSearchCalls)
            assertEquals(1, remote.suggestionCalls)
            assertEquals(1, remote.trendingCalls)
        }

    @Test
    fun cachedRemoteContactsRepository_persistsRemoteContactsAndRequests() =
        runTest {
            val local = RoomContactsRepository(FakeContactDao())
            val remote = FakeFriendRemoteDataSource()
            val repository = CachedRemoteContactsRepository(remote, MutableStateFlow(session()), local)

            repository.refreshContacts()
            repository.refreshFriendRequests()
            val results = repository.search("bob")
            repository.sendFriendRequest("user-c", "hi")
            repository.respondFriendRequest("req-1", accept = true)
            val roomId = repository.ensurePrivateChat("user-b")

            assertEquals("Bob", repository.contacts.first().single().displayName)
            assertEquals("Bob", results.single().displayName)
            val kept = repository.incomingRequests.value.single()
            assertEquals("req-1", kept.id)
            assertEquals(FriendRequestStatus.Accepted, kept.status)
            assertEquals("Cici", repository.outgoingRequests.value.single().counterpartyDisplayName)
            assertEquals("room-private", roomId)
            assertEquals("access-token", remote.tokens.distinct().single())

            repository.clearLocalState()
            assertEquals(emptyList<Contact>(), repository.contacts.first())
            assertEquals(emptyList<Any>(), repository.incomingRequests.value)
            assertEquals(emptyList<Any>(), repository.outgoingRequests.value)
        }

    @Test
    fun cachedRemoteContactsRepository_sendKeepsHandledOutgoingRequests() =
        runTest {
            // 011 T038：发出的 Tab 按处理日期分组显示已处理申请，发送新申请后已处理记录不能在下次刷新前消失。
            val remote =
                FakeFriendRemoteDataSource().apply {
                    outgoingHistory =
                        listOf(
                            BackendFriendRequest(
                                id = "req-old",
                                requester = BackendUser(id = "user-me", username = "me"),
                                addressee = BackendUser(id = "user-d", username = "dora", nickname = "Dora"),
                                status = "accepted",
                                isIncoming = false,
                                createdAt = "2026-11-30T08:00:00Z",
                                respondedAt = "2026-12-01T08:00:00Z",
                            ),
                        )
                }
            val repository = CachedRemoteContactsRepository(remote, MutableStateFlow(session()), RoomContactsRepository(FakeContactDao()))

            repository.refreshFriendRequests()
            repository.sendFriendRequest("user-c", "hi")

            assertEquals(listOf("req-out", "req-old"), repository.outgoingRequests.value.map { it.id })
            assertEquals(FriendRequestStatus.Accepted, repository.outgoingRequests.value.last().status)
        }

    @Test
    fun cachedRemoteContactsRepository_persistsFriendRemarkToLocalCache() =
        runTest {
            // 真机复现（2026-11-20 v3 验收）：联系人缓存表不存 remark，导致 FriendRemarks 恒为空，群聊发送者不显示备注。
            val local = RoomContactsRepository(FakeContactDao())
            val remote = FakeFriendRemoteDataSource().apply { friendRemark = "客户-验收B" }
            val repository = CachedRemoteContactsRepository(remote, MutableStateFlow(session()), local)

            repository.refreshContacts()

            // 备注已持久化到本地缓存（v18 remark 列），不再只存在内存镜像里。
            assertEquals("客户-验收B", local.contacts.first().single().remark)
            val contact = repository.contacts.first().single()
            assertEquals("客户-验收B", contact.remark)
            assertEquals("客户-验收B", contact.displayName)
            assertEquals(mapOf("user-b" to "客户-验收B"), repository.contacts.first().friendRemarkMap())
        }

    @Test
    fun cachedRemoteContactsRepository_remarkUpdateDeleteAndClearReflectImmediately() =
        runTest {
            val local = RoomContactsRepository(FakeContactDao())
            val remote = FakeFriendRemoteDataSource().apply { friendRemark = "客户-验收B" }
            val repository = CachedRemoteContactsRepository(remote, MutableStateFlow(session()), local)
            repository.refreshContacts()

            repository.updateFriendRemark("user-b", "客户-验收B2")
            assertEquals("客户-验收B2", repository.contacts.first().single().remark)
            assertEquals("客户-验收B2", repository.contacts.first().single().displayName)

            // 改备注后的列表刷新失败（离线）时，备注仍以内存镜像为准立即生效。
            remote.failFetchFriends = true
            repository.updateFriendRemark("user-b", "客户-验收B3")
            assertEquals("客户-验收B3", repository.contacts.first().single().remark)

            // 清空备注：回落昵称。
            remote.failFetchFriends = false
            repository.updateFriendRemark("user-b", "  ")
            assertEquals(null, repository.contacts.first().single().remark)
            assertEquals("Bob", repository.contacts.first().single().displayName)

            remote.friendRemark = "客户-验收B"
            repository.refreshContacts()
            repository.deleteFriend("user-b")
            assertEquals(emptyList<Contact>(), repository.contacts.first())

            repository.refreshContacts()
            repository.clearLocalState()
            assertEquals(emptyList<Contact>(), repository.contacts.first())
            local.addLocalContact(Contact("user-b", "bob", "Bob"))
            assertEquals(null, repository.contacts.first().single().remark)
        }

    @Test
    fun cachedRemoteContactsRepository_coldStartRestoresRemarkFromLocalWhenRefreshFails() =
        runTest {
            val dao = FakeContactDao()
            val remote = FakeFriendRemoteDataSource().apply { friendRemark = "客户-验收B" }
            CachedRemoteContactsRepository(remote, MutableStateFlow(session()), RoomContactsRepository(dao)).refreshContacts()

            // 冷启动：新仓库实例（内存镜像为空），刷新失败，备注仍来自本地缓存。
            remote.failFetchFriends = true
            val cold = CachedRemoteContactsRepository(remote, MutableStateFlow(session()), RoomContactsRepository(dao))
            expectIllegalState { cold.refreshContacts() }
            assertEquals(mapOf("user-b" to "客户-验收B"), cold.contacts.first().friendRemarkMap())

            // 刷新成功后以远端为准覆盖（远端清空备注 -> 本地也清空）。
            remote.failFetchFriends = false
            remote.friendRemark = null
            cold.refreshContacts()
            assertEquals(null, cold.contacts.first().single().remark)
            assertEquals(null, RoomContactsRepository(dao).contacts.first().single().remark)
        }

    @Test
    fun cachedRemoteContactsRepository_failedRefreshRetriesWithBackoffUpToLimitThenStopsSilently() =
        runTest {
            val remote = FakeFriendRemoteDataSource().apply { failFetchFriends = true }
            val repository =
                CachedRemoteContactsRepository(
                    remote,
                    MutableStateFlow(session()),
                    RoomContactsRepository(FakeContactDao()),
                    retryScope = backgroundScope,
                    retryDelaysMillis = listOf(1_000L, 3_000L),
                )

            expectIllegalState { repository.refreshContacts() }
            assertEquals(1, remote.fetchFriendsCalls)
            testScheduler.advanceTimeBy(999)
            testScheduler.runCurrent()
            assertEquals(1, remote.fetchFriendsCalls)
            testScheduler.advanceTimeBy(2)
            testScheduler.runCurrent()
            assertEquals(2, remote.fetchFriendsCalls)
            testScheduler.advanceTimeBy(3_000)
            testScheduler.runCurrent()
            assertEquals(3, remote.fetchFriendsCalls)
            // 到上限后不再重试。
            testScheduler.advanceTimeBy(60_000)
            testScheduler.runCurrent()
            assertEquals(3, remote.fetchFriendsCalls)
        }

    @Test
    fun cachedRemoteContactsRepository_retrySucceedsAndRepopulatesRemark() =
        runTest {
            val remote = FakeFriendRemoteDataSource().apply { failFetchFriends = true; friendRemark = "客户-验收B" }
            val repository =
                CachedRemoteContactsRepository(
                    remote,
                    MutableStateFlow(session()),
                    RoomContactsRepository(FakeContactDao()),
                    retryScope = backgroundScope,
                    retryDelaysMillis = listOf(1_000L, 3_000L),
                )

            expectIllegalState { repository.refreshContacts() }
            remote.failFetchFriends = false
            testScheduler.advanceTimeBy(1_001)
            testScheduler.runCurrent()

            assertEquals(2, remote.fetchFriendsCalls)
            assertEquals("客户-验收B", repository.contacts.first().single().remark)
            testScheduler.advanceTimeBy(60_000)
            testScheduler.runCurrent()
            assertEquals(2, remote.fetchFriendsCalls)
        }

    // ---------- 011 T027：会话分组、标为未读、全部已读、本机归档列表 ----------

    private fun v4Summary(roomId: String, unread: Int = 0, marked: Boolean = false, lastId: String? = "00000000-0000-4000-8000-0000000000aa") =
        BackendChatSummary(
            roomId = roomId,
            name = roomId,
            roomType = "group",
            unreadCount = unread,
            markedUnread = marked,
            lastMessage = lastId?.let { BackendChatMessagePreview(id = it, content = "hola", messageType = "text", createdAt = "2026-11-20T10:00:00Z", senderId = "user-1", senderNickname = "Ana") },
        )

    private fun folderDto(id: String, name: String, updatedAt: String, position: Int = 0, deletedAt: String? = null) =
        com.redcode.im.androidapp.data.chat.BackendChatFolder(
            id = id,
            name = name,
            includeTypes = com.redcode.im.androidapp.core.model.ChatFolder.INCLUDE_GROUP,
            position = position,
            createdAt = "2026-11-20T08:00:00Z",
            updatedAt = updatedAt,
            deletedAt = deletedAt,
        )

    @Test
    fun chatFolders_firstFetchIsFullThenIncrementalBySinceAndDeletedFoldersDisappear() = runTest {
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), RoomChatRepository(FakeChatDao()))
        assertEquals(null, repository.chatV4ApiSupported.first())

        remote.folderResponses.addLast(
            com.redcode.im.androidapp.data.chat.BackendChatFoldersResponse(
                folders = listOf(folderDto("f2", "B", "2026-11-20T09:00:00Z", position = 1), folderDto("f1", "A", "2026-11-20T09:00:00Z", position = 0)),
                serverTime = "2026-11-20T10:00:00.000001Z",
            ),
        )
        repository.refreshChatFolders()
        assertEquals(listOf("A", "B"), repository.chatFolders.first().map { it.name })
        assertEquals(true, repository.chatV4ApiSupported.first())

        // 第二次带上一次的 server_time；改名的覆盖、软删除的移除。
        remote.folderResponses.addLast(
            com.redcode.im.androidapp.data.chat.BackendChatFoldersResponse(
                folders = listOf(folderDto("f1", "A2", "2026-11-20T10:30:00Z"), folderDto("f2", "B", "2026-11-20T10:31:00Z", deletedAt = "2026-11-20T10:31:00Z")),
                serverTime = "2026-11-20T11:00:00Z",
            ),
        )
        repository.refreshChatFolders()
        assertEquals(listOf("A2"), repository.chatFolders.first().map { it.name })
        // 没有变化的增量：保持不变，游标继续前进。
        repository.refreshChatFolders()
        assertEquals(listOf("A2"), repository.chatFolders.first().map { it.name })
        assertEquals(listOf(null, "2026-11-20T10:00:00.000001Z", "2026-11-20T11:00:00Z"), remote.folderSinceRequests)

        // 退出登录清空本机状态：分组与探测结果一并清掉，下次重新全量。
        repository.clearLocalState()
        assertTrue(repository.chatFolders.first().isEmpty())
        assertEquals(null, repository.chatV4ApiSupported.first())
        repository.refreshChatFolders()
        assertEquals(null, remote.folderSinceRequests.last())
    }

    @Test
    fun chatFolders_localManagementChangesMergeAndLimitFollowsServer() = runTest {
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), RoomChatRepository(FakeChatDao()))
        assertEquals(20, repository.chatFolderLimit.first())
        remote.folderResponses.addLast(
            com.redcode.im.androidapp.data.chat.BackendChatFoldersResponse(
                folders = listOf(folderDto("f1", "A", "2026-11-20T09:00:00Z", position = 0)),
                serverTime = "2026-11-20T10:00:00Z",
                maxFolders = 25,
            ),
        )
        repository.refreshChatFolders()
        assertEquals(25, repository.chatFolderLimit.first())
        // 设置页新建 / 编辑的返回直接合并；软删除的移除；旧时间的不覆盖。
        repository.applyChatFolderChanges(listOf(folderDto("f2", "B", "2026-11-20T10:05:00Z", position = 1).toDomain()))
        assertEquals(listOf("A", "B"), repository.chatFolders.first().map { it.name })
        repository.applyChatFolderChanges(listOf(folderDto("f1", "old", "2026-11-20T08:00:00Z").toDomain()))
        assertEquals(listOf("A", "B"), repository.chatFolders.first().map { it.name })
        repository.applyChatFolderChanges(emptyList())
        // 排序：整体替换。
        repository.replaceChatFolders(repository.chatFolders.first().reversed().mapIndexed { i, f -> f.copy(position = i) })
        assertEquals(listOf("B", "A"), repository.chatFolders.first().map { it.name })
        repository.applyChatFolderChanges(listOf(folderDto("f2", "B", "2026-11-20T10:06:00Z", deletedAt = "2026-11-20T10:06:00Z").toDomain()))
        assertEquals(listOf("A"), repository.chatFolders.first().map { it.name })
    }

    @Test
    fun chatFolders_v3ServerDegradesToNoFoldersWithoutError() = runTest {
        val remote = FakeChatRemoteDataSource().apply { v4Api = false }
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), RoomChatRepository(FakeChatDao()))
        repository.refreshChatFolders()
        assertTrue(repository.chatFolders.first().isEmpty())
        assertEquals(false, repository.chatV4ApiSupported.first())
        // 未登录时不请求。
        val loggedOut = CachedRemoteChatRepository(remote, MutableStateFlow<AuthSession?>(null), RoomChatRepository(FakeChatDao()))
        loggedOut.refreshChatFolders()
        assertEquals(1, remote.folderSinceRequests.size)
    }

    @Test
    fun markedUnread_roundTripsThroughListFieldLocalCacheAndReadReports() = runTest {
        val remote = FakeChatRemoteDataSource()
        remote.chatSummariesOverride = listOf(v4Summary("room-a", marked = true), v4Summary("room-b", unread = 2))
        val local = RoomChatRepository(FakeChatDao())
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        repository.refreshChats()
        // 列表字段 marked_unread 进入本地缓存，并带出最后一条消息的 id / 发送者 / 类型。
        val a = repository.chats.first().first { it.roomId == "room-a" }
        assertTrue(a.markedUnread)
        assertEquals("00000000-0000-4000-8000-0000000000aa", a.lastMessageId)
        assertEquals("Ana", a.lastMessageSenderName)
        assertEquals("text", a.lastMessageType)

        // 标为未读：PUT，成功后本地立即生效。
        repository.setChatMarkedUnread("room-b", marked = true)
        assertEquals(listOf("room-b:true"), remote.markedUnreadCalls)
        assertTrue(repository.chats.first().first { it.roomId == "room-b" }.markedUnread)

        // 从列表标为已读：按列表里的最后一条消息上报已读（本地没有该会话的消息缓存也行），未读数与标记一起清掉。
        repository.markChatRead("room-b")
        assertEquals(listOf("room-b:00000000-0000-4000-8000-0000000000aa"), remote.readCalls)
        val b = repository.chats.first().first { it.roomId == "room-b" }
        assertEquals(0, b.unreadCount)
        assertFalse(b.markedUnread)

        // 打开会话触发的普通已读上报同样清除标记（任何已读上报都会清除）。
        local.upsertMessage(message("00000000-0000-4000-8000-000000000001", 1).copy(roomId = "room-a"))
        repository.markRead("room-a")
        assertFalse(repository.chats.first().first { it.roomId == "room-a" }.markedUnread)
    }

    @Test
    fun markChatRead_withoutAnyMessageOnlyClearsTheMark_andFallsBackWhenReadApiIsUnavailable() = runTest {
        val remote = FakeChatRemoteDataSource()
        remote.chatSummariesOverride = listOf(v4Summary("empty", marked = true, lastId = null), v4Summary("relay", marked = true))
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), RoomChatRepository(FakeChatDao()))
        repository.refreshChats()

        // 空会话没有可上报的消息：显式取消标记。
        repository.markChatRead("empty")
        assertTrue(remote.readCalls.isEmpty())
        assertEquals(listOf("empty:false"), remote.markedUnreadCalls)
        assertFalse(repository.chats.first().first { it.roomId == "empty" }.markedUnread)

        // 已读接口被拒（relay_only 运行时）且只是手动标记：退回显式取消标记。
        remote.failMarkRead = IllegalStateException("relay_only")
        repository.markChatRead("relay")
        assertEquals(listOf("empty:false", "relay:false"), remote.markedUnreadCalls)
        assertFalse(repository.chats.first().first { it.roomId == "relay" }.markedUnread)
    }

    @Test
    fun markedUnread_onV3ServerFailsWithMissingRouteAndFlagsApiUnsupported() = runTest {
        val remote = FakeChatRemoteDataSource().apply { v4Api = false }
        remote.chatSummariesOverride = listOf(v4Summary("room-a"))
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), RoomChatRepository(FakeChatDao()))
        repository.refreshChats()
        val failure = runCatching { repository.setChatMarkedUnread("room-a", marked = true) }.exceptionOrNull()
        assertTrue(failure is com.redcode.im.androidapp.network.NetworkFailure && failure.statusCode == 403)
        assertEquals(false, repository.chatV4ApiSupported.first())
        assertFalse(repository.chats.first().single().markedUnread)
    }

    @Test
    fun readAll_usesServerEndpointOnV4AndFallsBackToPerChatReadsOnV3() = runTest {
        val summaries = listOf(v4Summary("room-a", unread = 2), v4Summary("room-b", marked = true), v4Summary("room-c"))
        val v4 = FakeChatRemoteDataSource().apply { chatSummariesOverride = summaries }
        val v4Repo = CachedRemoteChatRepository(v4, MutableStateFlow(session()), RoomChatRepository(FakeChatDao()))
        v4Repo.refreshChats()
        v4Repo.markAllChatsRead()
        assertEquals(1, v4.readAllCalls)
        assertTrue(v4.readCalls.isEmpty())
        assertTrue(v4Repo.chats.first().none { it.unreadCount > 0 || it.markedUnread })

        // v3 服务端没有 /rooms/read-all：只对有未读的会话逐个上报已读。
        val v3 = FakeChatRemoteDataSource().apply { v4Api = false; chatSummariesOverride = listOf(v4Summary("room-a", unread = 2), v4Summary("room-c")) }
        val v3Repo = CachedRemoteChatRepository(v3, MutableStateFlow(session()), RoomChatRepository(FakeChatDao()))
        v3Repo.refreshChats()
        v3Repo.markAllChatsRead()
        assertEquals(0, v3.readAllCalls)
        assertEquals(listOf("room-a:00000000-0000-4000-8000-0000000000aa"), v3.readCalls)
        assertTrue(v3Repo.chats.first().none { it.unreadCount > 0 })
        assertEquals(false, v3Repo.chatV4ApiSupported.first())
    }

    @Test
    fun archive_keepsLocalArchivedListAcrossRefreshUntilRestoredNewMessageOrDeleted() = runTest {
        val remote = FakeChatRemoteDataSource()
        remote.chatSummariesOverride = listOf(v4Summary("room-a"), v4Summary("room-b"), v4Summary("room-c"))
        val local = RoomChatRepository(FakeChatDao())
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        repository.refreshChats()
        repository.setChatPinned("room-a", pinned = true)

        // 归档：离开会话列表、进入本机“已归档”，并取消置顶。
        repository.setChatArchived("room-a", archived = true)
        assertEquals(setOf("room-b", "room-c"), repository.chats.first().map { it.roomId }.toSet())
        assertEquals(listOf("room-a"), repository.archivedChats.first().map { it.roomId })
        assertFalse(repository.archivedChats.first().single().isPinned)
        // 重新拉取会话列表（服务端不再返回已归档的会话）不会丢掉本机归档记录。
        repository.refreshChats()
        assertEquals(listOf("room-a"), repository.archivedChats.first().map { it.roomId })
        // 已归档会话的静音等摘要更新不会让它回到会话列表。
        repository.setChatMuted("room-a", muted = true)
        assertEquals(listOf("room-a"), repository.archivedChats.first().map { it.roomId })
        assertEquals(setOf("room-b", "room-c"), repository.chats.first().map { it.roomId }.toSet())

        // 取消归档：回到会话列表。
        repository.setChatArchived("room-a", archived = false)
        assertTrue(repository.archivedChats.first().isEmpty())
        assertEquals(setOf("room-a", "room-b", "room-c"), repository.chats.first().map { it.roomId }.toSet())

        // 归档后来了新消息：会话重新出现在会话列表（与服务端口径一致）。
        repository.setChatArchived("room-b", archived = true)
        local.applyIncomingMessage(message("00000000-0000-4000-8000-0000000000b1", 9_000_000_000_000).copy(roomId = "room-b"), currentUserId = "user-me")
        assertTrue(repository.archivedChats.first().isEmpty())
        assertTrue(repository.chats.first().any { it.roomId == "room-b" })

        // 删除：沿用归档接口从收件箱隐藏，但不进入“已归档”。
        repository.deleteChat("room-c")
        assertTrue("room-c" in remote.archivedRooms)
        assertTrue(repository.archivedChats.first().isEmpty())
        assertFalse(repository.chats.first().any { it.roomId == "room-c" })
        // 退出登录清掉本机归档记录。
        repository.setChatArchived("room-a", archived = true)
        repository.clearLocalState()
        assertTrue(repository.archivedChats.first().isEmpty())
    }

    @Test
    fun incomingMessage_updatesLastMessageFieldsUsedByChatRow() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        local.applyIncomingMessage(message("m-text", 1_000), currentUserId = "user-me")
        var summary = local.chats.first().single()
        assertEquals("m-text", summary.lastMessageId)
        assertEquals("user-1", summary.lastMessageSenderId)
        assertEquals("Alice", summary.lastMessageSenderName)
        assertEquals("text", summary.lastMessageType)
        val voice =
            message("m-voice", 2_000).copy(
                text = "",
                parts = listOf(MessagePart(position = 0, type = MessagePartType.Audio, attachment = MessageAttachment(key = "k"))),
            )
        local.applyIncomingMessage(voice, currentUserId = "user-me")
        summary = local.chats.first().single()
        assertEquals("m-voice", summary.lastMessageId)
        assertEquals("voice", summary.lastMessageType)
        // 服务端原始类型优先。
        assertEquals("file", voice.copy(messageType = "file").summaryMessageType())
        assertEquals("image", message("i", 1).copy(parts = listOf(MessagePart(0, MessagePartType.Image, attachment = MessageAttachment(key = "k")))).summaryMessageType())
        assertEquals("video", message("v", 1).copy(parts = listOf(MessagePart(0, MessagePartType.Video, attachment = MessageAttachment(key = "k")))).summaryMessageType())
    }

    // ---------- 水位线已读（2026-11-24）：他人已读推断、刷新保留、会话行双勾、上报目标 ----------

    private fun own(id: String, millis: Long, status: MessageStatus = MessageStatus.Sent): ChatMessage =
        message(id, millis).copy(senderId = "user-me", senderName = "Me", status = status)

    @Test
    fun othersReadWatermark_marksAllOwnMessagesUpToIt_andFallsBackToEventMessageTime() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        val cache = com.redcode.im.androidapp.realtime.RoomRealtimeChatCache(chatRepository = repository, localRepository = local)
        local.upsertMessage(own("a", 1_000))
        local.upsertMessage(message("x", 1_500))
        local.upsertMessage(own("b", 2_000))
        local.upsertMessage(own("c", 3_000))
        local.upsertMessage(own("local-d", 3_500, MessageStatus.Pending))

        // 旧服务端：事件只点名 b，没有 read_until_at → 按 b 的本地时间推断，a、b 都变已读（不只点名那条）。
        cache.applyOthersRead(roomId = "room-1", messageId = "b", readUntilAt = null, currentUserId = "user-me")
        suspend fun readIds() = local.messages("room-1").first().filter { it.readByOthers }.map { it.id }
        assertEquals(listOf("a", "b"), readIds())

        // 新契约：read_until_at 优先；本地待发送消息与他人消息不受影响。
        cache.applyOthersRead(roomId = "room-1", messageId = "x", readUntilAt = Instant.ofEpochMilli(4_000), currentUserId = "user-me")
        assertEquals(listOf("a", "b", "c"), readIds())

        // 点名消息不在本地且没有水位时间：不推断。
        val other = RoomChatRepository(FakeChatDao())
        other.upsertMessage(own("p", 1_000))
        com.redcode.im.androidapp.realtime.RoomRealtimeChatCache(chatRepository = repository, localRepository = other)
            .applyOthersRead(roomId = "room-1", messageId = "unknown", readUntilAt = null, currentUserId = "user-me")
        assertFalse(other.findMessage("p")!!.readByOthers)
        // 点名消息属于别的会话：同样不推断。
        other.upsertMessage(own("q", 5_000).copy(roomId = "room-2"))
        com.redcode.im.androidapp.realtime.RoomRealtimeChatCache(chatRepository = repository, localRepository = other)
            .applyOthersRead(roomId = "room-1", messageId = "q", readUntilAt = null, currentUserId = "user-me")
        assertFalse(other.findMessage("p")!!.readByOthers)
    }

    @Test
    fun readByOthers_isMonotonicAcrossRefreshUpsertAndEcho() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        local.upsertMessage(own("a", 1_000))
        local.upsertMessage(own("b", 2_000))
        local.markOwnMessagesReadUntil("room-1", "user-me", Instant.ofEpochMilli(2_000))

        // 旧服务端 REST 只按逐条记录判断，a 仍是 sent：刷新替换后保留双勾。
        local.replaceMessagesForRefresh("room-1", listOf(own("a", 1_000), own("b", 2_000).copy(readByOthers = true), own("c", 3_000)))
        assertEquals(mapOf("a" to true, "b" to true, "c" to false), local.messages("room-1").first().associate { it.id to it.readByOthers })

        // 普通 upsert / WS 回显 / 追加更早历史都不把已读改回未读。
        local.upsertMessage(own("a", 1_000))
        local.applyIncomingMessage(own("b", 2_000), currentUserId = "user-me")
        local.appendOlderMessages("room-1", listOf(own("a", 1_000)))
        local.replaceMessages("room-1", listOf(own("b", 2_000)))
        assertEquals(mapOf("a" to true, "b" to true, "c" to false), local.messages("room-1").first().associate { it.id to it.readByOthers })

        // REST status=read 直接生效。
        local.upsertMessage(own("c", 3_000).copy(readByOthers = true))
        assertTrue(local.findMessage("c")!!.readByOthers)
    }

    @Test
    fun chatSummary_lastMessageReadByOthers_followsLocalMessageFlag() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        local.upsertMessage(message("x", 500))
        local.applyIncomingMessage(own("a", 1_000), currentUserId = "user-me")
        assertFalse(local.chats.first().single().lastMessageReadByOthers)

        local.markOwnMessagesReadUntil("room-1", "user-me", Instant.ofEpochMilli(1_000))
        val summary = local.chats.first().single()
        assertEquals("a", summary.lastMessageId)
        assertTrue(summary.lastMessageReadByOthers)

        // 新的己方消息成为最后一条：回到单勾。
        local.applyIncomingMessage(own("b", 2_000), currentUserId = "user-me")
        assertFalse(local.chats.first().single().lastMessageReadByOthers)
    }

    @Test
    fun markRead_reportsLatestOthersMessage_notOwnMessage() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource()
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        local.upsertMessage(message("00000000-0000-4000-8000-000000000001", 1_000))
        local.upsertMessage(own("00000000-0000-4000-8000-000000000002", 2_000))

        repository.markRead("room-1")
        assertEquals("00000000-0000-4000-8000-000000000001", remote.markedReadMessageId)

        // 只有自己的消息：不上报（没有可读的他人消息），只清本地未读。
        val ownOnly = RoomChatRepository(FakeChatDao())
        val remote2 = FakeChatRemoteDataSource()
        val repository2 = CachedRemoteChatRepository(remote2, MutableStateFlow(session()), ownOnly)
        ownOnly.applyIncomingMessage(own("00000000-0000-4000-8000-000000000003", 3_000), currentUserId = "user-me")
        repository2.markRead("room-1")
        assertEquals("", remote2.markedReadMessageId)
        assertTrue(remote2.readCalls.isEmpty())
    }

    @Test
    fun markChatRead_prefersLatestOthersMessageOverOwnLastMessage() = runTest {
        val remote = FakeChatRemoteDataSource()
        remote.chatSummariesOverride = listOf(v4Summary("room-1", unread = 1))
        val local = RoomChatRepository(FakeChatDao())
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        repository.refreshChats()
        local.upsertMessage(message("00000000-0000-4000-8000-000000000011", 1_000))
        local.upsertMessage(own("00000000-0000-4000-8000-000000000012", 2_000))

        repository.markChatRead("room-1")
        assertEquals(listOf("room-1:00000000-0000-4000-8000-000000000011"), remote.readCalls)
    }

    @Test
    fun markReadUpTo_reportsViewportMessage_andLowersUnreadWithoutPassingZero() = runTest {
        // 015 FR-021：视口读到 o2 → 上报 o2（不是最新的 o4），本地未读降为 o2 之后的他人消息数；清除“标为未读”。
        val remote = FakeChatRemoteDataSource()
        remote.chatSummariesOverride = listOf(v4Summary("room-1", unread = 3, marked = true))
        val local = RoomChatRepository(FakeChatDao())
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        repository.refreshChats()
        val o1 = message("00000000-0000-4000-8000-000000000021", 1_000)
        val o2 = message("00000000-0000-4000-8000-000000000022", 2_000)
        local.upsertMessage(o1)
        local.upsertMessage(o2)
        local.upsertMessage(own("00000000-0000-4000-8000-000000000023", 3_000))
        local.upsertMessage(message("00000000-0000-4000-8000-000000000024", 4_000))
        val unreadSeen = mutableListOf<Int>()
        val watcher = backgroundScope.launch(kotlinx.coroutines.test.UnconfinedTestDispatcher(testScheduler)) {
            local.chats.collect { chats -> chats.firstOrNull { it.roomId == "room-1" }?.let { unreadSeen += it.unreadCount } }
        }

        repository.markReadUpTo("room-1", o2)
        assertEquals(listOf("room-1:${o2.id}"), remote.readCalls)
        val summary = local.chats.first().single { it.roomId == "room-1" }
        assertEquals(1, summary.unreadCount)
        assertFalse(summary.markedUnread)
        // 部分已读不经过 0（通知跟踪不会误判为读完而撤掉整条通知）。
        assertFalse(unreadSeen.contains(0))

        // 自己的消息、本地待发、其它会话的消息都不上报。
        repository.markReadUpTo("room-1", own("00000000-0000-4000-8000-000000000025", 5_000))
        repository.markReadUpTo("room-1", message("local-26", 6_000).copy(status = MessageStatus.Pending))
        repository.markReadUpTo("room-1", message("00000000-0000-4000-8000-000000000027", 7_000).copy(roomId = "room-2"))
        assertEquals(1, remote.readCalls.size)

        // 上报失败：异常抛给调用方，本地未读不变。
        remote.failMarkRead = java.io.IOException("offline")
        runCatching { repository.markReadUpTo("room-1", message("00000000-0000-4000-8000-000000000024", 4_000)) }
            .onSuccess { throw AssertionError("expected failure") }
        assertEquals(1, local.chats.first().single { it.roomId == "room-1" }.unreadCount)
        remote.failMarkRead = null
        repository.markReadUpTo("room-1", message("00000000-0000-4000-8000-000000000024", 4_000))
        assertEquals(0, local.chats.first().single { it.roomId == "room-1" }.unreadCount)
        watcher.cancel()
    }

    @Test
    fun markReadUpTo_clearsStaleMentionsWhenRemainingAndPreviousAreZero() = runTest {
        val remote = FakeChatRemoteDataSource()
        remote.chatSummariesOverride = listOf(v4Summary("room-1", unread = 0, marked = false))
        val local = RoomChatRepository(FakeChatDao())
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        repository.refreshChats()
        local.updateMentions("room-1", count = 2, firstMessageId = "00000000-0000-4000-8000-000000000021")
        val target = message("00000000-0000-4000-8000-000000000022", 2_000)
        local.upsertMessage(target)

        repository.markReadUpTo("room-1", target)
        val summary = local.chats.first().single { it.roomId == "room-1" }
        assertEquals(0, summary.unreadCount)
        assertEquals(0, summary.unreadMentionCount)
        assertNull(summary.firstUnreadMentionMessageId)
    }

    @Test
    fun realtimeChatCache_ignoresOlderOwnMessageRead_andDetectsUnreadMentions() = runTest {
        val remote = FakeChatRemoteDataSource()
        remote.chatSummariesOverride = listOf(v4Summary("room-1", unread = 3))
        val local = RoomChatRepository(FakeChatDao())
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        repository.refreshChats()
        val cache = com.redcode.im.androidapp.realtime.RoomRealtimeChatCache(chatRepository = repository, localRepository = local)
        assertFalse(cache.hasUnreadMentions("room-1"))
        local.updateMentions("room-1", count = 1, firstMessageId = "m-2")
        assertTrue(cache.hasUnreadMentions("room-1"))

        val t5 = java.time.Instant.parse("2026-12-07T10:00:05Z")
        val t3 = java.time.Instant.parse("2026-12-07T10:00:03Z")
        // 先收到较晚的 m-5 (unread=1)，再收到乱序迟到的 m-3 (unread=3)：应忽略旧事件。
        assertTrue(cache.shouldApplyOwnRead("room-1", "m-5", t5))
        cache.applyOwnPartialRead("room-1", 1)
        assertFalse(cache.shouldApplyOwnRead("room-1", "m-3", t3))
        // 同刻更小 id 也忽略；更大 id 放行。
        assertFalse(cache.shouldApplyOwnRead("room-1", "m-4", t5))
        assertTrue(cache.shouldApplyOwnRead("room-1", "m-6", t5))
        assertEquals(1, local.findSummary("room-1")!!.unreadCount)

        // 手动标为未读后重置单调水位记录，允许再次读较早位置。
        cache.setMarkedUnread("room-1", true)
        assertTrue(cache.shouldApplyOwnRead("room-1", "m-3", t3))
    }

    @Test
    fun fetchReadPosition_returnsServerWatermarkAndRefreshesUnread() = runTest {
        val remote = FakeChatRemoteDataSource()
        remote.chatSummariesOverride = listOf(v4Summary("room-1", unread = 1))
        remote.singleUnreadCount = 4
        remote.singleLastReadAt = "2026-12-07T10:00:00.123456+00:00"
        remote.singleLastReadMessageId = "00000000-0000-4000-8000-000000000031"
        val local = RoomChatRepository(FakeChatDao())
        val repository = CachedRemoteChatRepository(remote, MutableStateFlow(session()), local)
        repository.refreshChats()

        val position = repository.fetchReadPosition("room-1")!!
        assertEquals(4, position.unreadCount)
        assertEquals(java.time.Instant.parse("2026-12-07T10:00:00.123456Z"), position.lastReadAt)
        assertEquals("00000000-0000-4000-8000-000000000031", position.lastReadMessageId)
        assertEquals(4, local.chats.first().single { it.roomId == "room-1" }.unreadCount)
        // 从未读过（旧行没有水位）：lastReadAt 为 null，界面按未读数倒数定位。
        remote.singleLastReadAt = null
        assertNull(repository.fetchReadPosition("room-1")!!.lastReadAt)
    }

    private fun message(id: String, millis: Long): ChatMessage =
        ChatMessage(
            id = id,
            roomId = "room-1",
            senderId = "user-1",
            senderName = "Alice",
            text = id,
            status = MessageStatus.Sent,
            createdAt = Instant.ofEpochMilli(millis),
        )

    private fun session(): AuthSession =
        AuthSession(
            user = AuthUser(id = "user-me", accountName = "me", displayName = "Me"),
            tokens = TokenPair(accessToken = "access-token", refreshToken = "refresh-token"),
        )
}

private class CachedRecordingIncomingResolver : IncomingChatMessageResolver {
    val sources = mutableListOf<E2eeMessageSource>()
    val remembered = mutableListOf<ChatMessage>()

    override suspend fun resolve(
        message: BackendChatMessage,
        source: E2eeMessageSource,
        cachedMessage: ChatMessage?,
    ): ChatMessage {
        sources += source
        return message.toDomain().copy(text = "decrypted before cache")
    }

    override suspend fun rememberResolved(message: ChatMessage, expectedAccountId: String?) {
        remembered += message
    }
}

private class CachedRecordingOutgoingRouter : OutgoingTextMessageRouter {
    val calls = mutableListOf<String>()

    override suspend fun send(
        roomId: String,
        peerUserId: String?,
        text: String,
        retry: Boolean,
        quotedMessageId: String?,
    ): String? {
        calls += "$roomId:$peerUserId:$text:$retry"
        return "m-encrypted"
    }
}

private class CachedRecordingAttachmentRouter(
    private val failFirstSend: Boolean = false,
    private val beforeSend: suspend () -> Unit = {},
) : AttachmentMessageRouter {
    val sendCalls = mutableListOf<String>()
    val sentTexts = mutableListOf<String?>()
    val sentObjectKeys = mutableListOf<List<String>>()
    val preparedPositions = mutableListOf<Int>()

    override suspend fun prepareUpload(
        roomId: String,
        objectKey: String,
        name: String,
        mimeType: String,
        size: Long,
        partPosition: Int,
        plaintext: ByteArray,
    ): E2eePreparedAttachment {
        preparedPositions += partPosition
        return E2eePreparedAttachment(
            "ciphertext".encodeToByteArray(),
            E2eeAttachmentPart(
                "00000000-0000-4000-8000-000000000001",
                objectKey,
                name,
                mimeType,
                size,
                partPosition,
                ByteArray(12),
                ByteArray(32),
            ),
        )
    }

    override suspend fun send(
        roomId: String,
        peerUserId: String?,
        parts: List<E2eeAttachmentPart>,
        text: String?,
        retry: Boolean,
        quotedMessageId: String?,
        retryObjectKeys: List<String>,
    ): String {
        sendCalls += "$roomId:${parts.size}:$retry"
        sentTexts += text
        sentObjectKeys += retryObjectKeys
        if (failFirstSend && !retry) error("encrypted send failed")
        beforeSend()
        return "m-encrypted-attachment"
    }

    override suspend fun decryptDownload(roomId: String, messageId: String, objectKey: String, ciphertext: ByteArray) = null
}

internal class FakeChatDao(
    private val beforeRefreshReplace: (suspend () -> Unit)? = null,
    private val beforeUpsertMessage: (suspend (ChatMessageEntity) -> Unit)? = null,
    private val beforePendingCommit: (suspend () -> Unit)? = null,
    private val afterPendingCommit: (() -> Unit)? = null,
    private val pendingCommitFailure: Throwable? = null,
    private val beforeFindMessage: (suspend (String) -> Unit)? = null,
    private val afterPendingStatusUpdate: (() -> Unit)? = null,
) : ChatDao {
    val statusUpdates = mutableListOf<String>()
    private val summaries = MutableStateFlow<List<ChatSummaryEntity>>(emptyList())
    private val messages = MutableStateFlow<Map<String, List<ChatMessageEntity>>>(emptyMap())

    override fun observeArchivedSummaries(): Flow<List<ChatSummaryEntity>> =
        summaries.map { list -> list.filter { it.archivedAtMillis != null }.sortedByDescending { it.archivedAtMillis } }

    override suspend fun archiveSummary(roomId: String, archivedAtMillis: Long) {
        summaries.value = summaries.value.map { if (it.roomId == roomId) it.copy(archivedAtMillis = archivedAtMillis, isPinned = false) else it }
    }

    override suspend fun clearActiveSummaries() {
        summaries.value = summaries.value.filter { it.archivedAtMillis != null }
    }

    override suspend fun updateMarkedUnread(roomId: String, marked: Boolean) {
        summaries.value = summaries.value.map { if (it.roomId == roomId) it.copy(markedUnread = marked) else it }
    }

    override suspend fun markAllRead() {
        summaries.value = summaries.value.map { it.copy(unreadCount = 0, markedUnread = false, unreadMentionCount = 0, firstUnreadMentionMessageId = null) }
    }

    override fun observeSummaries(): Flow<List<ChatSummaryEntity>> =
        summaries.map { list ->
            list.filter { it.archivedAtMillis == null }.sortedWith(
                compareByDescending<ChatSummaryEntity> { it.isPinned }
                    .thenByDescending { it.updatedAtMillis }
                    .thenBy { it.title.lowercase() },
            )
        }

    override fun observeMessages(roomId: String): Flow<List<ChatMessageEntity>> =
        messages.map { byRoom -> byRoom[roomId].orEmpty().sortedBy { it.createdAtMillis } }

    override suspend fun markOwnMessagesReadUntil(roomId: String, senderId: String, untilMillis: Long): Int {
        var changed = 0
        val next =
            messages.value[roomId].orEmpty().map { entity ->
                if (entity.senderId == senderId && !entity.readByOthers && entity.status == "Sent" &&
                    !entity.id.startsWith("local-") && entity.createdAtMillis <= untilMillis
                ) {
                    changed++
                    entity.copy(readByOthers = true)
                } else {
                    entity
                }
            }
        messages.value = messages.value + (roomId to next)
        return changed
    }

    override suspend fun readByOthersMessageIds(roomId: String): List<String> =
        messages.value[roomId].orEmpty().filter { it.readByOthers }.map { it.id }

    override fun observeReadLastMessageIds(): Flow<List<String>> =
        combine(summaries, messages) { list, byRoom ->
            val lastIds = list.mapNotNull { it.lastMessageId }.toSet()
            byRoom.values.flatten().filter { it.readByOthers && it.id in lastIds }.map { it.id }
        }

    override suspend fun upsertSummary(summary: ChatSummaryEntity) {
        summaries.value = summaries.value.filterNot { it.roomId == summary.roomId } + summary
    }

    override suspend fun upsertSummaries(summaries: List<ChatSummaryEntity>) {
        summaries.forEach { upsertSummary(it) }
    }

    override suspend fun upsertMessage(message: ChatMessageEntity) {
        currentCoroutineContext().ensureActive()
        beforeUpsertMessage?.invoke(message)
        val next = (messages.value[message.roomId].orEmpty().filterNot { it.id == message.id } + message)
        messages.value = messages.value + (message.roomId to next)
    }

    override suspend fun upsertMessages(messages: List<ChatMessageEntity>) {
        messages.forEach { upsertMessage(it) }
    }

    override suspend fun persistPendingMessage(message: ChatMessageEntity) {
        beforePendingCommit?.invoke()
        upsertMessage(message)
        afterPendingCommit?.invoke()
        pendingCommitFailure?.let { throw it }
    }

    override suspend fun findSummary(roomId: String): ChatSummaryEntity? =
        summaries.value.firstOrNull { it.roomId == roomId }

    override suspend fun hasMessage(messageId: String): Boolean =
        messages.value.values.any { roomMessages -> roomMessages.any { it.id == messageId } }

    override suspend fun findMessage(messageId: String): ChatMessageEntity? {
        beforeFindMessage?.invoke(messageId)
        return messages.value.values.flatten().firstOrNull { it.id == messageId }
    }

    fun pendingMessage(roomId: String): ChatMessageEntity? =
        messages.value[roomId].orEmpty().firstOrNull { it.status == MessageStatus.Pending.name }

    override suspend fun findRefreshProtectedMessages(
        roomId: String,
        latestFetchedAtMillis: Long?,
        latestFetchedId: String?,
    ): List<ChatMessageEntity> =
        messages.value[roomId]
            .orEmpty()
            .filter {
                it.status == MessageStatus.Pending.name ||
                    it.status == MessageStatus.Failed.name ||
                    it.status == MessageStatus.Interrupted.name ||
                    (
                        latestFetchedAtMillis != null &&
                            (
                                it.createdAtMillis > latestFetchedAtMillis ||
                                    (it.createdAtMillis == latestFetchedAtMillis && it.id > latestFetchedId.orEmpty())
                            )
                    )
            }
            .sortedWith(compareBy<ChatMessageEntity> { it.createdAtMillis }.thenBy { it.id })

    override suspend fun searchMessages(roomId: String, pattern: String, limit: Int): List<ChatMessageEntity> {
        val query = pattern.removePrefix("%").removeSuffix("%").replace("\\%", "%").replace("\\_", "_").replace("\\\\", "\\")
        return messages.value[roomId]
            .orEmpty()
            .filter {
                !it.isDeleted &&
                    (
                        it.text.contains(query, ignoreCase = true) ||
                            it.senderName.contains(query, ignoreCase = true) ||
                            it.quotedText?.contains(query, ignoreCase = true) == true
                    )
            }
            .sortedByDescending { it.createdAtMillis }
            .take(limit)
    }

    override suspend fun updateMessageText(roomId: String, messageId: String, text: String) {
        messages.value =
            messages.value +
            (
                roomId to
                    messages.value[roomId].orEmpty().map {
                        if (it.id == messageId) it.copy(text = text) else it
                    }
            )
    }

    override suspend fun updateMessageEdited(roomId: String, messageId: String, text: String, editedAtMillis: Long?) {
        messages.value =
            messages.value +
            (
                roomId to
                    messages.value[roomId].orEmpty().map {
                        if (it.id == messageId) {
                            // 与 ChatDao.updateMessageEdited 的 SQL 一致：正文变了（另一台设备编辑）旧原文作废，回显同一正文保留。
                            it.copy(text = text, isEdited = true, editedAtMillis = editedAtMillis, originalText = if (it.text == text) it.originalText else null)
                        } else {
                            it
                        }
                    }
            )
    }

    override suspend fun updateMessageRecalledByAdmin(roomId: String, messageId: String, text: String) {
        messages.value =
            messages.value +
            (
                roomId to
                    messages.value[roomId].orEmpty().map {
                        if (it.id == messageId) {
                            it.copy(text = text, isDeleted = true, recalledByAdmin = true, isPinned = false, pinnedAtMillis = null, pinnedBy = null)
                        } else {
                            it
                        }
                    }
            )
    }

    override suspend fun updateMessageDeleted(roomId: String, messageId: String, text: String) {
        messages.value =
            messages.value +
            (
                roomId to
                    messages.value[roomId].orEmpty().map {
                        if (it.id == messageId) {
                            it.copy(text = text, isDeleted = true, isPinned = false, pinnedAtMillis = null, pinnedBy = null)
                        } else {
                            it
                        }
                    }
            )
    }

    override suspend fun updateMessageStatus(messageId: String, status: String) {
        statusUpdates += status
        messages.value =
            messages.value.mapValues { (_, roomMessages) ->
                roomMessages.map { if (it.id == messageId) it.copy(status = status) else it }
            }
    }

    override suspend fun updatePendingMessageStatus(messageId: String, roomId: String, senderId: String, status: String): Int {
        val message = findMessage(messageId)?.takeIf {
            it.roomId == roomId && it.senderId == senderId && it.status == MessageStatus.Pending.name
        } ?: return 0
        upsertMessage(message.copy(status = status))
        afterPendingStatusUpdate?.invoke()
        return 1
    }

    override suspend fun recoverInterruptedMessages(): Int {
        val pending = messages.value.values.flatten().filter { it.id.startsWith("local-") && it.status == "Pending" }
        pending.forEach { upsertMessage(it.copy(status = "Interrupted")) }
        return pending.size
    }

    override suspend fun claimMessageRetry(messageId: String, expectedStatus: String): Int {
        val message = findMessage(messageId)?.takeIf { it.status == expectedStatus } ?: return 0
        upsertMessage(message.copy(status = "Pending"))
        return 1
    }

    override suspend fun updateMessagePin(roomId: String, messageId: String, isPinned: Boolean, pinnedAtMillis: Long?, pinnedBy: String?) {
        messages.value =
            messages.value +
            (
                roomId to
                    messages.value[roomId].orEmpty().map {
                        if (it.id == messageId) {
                            it.copy(isPinned = isPinned, pinnedAtMillis = pinnedAtMillis, pinnedBy = pinnedBy)
                        } else {
                            it
                        }
                    }
            )
    }

    override suspend fun updateMessageReactions(roomId: String, messageId: String, reactionsJson: String) {
        messages.value =
            messages.value +
            (
                roomId to
                    messages.value[roomId].orEmpty().map {
                        if (it.id == messageId) it.copy(reactionsJson = reactionsJson) else it
                    }
            )
    }

    override suspend fun deleteMessage(messageId: String) {
        messages.value =
            messages.value.mapValues { (_, roomMessages) ->
                roomMessages.filterNot { it.id == messageId }
            }
    }

    override suspend fun deleteMessages(roomId: String, messageIds: List<String>) {
        messages.value = messages.value + (roomId to messages.value[roomId].orEmpty().filterNot { it.id in messageIds })
    }

    override suspend fun markMessageRemoved(roomId: String, messageId: String, text: String, reason: Int?, byAdmin: Boolean, retain: Boolean) {
        messages.value =
            messages.value +
            (
                roomId to
                    messages.value[roomId].orEmpty().map {
                        if (it.id == messageId) {
                            it.copy(
                                retainedText = if (retain) (if (!it.isDeleted) it.text else it.retainedText) else null,
                                partsJson = if (retain) it.partsJson else "[]",
                                rawJson = null,
                                text = text,
                                isDeleted = true,
                                recalledByAdmin = byAdmin,
                                deletedReason = reason,
                                isPinned = false,
                                pinnedAtMillis = null,
                                pinnedBy = null,
                            )
                        } else {
                            it
                        }
                    }
            )
    }

    override suspend fun markHistoryRetained(roomId: String, untilMillis: Long, text: String, reason: Int) {
        messages.value =
            messages.value +
            (
                roomId to
                    messages.value[roomId].orEmpty().map {
                        if (!it.isDeleted && it.status == "Sent" && !it.id.startsWith("local-") && it.createdAtMillis <= untilMillis) {
                            it.copy(retainedText = it.text, rawJson = null, text = text, isDeleted = true, deletedReason = reason, isPinned = false, pinnedAtMillis = null, pinnedBy = null)
                        } else {
                            it
                        }
                    }
            )
    }

    override suspend fun findDeletedMessagesWithContent(): List<ChatMessageEntity> =
        messages.value.values.flatten().filter { it.isDeleted && (it.retainedText != null || it.partsJson != "[]" || it.rawJson != null) }

    override suspend fun wipeRetainedContent(messageIds: List<String>): Int {
        var count = 0
        messages.value =
            messages.value.mapValues { (_, roomMessages) ->
                roomMessages.map {
                    if (it.isDeleted && it.id in messageIds) {
                        count++
                        it.copy(retainedText = null, partsJson = "[]", rawJson = null)
                    } else {
                        it
                    }
                }
            }
        return count
    }

    override suspend fun resetSummaryPreviews(messageIds: List<String>, text: String): Int {
        var count = 0
        summaries.value = summaries.value.map { if (it.lastMessageId in messageIds) it.copy(lastMessagePreview = text).also { count++ } else it }
        return count
    }

    override suspend fun deleteMessagesInWindowExcept(roomId: String, fromMillis: Long, toMillis: Long, keepIds: List<String>): Int {
        val before = messages.value[roomId].orEmpty()
        val after =
            before.filterNot {
                it.createdAtMillis in fromMillis..toMillis &&
                    it.status !in setOf("Pending", "Failed", "Interrupted") &&
                    !it.id.startsWith("local-") &&
                    it.id !in keepIds
            }
        messages.value = messages.value + (roomId to after)
        return before.size - after.size
    }

    override suspend fun clearArchivedSummaries() {
        summaries.value = summaries.value.filter { it.archivedAtMillis == null }
    }

    override suspend fun deleteMessagesUntil(roomId: String, untilMillis: Long) {
        messages.value =
            messages.value +
                (roomId to messages.value[roomId].orEmpty().filterNot { it.createdAtMillis <= untilMillis && it.status !in setOf("Pending", "Failed", "Interrupted") })
    }

    override suspend fun markRead(roomId: String) {
        summaries.value =
            summaries.value.map {
                if (it.roomId == roomId) it.copy(unreadCount = 0, markedUnread = false, unreadMentionCount = 0, firstUnreadMentionMessageId = null) else it
            }
    }

    override suspend fun updateMentions(roomId: String, count: Int, firstMessageId: String?) {
        summaries.value =
            summaries.value.map { if (it.roomId == roomId) it.copy(unreadMentionCount = count, firstUnreadMentionMessageId = firstMessageId) else it }
    }

    override suspend fun updateUnreadCount(roomId: String, unreadCount: Int) {
        summaries.value = summaries.value.map { if (it.roomId == roomId) it.copy(unreadCount = unreadCount) else it }
    }

    override suspend fun pruneMessages(roomId: String, keep: Int) {
        val roomMessages = messages.value[roomId].orEmpty()
        val protected = roomMessages.filter { it.status in setOf("Pending", "Failed", "Interrupted") }
        val kept =
            protected +
                roomMessages
                    .filterNot { it.status in setOf("Pending", "Failed", "Interrupted") }
                    .sortedByDescending { it.createdAtMillis }
                    .take(keep)
        messages.value = messages.value + (roomId to kept)
    }

    override suspend fun replaceMessagesForRefresh(roomId: String, messages: List<ChatMessageEntity>) {
        beforeRefreshReplace?.invoke()
        clearMessages(roomId)
        upsertMessages(messages)
    }

    // 017 序号同步状态（真实库是 room_sync_state 表）。
    val syncStates = mutableMapOf<String, RoomSyncStateEntity>()

    override suspend fun countConfirmedMessages(roomId: String): Int =
        messages.value[roomId].orEmpty().count { it.status !in setOf("Pending", "Failed", "Interrupted") }

    override suspend fun confirmedMessageKeys(roomId: String): List<MessageOrderKey> =
        messages.value[roomId].orEmpty()
            .filter { it.status !in setOf("Pending", "Failed", "Interrupted") }
            .map { MessageOrderKey(it.id, it.roomSeq, it.createdAtMillis) }

    override suspend fun deleteMessagesByIds(roomId: String, ids: List<String>) {
        val drop = ids.toSet()
        messages.value = messages.value + (roomId to messages.value[roomId].orEmpty().filterNot { it.id in drop })
    }

    override suspend fun seqsAbove(roomId: String, after: Long): List<Long> =
        messages.value[roomId].orEmpty().mapNotNull { it.roomSeq }.filter { it > after }.sorted()

    override suspend fun maxSeq(roomId: String): Long? = messages.value[roomId].orEmpty().mapNotNull { it.roomSeq }.maxOrNull()

    override suspend fun findSyncState(roomId: String): RoomSyncStateEntity? = syncStates[roomId]

    override suspend fun upsertSyncState(state: RoomSyncStateEntity) {
        syncStates[state.roomId] = state
    }

    override suspend fun deleteSyncState(roomId: String) {
        syncStates.remove(roomId)
    }

    override suspend fun clearSyncStates() {
        syncStates.clear()
    }

    override suspend fun deleteBelowGap(roomId: String, gapTo: Long, beforeMillis: Long): Int {
        val before = messages.value[roomId].orEmpty()
        val kept =
            before.filterNot {
                it.status !in setOf("Pending", "Failed", "Interrupted") && !it.id.startsWith("local-") &&
                    ((it.roomSeq != null && it.roomSeq <= gapTo) || (it.roomSeq == null && it.createdAtMillis < beforeMillis))
            }
        messages.value = messages.value + (roomId to kept)
        return before.size - kept.size
    }

    override suspend fun clearMessages() {
        messages.value = emptyMap()
    }

    override suspend fun clearSummaries() {
        summaries.value = emptyList()
    }

    override suspend fun clearMessages(roomId: String) {
        messages.value = messages.value - roomId
    }

    override suspend fun deleteSummary(roomId: String) {
        summaries.value = summaries.value.filterNot { it.roomId == roomId }
    }

    override suspend fun deleteRoom(roomId: String) {
        clearMessages(roomId)
        deleteSummary(roomId)
        deleteSyncState(roomId)
    }
}

private class FakeContactDao : ContactDao {
    private val contacts = MutableStateFlow<List<ContactEntity>>(emptyList())

    override suspend fun findAll(): List<ContactEntity> = contacts.value

    override fun observeContacts(): Flow<List<ContactEntity>> =
        contacts.map { list -> list.sortedBy { it.displayName.lowercase() } }

    override suspend fun search(query: String): List<ContactEntity> =
        contacts.value
            .filter {
                it.accountName.contains(query, ignoreCase = true) ||
                    it.displayName.contains(query, ignoreCase = true)
            }
            .sortedBy { it.displayName.lowercase() }

    override suspend fun upsert(contact: ContactEntity) {
        contacts.value = contacts.value.filterNot { it.userId == contact.userId } + contact
    }

    override suspend fun upsertAll(contacts: List<ContactEntity>) {
        contacts.forEach { upsert(it) }
    }

    override suspend fun remove(userId: String) {
        contacts.value = contacts.value.filterNot { it.userId == userId }
    }

    override suspend fun removeAll(userIds: List<String>) {
        contacts.value = contacts.value.filterNot { it.userId in userIds }
    }

    override suspend fun clear() {
        contacts.value = emptyList()
    }
}

internal class FakeChatRemoteDataSource : ChatRemoteDataSource {
    var realUploadSignature = false
    var failNextUpload = false
    var uploadFailure: ((ByteArray) -> Throwable?)? = null
    var failNextFetchChats = false
    var beforeFetchChats: (suspend () -> Unit)? = null
    var downloadPayload = "downloaded".encodeToByteArray()
    var beforeUpload: (suspend () -> Unit)? = null
    var beforeSignature: (suspend () -> Unit)? = null
    var beforeSend: (suspend () -> Unit)? = null
    var beforeRichSend: (suspend () -> Unit)? = null
    val tokens = mutableListOf<String>()
    var markedReadMessageId = ""
    var failNextSend = false
    /** 016 P4：按序抛出的发送失败（每次明文发送调用消费一个），用于验证自动重试。 */
    val sendFailures = ArrayDeque<Throwable>()
    /** 016 P4：每次明文发送调用收到的幂等键。 */
    val sendIdempotencyKeys = mutableListOf<String?>()
    /** 016 P4：响应前回调（模拟 WS 先推送同一条服务端消息）。 */
    var beforeSendResponse: (suspend () -> Unit)? = null
    var failNextLoad = false
    var beforeLoadMessages: (suspend () -> Unit)? = null
    var latestPage: List<BackendChatMessage>? = null
    var roomPinned: Boolean? = null
    var lastNotificationSettings: Int? = null
    var pinned: Boolean? = null
    var lastReactionKey = ""
    var serverReactions: List<MessageReactionSummary>? = emptyList()
    var failFetchReactions = false
    var beforeFetchReactions: (suspend () -> Unit)? = null
    val fetchedReactions = mutableListOf<String>()
    var lastQuotedMessageId: String? = null
    var lastRichContent: String? = null
    var lastRichParts: List<MessagePart> = emptyList()
    var uploadedBytes: ByteArray? = null
    val signaturePartTypes = mutableListOf<String>()
    val signaturePurposes = mutableListOf<String?>()
    val commitKeys = mutableListOf<String>()
    val commitSizes = mutableListOf<Long?>()
    var plaintextSendCalls = 0
    var richSendCalls = 0
    var lastBeforeId: String? = null
    var olderPage: List<BackendChatMessage> = emptyList()
    var archivedRooms = mutableListOf<String>()
    var restoredRooms = mutableListOf<String>()
    var readsCalls = 0
    var favoriteCalls = 0
    var favoritesCalls = 0
    var globalSearchCalls = 0
    var suggestionCalls = 0
    var trendingCalls = 0
    var chatCleared = false
    var unreadCounts: List<BackendUnreadCount> =
        listOf(BackendUnreadCount(roomId = "room-1", unreadCount = 7))
    var singleUnreadCount = 9
    var singleLastReadAt: String? = null
    var singleLastReadMessageId: String? = null

    override suspend fun fetchChats(token: String): List<BackendChatSummary> {
        beforeFetchChats?.invoke()
        if (failNextFetchChats) { failNextFetchChats = false; error("refresh chats failed") }
        tokens += token
        chatSummariesOverride?.let { all -> return all.filterNot { it.roomId in hiddenRooms } }
        return listOf(
            BackendChatSummary(
                roomId = "room-1",
                name = "Room 1",
                roomType = "group",
                unreadCount = 3,
                lastMessage =
                    BackendChatMessagePreview(
                        id = "m1",
                        content = if (chatCleared) "暂无消息" else "seed",
                        createdAt = "2026-07-04T00:00:00Z",
                    ),
            ),
        )
    }

    override suspend fun fetchUnreadCounts(token: String): List<BackendUnreadCount> {
        tokens += token
        return unreadCounts
    }

    override suspend fun fetchUnreadCount(roomId: String, token: String): BackendUnreadCount {
        tokens += token
        return BackendUnreadCount(roomId = roomId, unreadCount = singleUnreadCount, lastReadMessageId = singleLastReadMessageId, lastReadAt = singleLastReadAt)
    }

    var aroundPage: List<BackendChatMessage>? = null
    var aroundRequests = mutableListOf<Pair<String, Int>>()
    var pinnedList: List<BackendChatMessage>? = null

    override suspend fun loadMessagesAround(roomId: String, messageId: String, token: String, limit: Int): List<BackendChatMessage> {
        tokens += token
        aroundRequests += messageId to limit
        return aroundPage ?: throw com.redcode.im.androidapp.network.NetworkFailure(statusCode = 404, message = "消息不存在")
    }

    override suspend fun fetchPinnedMessages(roomId: String, token: String): List<BackendChatMessage>? {
        tokens += token
        return pinnedList
    }

    /** 017：`messages/sync` 的假实现；为 null 表示旧服务端（404）。每次调用记录 `after_seq`。 */
    var syncHandler: (suspend (roomId: String, afterSeq: Long, limit: Int) -> com.redcode.im.androidapp.data.chat.BackendSyncPage?)? = null
    val syncCalls = mutableListOf<Long>()

    override suspend fun syncMessages(roomId: String, token: String, afterSeq: Long, limit: Int): com.redcode.im.androidapp.data.chat.BackendSyncPage? {
        syncCalls += afterSeq
        return syncHandler?.invoke(roomId, afterSeq, limit)
    }

    override suspend fun loadMessages(
        roomId: String,
        token: String,
        limit: Int,
        beforeId: String?,
        sinceId: String?,
    ): List<BackendChatMessage> {
        tokens += token
        if (failNextLoad) {
            failNextLoad = false
            error("load failed")
        }
        beforeLoadMessages?.invoke()
        lastBeforeId = beforeId
        if (beforeId != null && olderPage.isNotEmpty()) {
            return olderPage
        }
        return latestPage ?: listOf(
            BackendChatMessage(
                id = "m1",
                roomId = roomId,
                senderId = "user-a",
                senderUsername = "alice",
                content = "seed",
                createdAt = "2026-07-04T00:00:00Z",
            ),
        )
    }

    /** 发送前翻译：每次发送请求带的 `original_text`（按调用顺序；没带为 null）。 */
    val sentOriginalTexts = mutableListOf<String?>()

    /** 服务端回包里给发送人的 `original_text`；null 模拟旧服务端忽略该字段。 */
    var responseOriginalText: String? = null
    val editedOriginalTexts = mutableListOf<String?>()

    override suspend fun sendTextMessage(
        roomId: String,
        content: String,
        token: String,
        quotedMessageId: String?,
        idempotencyKey: String?,
        originalText: String?,
    ): BackendChatMessage {
        sentOriginalTexts += originalText
        return sendTextMessage(roomId, content, token, quotedMessageId, idempotencyKey).copy(originalText = responseOriginalText)
    }

    override suspend fun sendRichMessage(
        roomId: String,
        content: String?,
        parts: List<MessagePart>,
        token: String,
        quotedMessageId: String?,
        idempotencyKey: String?,
        originalText: String?,
    ): BackendChatMessage {
        sentOriginalTexts += originalText
        return sendRichMessage(roomId, content, parts, token, quotedMessageId, idempotencyKey).copy(originalText = responseOriginalText)
    }

    override suspend fun editMessage(roomId: String, messageId: String, content: String, token: String, originalText: String?): BackendChatMessage {
        editedOriginalTexts += originalText
        return editMessage(roomId, messageId, content, token).copy(originalText = originalText)
    }

    override suspend fun sendTextMessage(
        roomId: String,
        content: String,
        token: String,
        quotedMessageId: String?,
        idempotencyKey: String?,
    ): BackendChatMessage {
        plaintextSendCalls += 1
        sendIdempotencyKeys += idempotencyKey
        beforeSend?.invoke()
        tokens += token
        lastQuotedMessageId = quotedMessageId
        if (failNextSend) {
            failNextSend = false
            error("send failed")
        }
        sendFailures.removeFirstOrNull()?.let { throw it }
        beforeSendResponse?.invoke()
        return BackendChatMessage(
            id = "m2",
            roomId = roomId,
            senderId = "user-me",
            senderUsername = "me",
            content = content,
            createdAt = "2026-07-04T00:00:01Z",
            quotedMessage =
                quotedMessageId?.let {
                    com.redcode.im.androidapp.data.chat.BackendQuotedMessage(
                        id = it,
                        roomId = roomId,
                        senderId = "user-a",
                        senderUsername = "alice",
                        content = "seed",
                        createdAt = "2026-07-04T00:00:00Z",
                    )
                },
        )
    }

    override suspend fun sendRichMessage(
        roomId: String,
        content: String?,
        parts: List<MessagePart>,
        token: String,
        quotedMessageId: String?,
        idempotencyKey: String?,
    ): BackendChatMessage {
        richSendCalls += 1
        sendIdempotencyKeys += idempotencyKey
        beforeRichSend?.invoke()
        tokens += token
        lastQuotedMessageId = quotedMessageId
        lastRichContent = content
        lastRichParts = parts
        if (failNextSend) {
            failNextSend = false
            error("send failed")
        }
        sendFailures.removeFirstOrNull()?.let { throw it }
        beforeSendResponse?.invoke()
        return BackendChatMessage(
            id = "m2",
            roomId = roomId,
            senderId = "user-me",
            senderUsername = "me",
            content = content ?: "[附件]",
            createdAt = "2026-07-04T00:00:01Z",
            parts =
                lastRichParts.map { part ->
                    val attachment = part.attachment
                    BackendMessagePart(
                        position = part.position,
                        partType = part.type.toWireName(),
                        text = part.text,
                        attachment =
                            attachment?.let {
                                BackendMessageAttachment(
                                    key = it.key,
                                    name = it.name,
                                    mime = it.mime,
                                    size = it.size,
                                    width = it.width,
                                    height = it.height,
                                    durationMs = it.durationMs,
                                    thumbnailKey = it.thumbnailKey,
                                )
                            },
                    )
                },
        )
    }

    override suspend fun requestAttachmentSignature(
        roomId: String,
        partType: String,
        filename: String?,
        contentType: String?,
        fileSize: Long?,
        token: String,
        hashValue: String?,
        hashAlg: Int?,
        purpose: String?,
    ): MessageAttachmentSignatureResponse {
        tokens += token
        signaturePartTypes += partType
        signaturePurposes += purpose
        beforeSignature?.invoke()
        val extension =
            when (partType) {
                "image" -> "png"
                "video" -> "mp4"
                "audio" -> "m4a"
                else -> "bin"
            }
        val key = if (purpose == "thumbnail") "messages/$roomId/thumbnails_20261027/test.jpg" else "messages/$roomId/${partType}s_20260705/test.$extension"
        return MessageAttachmentSignatureResponse(success = true, key = key,
            signature = if (realUploadSignature) DirectUploadSignature("https://asset.example/upload", key = key) else null)
    }

    override suspend fun commitAttachmentUpload(
        roomId: String,
        key: String,
        fileSize: Long?,
        token: String,
        hashValue: String?,
        hashAlg: Int?,
    ): MessageAttachmentCommitResponse {
        tokens += token
        commitKeys += key
        commitSizes += fileSize
        return MessageAttachmentCommitResponse(success = true)
    }

    override suspend fun uploadAttachmentBytes(signature: DirectUploadSignature, bytes: ByteArray, contentType: String?) {
        beforeUpload?.invoke()
        if (failNextUpload) { failNextUpload = false; error("upload failed") }
        uploadFailure?.invoke(bytes)?.let { throw it }
        uploadedBytes = bytes
    }

    override suspend fun fetchAttachmentDownloadUrl(roomId: String, key: String, token: String, expiresInSeconds: Int): String? {
        tokens += token
        return "https://asset.example/$key"
    }

    override suspend fun downloadAttachmentBytes(url: String): ByteArray = downloadPayload

    override suspend fun markMessagesRead(roomId: String, messageId: String, token: String) {
        failMarkRead?.let { throw it }
        tokens += token
        markedReadMessageId = messageId
        readCalls += "$roomId:$messageId"
    }

    override suspend fun pinRoom(roomId: String, pinned: Boolean, token: String) {
        tokens += token
        roomPinned = pinned
    }

    override suspend fun updateNotificationSettings(roomId: String, notificationSettings: Int, token: String) {
        tokens += token
        lastNotificationSettings = notificationSettings
    }

    override suspend fun deleteMessage(roomId: String, messageId: String, token: String): BackendChatMessage {
        tokens += token
        return BackendChatMessage(
            id = messageId,
            roomId = roomId,
            senderId = "user-me",
            senderUsername = "me",
            content = "seed",
            createdAt = "2026-07-04T00:00:00Z",
            isDeleted = true,
        )
    }

    override suspend fun editMessage(roomId: String, messageId: String, content: String, token: String): BackendChatMessage {
        tokens += token
        return BackendChatMessage(
            id = messageId,
            roomId = roomId,
            senderId = "user-me",
            senderUsername = "me",
            content = content,
            createdAt = "2026-07-04T00:00:00Z",
            isEdited = true,
            editedAt = "2026-07-04T00:01:00Z",
        )
    }

    override suspend fun pinMessage(roomId: String, messageId: String, pinned: Boolean, token: String): BackendChatMessage? {
        tokens += token
        this.pinned = pinned
        return BackendChatMessage(
            id = messageId,
            roomId = roomId,
            senderId = "user-a",
            senderUsername = "alice",
            content = "seed",
            createdAt = "2026-07-04T00:00:00Z",
            isPinned = pinned,
            pinnedAt = if (pinned) "2026-07-04T00:00:02Z" else null,
            pinnedBy = if (pinned) "user-me" else null,
        )
    }

    override suspend fun addReaction(
        roomId: String,
        messageId: String,
        reactionKey: String,
        token: String,
    ): List<MessageReactionSummary> {
        tokens += token
        lastReactionKey = reactionKey
        return listOf(MessageReactionSummary(reactionKey = reactionKey, count = 1L, hasSelf = true))
    }

    override suspend fun removeReaction(
        roomId: String,
        messageId: String,
        reactionKey: String,
        token: String,
    ): List<MessageReactionSummary> {
        tokens += token
        lastReactionKey = reactionKey
        return emptyList()
    }

    override suspend fun fetchReactions(roomId: String, messageId: String, token: String): List<MessageReactionSummary>? {
        tokens += token
        fetchedReactions += "$roomId:$messageId"
        beforeFetchReactions?.invoke()
        if (failFetchReactions) error("reactions unavailable")
        return serverReactions
    }

    override suspend fun archiveChat(roomId: String, token: String) {
        tokens += token
        archivedRooms += roomId
        hiddenRooms += roomId
    }

    // ---------- 011 T027：会话分组、标为未读、全部已读 ----------
    /** false 模拟 v3 服务端：分组接口 404、标未读 404、没有全部已读接口。 */
    var v4Api = true
    val hiddenRooms = mutableSetOf<String>()
    var chatSummariesOverride: List<BackendChatSummary>? = null
    var folderResponses = ArrayDeque<BackendChatFoldersResponse>()
    val folderSinceRequests = mutableListOf<String?>()
    val markedUnreadCalls = mutableListOf<String>()
    val readCalls = mutableListOf<String>()
    var readAllCalls = 0
    var failMarkRead: Throwable? = null

    override suspend fun fetchChatFolders(token: String, since: String?): BackendChatFoldersResponse? {
        folderSinceRequests += since
        if (!v4Api) return null
        return folderResponses.removeFirstOrNull() ?: BackendChatFoldersResponse(serverTime = "t-empty")
    }

    override suspend fun setRoomMarkedUnread(roomId: String, marked: Boolean, token: String) {
        // v3 服务端实测：未匹配的路径返回空响应体的 403。
        if (!v4Api) throw com.redcode.im.androidapp.network.NetworkFailure(statusCode = 403, message = "HTTP 403")
        markedUnreadCalls += "$roomId:$marked"
    }

    override suspend fun markAllRoomsRead(token: String): Boolean {
        if (!v4Api) return false
        readAllCalls++
        return true
    }

    override suspend fun restoreChat(roomId: String, token: String) {
        tokens += token
        restoredRooms += roomId
        hiddenRooms -= roomId
    }

    override suspend fun clearMessages(roomId: String, token: String): Long {
        tokens += token
        chatCleared = true
        return 1
    }

    override suspend fun forwardMessage(targetRoomId: String, originalMessageId: String, token: String): BackendChatMessage {
        tokens += token
        return BackendChatMessage(
            id = "m-forwarded",
            roomId = targetRoomId,
            senderId = "user-me",
            senderUsername = "me",
            content = "forwarded",
            createdAt = "2026-07-04T00:00:03Z",
        )
    }

    override suspend fun fetchMessageReads(roomId: String, messageId: String, token: String): List<com.redcode.im.androidapp.core.model.MessageReadInfo> {
        tokens += token
        readsCalls += 1
        return emptyList()
    }

    override suspend fun favoriteMessage(roomId: String, messageId: String, favorite: Boolean, token: String) {
        tokens += token
        favoriteCalls += 1
    }

    override suspend fun fetchFavorites(limit: Int, offset: Int, token: String): List<com.redcode.im.androidapp.core.model.FavoriteMessage> {
        tokens += token
        favoritesCalls += 1
        return emptyList()
    }

    override suspend fun searchMessagesGlobal(
        query: String,
        roomId: String?,
        limit: Int,
        offset: Int,
        token: String,
    ): List<com.redcode.im.androidapp.core.model.GlobalMessageSearchResult> {
        tokens += token
        globalSearchCalls += 1
        return emptyList()
    }

    override suspend fun searchSuggestions(prefix: String, token: String): List<String> {
        tokens += token
        suggestionCalls += 1
        return emptyList()
    }

    override suspend fun fetchTrendingKeywords(token: String): List<com.redcode.im.androidapp.core.model.TrendingKeyword> {
        tokens += token
        trendingCalls += 1
        return emptyList()
    }
}

private class FakeFriendRemoteDataSource : FriendRemoteDataSource {
    val tokens = mutableListOf<String>()
    var friendRemark: String? = null
    var failFetchFriends = false
    var outgoingHistory: List<BackendFriendRequest> = emptyList()

    override suspend fun searchUsers(keyword: String, token: String, limit: Int): List<BackendUser> {
        tokens += token
        return listOf(BackendUser(id = "user-b", username = "bob", nickname = "Bob"))
    }

    var fetchFriendsCalls = 0

    override suspend fun fetchFriends(token: String): List<BackendFriendInfo> {
        tokens += token
        fetchFriendsCalls += 1
        if (failFetchFriends) error("offline")
        return listOf(
            BackendFriendInfo(user = BackendUser(id = "user-b", username = "bob", nickname = "Bob"), friendRemark = friendRemark),
        )
    }

    override suspend fun sendFriendRequest(targetUserId: String, message: String?, token: String): BackendFriendRequest {
        tokens += token
        return BackendFriendRequest(
            id = "req-out",
            requester = BackendUser(id = "user-me", username = "me"),
            addressee = BackendUser(id = targetUserId, username = "cici", nickname = "Cici"),
            status = "pending",
            message = message,
            isIncoming = false,
        )
    }

    override suspend fun fetchFriendRequests(direction: String?, status: String?, token: String): List<BackendFriendRequest> {
        tokens += token
        return if (direction == "incoming") {
            listOf(
                BackendFriendRequest(
                    id = "req-1",
                    requester = BackendUser(id = "user-a", username = "alice", nickname = "Alice"),
                    addressee = BackendUser(id = "user-me", username = "me"),
                    status = "pending",
                    isIncoming = true,
                ),
            )
        } else {
            outgoingHistory
        }
    }

    override suspend fun respondFriendRequest(requestId: String, accept: Boolean, token: String): BackendFriendRequest {
        tokens += token
        return BackendFriendRequest(
            id = requestId,
            requester = BackendUser(id = "user-a", username = "alice", nickname = "Alice"),
            addressee = BackendUser(id = "user-me", username = "me"),
            status = if (accept) "accepted" else "declined",
            isIncoming = true,
        )
    }

    override suspend fun withdrawFriendRequest(requestId: String, token: String): BackendFriendRequest {
        tokens += token
        return BackendFriendRequest(
            id = requestId,
            requester = BackendUser(id = "user-me", username = "me"),
            addressee = BackendUser(id = "user-b", username = "bob", nickname = "Bob"),
            status = "withdrawn",
            isIncoming = false,
        )
    }

    override suspend fun ensurePrivateChat(friendUserId: String, token: String): EnsurePrivateChatResponse {
        tokens += token
        return EnsurePrivateChatResponse(roomId = "room-private", roomName = "Bob")
    }

    override suspend fun fetchUser(userId: String, token: String): BackendUser {
        tokens += token
        return BackendUser(id = userId, username = "bob", nickname = "Bob")
    }

    override suspend fun updateFriendRemark(friendUserId: String, remark: String?, token: String): String? {
        tokens += token
        friendRemark = remark
        return remark
    }

    override suspend fun deleteFriend(friendUserId: String, token: String) {
        tokens += token
    }
}

private suspend fun expectIllegalState(block: suspend () -> Unit) {
    try {
        block()
    } catch (_: IllegalStateException) {
        return
    }
    org.junit.Assert.fail("expected IllegalStateException")
}
