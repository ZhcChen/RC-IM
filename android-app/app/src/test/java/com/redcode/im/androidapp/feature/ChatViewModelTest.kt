package com.redcode.im.androidapp.feature

import androidx.compose.foundation.text.input.setTextAndPlaceCursorAtEnd
import androidx.compose.foundation.text.input.TextFieldBuffer
import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.runtime.snapshots.Snapshot
import androidx.compose.ui.text.TextRange
import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.core.model.ChatRoomPreferences
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.core.model.StickerItem
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.core.model.redCodeDefaultStickerPacks
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.PendingAcceptanceResult
import com.redcode.im.androidapp.data.chat.PendingAttachmentAcceptanceUnknownException
import com.redcode.im.androidapp.data.chat.PendingAttachmentReconciliation
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.emoji.EmojiRepository
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.data.uploads.InMemoryUploadPolicyRepository
import com.redcode.im.androidapp.data.uploads.UploadPolicy
import com.redcode.im.androidapp.data.uploads.UploadPolicyRepository
import com.redcode.im.androidapp.feature.chat.AudioPlaybackController
import com.redcode.im.androidapp.feature.chat.AudioPlaybackPhase
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.feature.chat.composerSendAllowed
import com.redcode.im.androidapp.feature.chat.ChatListViewModel
import com.redcode.im.androidapp.feature.chat.chatListSections
import com.redcode.im.androidapp.feature.chat.GroupAvatarTile
import com.redcode.im.androidapp.feature.chat.MessageForwardViewModel
import com.redcode.im.androidapp.feature.chat.groupAvatarTiles
import java.io.File
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Job
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.job
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ChatViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun chatDetail_markReadFailureIsShownWithoutUncaughtException() = runTest {
        val repository = object : ChatRepository by InMemoryChatRepository() {
            override suspend fun markRead(roomId: String) { throw java.io.IOException("read unavailable") }
        }
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        advanceUntilIdle()
        viewModel.markRead()
        advanceUntilIdle()
        assertEquals("read unavailable", viewModel.uiState.value.errorMessage)
    }

    @Test
    fun chatDetail_markReadCancellationPropagatesWithoutUserError() = runTest {
        var readJob: Job? = null
        val repository = object : ChatRepository by InMemoryChatRepository() {
            override suspend fun markRead(roomId: String) {
                readJob = currentCoroutineContext().job
                throw CancellationException("read cancelled")
            }
        }
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        advanceUntilIdle()
        viewModel.markRead()
        advanceUntilIdle()
        assertTrue(readJob!!.isCancelled)
        assertEquals(null, viewModel.uiState.value.errorMessage)
    }

    @Test
    fun chatList_exposesSeedConversation() =
        runTest {
            val viewModel = ChatListViewModel(InMemoryChatRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.chats.collect() }
            advanceUntilIdle()

            assertEquals("RedCode 测试群", viewModel.chats.value.single().title)
            collectJob.cancel()
        }

    @Test
    fun chatList_togglePinnedAndMutedUpdatesConversation() =
        runTest {
            val viewModel = ChatListViewModel(InMemoryChatRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.chats.collect() }
            advanceUntilIdle()

            viewModel.togglePinned(viewModel.chats.value.single())
            advanceUntilIdle()
            viewModel.toggleMuted(viewModel.chats.value.single())
            advanceUntilIdle()

            val chat = viewModel.chats.value.single()
            assertEquals(true, chat.isPinned)
            assertEquals(true, chat.isMuted)
            assertEquals(null, viewModel.errorMessage.value)
            collectJob.cancel()
        }

    @Test
    fun chatList_uiChatsCoalescesRapidUpdatesToLatest() =
        runTest {
            val repository = InMemoryChatRepository()
            val viewModel = ChatListViewModel(repository)
            val collectJob =
                backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
                    viewModel.uiChats.collect()
            }
            advanceUntilIdle()
            val initialPreview = viewModel.uiChats.value.single().lastMessagePreview

            repository.sendText(roomId = "room-general", senderId = "me", senderName = "我", text = "第一条", quotedMessageId = null)
            runCurrent()
            assertEquals(initialPreview, viewModel.uiChats.value.single().lastMessagePreview)

            repository.sendText(roomId = "room-general", senderId = "me", senderName = "我", text = "第二条", quotedMessageId = null)
            repository.sendText(roomId = "room-general", senderId = "me", senderName = "我", text = "第三条", quotedMessageId = null)
            runCurrent()

            assertEquals(initialPreview, viewModel.uiChats.value.single().lastMessagePreview)
            advanceTimeBy(2_000)
            repository.sendText(roomId = "room-general", senderId = "me", senderName = "我", text = "第四条", quotedMessageId = null)
            runCurrent()

            // 高频更新会不断重置安静窗口，窗口内 UI 保持稳定，只在安静后落到最新值。
            assertEquals(initialPreview, viewModel.uiChats.value.single().lastMessagePreview)
            advanceTimeBy(3_000)
            runCurrent()
            assertEquals("第四条", viewModel.uiChats.value.single().lastMessagePreview)
            collectJob.cancel()
        }

    @Test
    fun chatList_refreshNowImmediatelyPublishesLatest() =
        runTest {
            val repository = InMemoryChatRepository()
            val viewModel = ChatListViewModel(repository)
            val collectJob =
                backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
                    viewModel.uiChats.collect()
                }
            advanceUntilIdle()

            repository.sendText(roomId = "room-general", senderId = "me", senderName = "我", text = "最新消息", quotedMessageId = null)
            runCurrent()
            assertEquals(
                "原生 Android 迁移基座已就绪",
                viewModel.uiChats.value.single().lastMessagePreview,
            )

            viewModel.refreshNow()
            runCurrent()

            assertEquals("最新消息", viewModel.uiChats.value.single().lastMessagePreview)
            collectJob.cancel()
        }

    @Test
    fun chatList_explicitPinnedAndMutedSettersUpdateConversation() =
        runTest {
            val viewModel = ChatListViewModel(InMemoryChatRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.chats.collect() }
            advanceUntilIdle()

            viewModel.setChatPinned(viewModel.chats.value.single(), pinned = true)
            advanceUntilIdle()
            viewModel.setChatMuted(viewModel.chats.value.single(), muted = true)
            advanceUntilIdle()

            val chat = viewModel.chats.value.single()
            assertEquals(true, chat.isPinned)
            assertEquals(true, chat.isMuted)
            assertEquals(null, viewModel.errorMessage.value)
            collectJob.cancel()
        }

    @Test
    fun chatList_setNotificationModeUpdatesConversation() =
        runTest {
            val viewModel = ChatListViewModel(InMemoryChatRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.chats.collect() }
            advanceUntilIdle()

            viewModel.setNotificationMode(viewModel.chats.value.single(), ChatNotificationMode.MentionsOnly)
            advanceUntilIdle()

            val chat = viewModel.chats.value.single()
            assertEquals(ChatNotificationMode.MentionsOnly, chat.notificationMode)
            assertEquals(false, chat.isMuted)
            assertEquals(null, viewModel.errorMessage.value)
            collectJob.cancel()
        }

    @Test
    fun chatList_refreshesChatsThenUnreadCounts() =
        runTest {
            val repository = RecordingUnreadChatRepository()
            val viewModel = ChatListViewModel(repository)
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.chats.collect() }
            advanceUntilIdle()

            // 首屏：先会话再未读，并发已归档同步（启动时跳过重复的第二次 refreshChats；进入已归档页仍会同步收件箱）。
            assertEquals(
                listOf("refreshChats", "refreshUnreadCounts", "refreshArchivedChats"),
                repository.calls,
            )
            collectJob.cancel()
        }

    @Test
    fun chatList_loadsGroupMembersForGroupConversations() =
        runTest {
            val roomRepository =
                object : RoomRepository by InMemoryRoomRepository() {
                    val refreshedRooms = mutableListOf<String>()

                    override suspend fun refreshMembers(roomId: String): List<RoomMember> {
                        refreshedRooms += roomId
                        return listOf(RoomMember(userId = "u1", username = "member1", nickname = "成员1"))
                    }
                }
            val viewModel = ChatListViewModel(InMemoryChatRepository(), roomRepository)
            val collectJob =
                backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
                    viewModel.groupMembers.collect()
                }
            advanceUntilIdle()

            assertEquals(listOf("room-general"), roomRepository.refreshedRooms)
            assertEquals(
                listOf("u1"),
                viewModel.groupMembers.value["room-general"]?.map { it.userId },
            )
            collectJob.cancel()
        }

    @Test
    fun groupAvatar_movesCurrentUserToEndAndKeepsFourTiles() {
        val members =
            listOf(
                RoomMember(userId = "me", username = "me"),
                RoomMember(userId = "a", username = "a"),
                RoomMember(userId = "b", username = "b"),
                RoomMember(userId = "c", username = "c"),
                RoomMember(userId = "d", username = "d"),
            )

        val tiles = groupAvatarTiles(members, currentUserId = "me")

        assertEquals(
            listOf("a", "b", "c", "d"),
            tiles.mapNotNull { it.member?.userId },
        )
        assertTrue(tiles.none { it.moreCount > 0 })
    }

    @Test
    fun groupAvatar_showsMoreTileWhenFewerThanFourMembers() {
        val members =
            listOf(
                RoomMember(userId = "a", username = "a"),
                RoomMember(userId = "b", username = "b"),
            )

        val tiles = groupAvatarTiles(members, currentUserId = "me", memberCount = 5)

        assertEquals(2, tiles.count { it.member != null })
        assertEquals(GroupAvatarTile(moreCount = 3), tiles.last())
    }

    @Test
    fun chatList_sectionsPutFavoriteRoomAtTop() {
        val favorite =
            ChatSummary(
                roomId = "room-favorite",
                title = "收藏夹",
                roomType = com.redcode.im.androidapp.core.model.ChatRoomType.Favorite,
                lastMessagePreview = "",
                isPinned = false,
            )
        val pinnedGroup =
            ChatSummary(
                roomId = "room-general",
                title = "RedCode 测试群",
                roomType = com.redcode.im.androidapp.core.model.ChatRoomType.Group,
                lastMessagePreview = "hi",
                isPinned = true,
            )
        val direct =
            ChatSummary(
                roomId = "room-direct",
                title = "好友",
                roomType = com.redcode.im.androidapp.core.model.ChatRoomType.Direct,
                lastMessagePreview = "hello",
            )

        val sections = chatListSections(listOf(direct, pinnedGroup, favorite))

        assertEquals(listOf("room-favorite"), sections.favorite.map { it.roomId })
        assertEquals(listOf("room-general"), sections.pinned.map { it.roomId })
        assertEquals(listOf("room-direct"), sections.recent.map { it.roomId })
    }

    @Test
    fun chatList_archiveShowsUndoTargetAndRestoreRemovesIt() =
        runTest {
            val repository = InMemoryChatRepository()
            val viewModel = ChatListViewModel(repository)
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.chats.collect() }
            advanceUntilIdle()
            val chat = viewModel.chats.value.single()

            viewModel.archiveChat(chat)
            advanceUntilIdle()

            assertEquals(emptyList<Any>(), viewModel.chats.value)
            assertEquals(chat, viewModel.archivedChat.value)

            viewModel.restoreArchivedChat()
            advanceUntilIdle()

            assertEquals(listOf(chat), viewModel.chats.value)
            assertEquals(null, viewModel.archivedChat.value)
            assertEquals(null, viewModel.errorMessage.value)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_favoriteClearAndForwardUpdateState() =
        runTest {
            val repository = InMemoryChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                    settingsRepository = com.redcode.im.androidapp.data.settings.InMemorySettingsRepository(),
                    roomRepository = object : com.redcode.im.androidapp.data.rooms.RoomRepository by com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository() {
                        override suspend fun getRoom(roomId: String) = com.redcode.im.androidapp.core.model.RoomInfo(roomId, "Group", ownerId = "user-me")
                    },
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            val seed = viewModel.uiState.value.messages.single()

            viewModel.toggleFavorite(seed)
            advanceUntilIdle()

            assertEquals(setOf(seed.id), viewModel.uiState.value.favoritedMessageIds)

            viewModel.forwardTo("room-general", seed)
            advanceUntilIdle()

            assertEquals(2, viewModel.uiState.value.messages.size)
            assertEquals("转发：${seed.text}", viewModel.uiState.value.messages.last().text)
            assertEquals(null, viewModel.uiState.value.errorMessage)

            viewModel.clearHistory()
            advanceUntilIdle()

            assertEquals(emptyList<Any>(), viewModel.uiState.value.messages)
            assertEquals(false, viewModel.uiState.value.isClearingHistory)
            assertEquals(null, viewModel.uiState.value.errorMessage)
            collectJob.cancel()
        }

    @Test
    fun messageForward_submitsToSelectedTargetsAndKeepsSelectionOnFailure() =
        runTest {
            val viewModel =
                MessageForwardViewModel(
                    chatRepository = InMemoryChatRepository(),
                    sourceRoomId = "room-general",
                    messageId = "seed-1",
                    messagePreview = "原生 Android 迁移基座已就绪",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            viewModel.toggleTarget("room-general")

            viewModel.submit()
            advanceUntilIdle()

            assertEquals(1, viewModel.uiState.value.forwardedCount)
            assertEquals(null, viewModel.uiState.value.errorMessage)
            collectJob.cancel()
        }

    @Test
    fun messageForward_failureKeepsSelectionAndShowsError() =
        runTest {
            val viewModel =
                MessageForwardViewModel(
                    chatRepository = FailingChatRepository(),
                    sourceRoomId = "room-general",
                    messageId = "seed-1",
                    messagePreview = "失败消息",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            viewModel.toggleTarget("room-target")

            viewModel.submit()
            advanceUntilIdle()

            assertEquals(setOf("room-target"), viewModel.uiState.value.selectedRoomIds)
            assertEquals(0, viewModel.uiState.value.forwardedCount)
            assertEquals("转发失败", viewModel.uiState.value.errorMessage)
            assertEquals(false, viewModel.uiState.value.isSubmitting)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_sendsDraftAndClearsInput() =
        runTest {
            val repository = InMemoryChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            val seed = viewModel.uiState.value.messages.single()
            viewModel.quoteMessage(seed)
            viewModel.onDraftChange("hello")
            viewModel.sendDraft()
            advanceUntilIdle()

            assertEquals("", viewModel.uiState.value.draft)
            assertEquals(null, viewModel.uiState.value.quotedMessage)
            val sent = viewModel.uiState.value.messages.last()
            assertEquals("hello", sent.text)
            assertEquals(seed.id, sent.quotedMessage?.id)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_sendUsesLatestComposerTextAndAdvancesDraftInputRevision() = runTest {
        val repository = InMemoryChatRepository()
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
        val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        advanceUntilIdle()

        viewModel.onDraftChange("stale")
        val editedRevision = viewModel.uiState.value.draftInputRevision
        viewModel.composerState.setTextAndPlaceCursorAtEnd("latest")
        viewModel.sendDraft()
        val clearedRevision = viewModel.uiState.value.draftInputRevision
        advanceUntilIdle()

        assertTrue(clearedRevision > editedRevision)
        assertEquals("latest", viewModel.uiState.value.messages.last().text)
        assertEquals("", viewModel.uiState.value.draft)

        viewModel.onDraftChange("next")
        assertTrue(viewModel.uiState.value.draftInputRevision > clearedRevision)
        assertEquals("next", viewModel.uiState.value.draft)
        collectJob.cancel()
    }

    @Test
    fun chatDetail_latestComposerTextRestoresWithQuoteAfterSendFailure() = runTest {
        val base = InMemoryChatRepository()
        var sentText: String? = null
        var sentQuoteId: String? = null
        val repository = object : ChatRepository by base {
            override suspend fun sendText(
                roomId: String,
                senderId: String,
                senderName: String,
                text: String,
                quotedMessageId: String?,
            ): ChatMessage {
                sentText = text
                sentQuoteId = quotedMessageId
                throw com.redcode.im.androidapp.data.chat.MessageSendFailure("failed-latest", java.io.IOException("offline"))
            }
        }
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
        val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        advanceUntilIdle()
        val quote = viewModel.uiState.value.messages.single()

        viewModel.onDraftChange("stale")
        viewModel.quoteMessage(quote)
        viewModel.composerState.setTextAndPlaceCursorAtEnd("latest")
        viewModel.sendDraft()
        advanceUntilIdle()

        assertEquals("latest", sentText)
        assertEquals(quote.id, sentQuoteId)
        assertEquals("latest", viewModel.uiState.value.draft)
        assertEquals(quote.id, viewModel.uiState.value.quotedMessage?.id)
        assertEquals("offline", viewModel.uiState.value.errorMessage)
        collectJob.cancel()
    }

    @Test
    fun chatDetail_sendReadsComposerStateBeforeObserversRun() = runTest {
        val repository = BlockingTextSendChatRepository()
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
        viewModel.composerState.setTextAndPlaceCursorAtEnd("first")
        viewModel.composerState.setTextAndPlaceCursorAtEnd("latest")

        assertTrue(viewModel.sendDraft())
        assertEquals("", viewModel.composerState.text.toString())
        runCurrent()
        assertEquals(listOf("latest"), repository.sentTexts)
        repository.firstSendGate.complete(Unit)
        advanceUntilIdle()
        viewModel.close()
    }

    @Test
    fun chatDetail_failedSendDoesNotRestoreAfterUnobservedEditAndRevert() = runTest {
        val gate = CompletableDeferred<Unit>()
        val repository = object : ChatRepository by InMemoryChatRepository() {
            override suspend fun sendText(roomId: String, senderId: String, senderName: String, text: String, quotedMessageId: String?): ChatMessage {
                gate.await()
                throw com.redcode.im.androidapp.data.chat.MessageSendFailure("failed", java.io.IOException("offline"))
            }
        }
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
        viewModel.onDraftChange("first")
        viewModel.sendDraft()
        runCurrent()
        viewModel.composerState.setTextAndPlaceCursorAtEnd("next")
        viewModel.composerState.setTextAndPlaceCursorAtEnd("")
        gate.complete(Unit)
        advanceUntilIdle()
        assertEquals("", viewModel.composerState.text.toString())
        viewModel.close()
    }

    @Test
    fun chatDetail_uploadLockBlocksTextSendAndPreservesUnobservedRevertedEdit() = runTest {
        val repository = ProgressUploadChatRepository()
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
        viewModel.composerState.setTextAndPlaceCursorAtEnd("caption")
        viewModel.uploadAndSendAttachment(
            AttachmentUploadPayload(bytes = "file".encodeToByteArray(), fileName = "report.pdf", mime = "application/pdf"),
            MessagePartType.File,
        )
        assertEquals(false, viewModel.sendDraft())
        viewModel.onAttachmentPickerCancelled()
        assertEquals(false, viewModel.sendDraft())
        runCurrent()
        viewModel.composerState.setTextAndPlaceCursorAtEnd("temporary")
        viewModel.composerState.setTextAndPlaceCursorAtEnd("caption")
        repository.gate.complete(Unit)
        advanceUntilIdle()
        assertEquals("caption", viewModel.composerState.text.toString())
        viewModel.close()
    }

    @Test
    fun chatDetail_cursorMovementDuringUploadConservativelyKeepsDraft() = runTest {
        val repository = ProgressUploadChatRepository()
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
        viewModel.onDraftChange("caption")
        viewModel.uploadAndSendAttachment(
            AttachmentUploadPayload(bytes = "file".encodeToByteArray(), fileName = "report.pdf", mime = "application/pdf"),
            MessagePartType.File,
        )
        runCurrent()
        viewModel.composerState.edit { selection = TextRange(0) }
        repository.gate.complete(Unit)
        advanceUntilIdle()
        assertEquals("caption", viewModel.composerState.text.toString())
        viewModel.close()
    }

    @Test
    fun chatDetail_stickerLocksTextSendBeforeCoroutineStarts() = runTest {
        val repository = ProgressUploadChatRepository()
        val emojiRepository = FakeEmojiRepository(
            uploadPayload = AttachmentUploadPayload(bytes = "gif".encodeToByteArray(), fileName = "sticker.gif", mime = "image/gif"),
        )
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me", emojiRepository = emojiRepository)
        viewModel.composerState.setTextAndPlaceCursorAtEnd("caption")
        viewModel.sendSticker(StickerItem(id = "sticker", label = "sticker", imageObjectKey = "sticker.gif"))
        assertEquals(false, viewModel.sendDraft())
        assertEquals("caption", viewModel.composerState.text.toString())
        runCurrent()
        repository.gate.complete(Unit)
        advanceUntilIdle()
        assertEquals("", viewModel.composerState.text.toString())
        viewModel.close()
    }

    @Test
    fun chatDetail_sendWhileImeComposingCommitsCompositionAndSendsFullText() = runTest {
        val repository = BlockingTextSendChatRepository()
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
        viewModel.composerState.setTextAndPlaceCursorAtEnd("nihao")
        setTestComposition(viewModel.composerState, true)
        assertEquals(TextRange(0, 5), viewModel.composerState.composition)

        assertTrue(viewModel.sendDraft())

        assertEquals(null, viewModel.composerState.composition)
        assertEquals("", viewModel.composerState.text.toString())
        runCurrent()
        assertEquals(listOf("nihao"), repository.sentTexts)
        repository.firstSendGate.complete(Unit)
        advanceUntilIdle()
        viewModel.close()
    }

    @Test
    fun chatDetail_sendWhileComposingStillRejectedWhenClosedOrBusy() = runTest {
        val repository = BlockingTextSendChatRepository()
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
        viewModel.composerState.setTextAndPlaceCursorAtEnd("abc")
        setTestComposition(viewModel.composerState, true)
        viewModel.close()
        assertEquals(false, viewModel.sendDraft())
        advanceUntilIdle()
        assertTrue(repository.sentTexts.isEmpty())
    }

    @Test
    fun chatDetail_composerSendGuardRejectsCompositionAndBusyStates() {
        assertTrue(composerSendAllowed(composition = null, attachmentBusy = false, closed = false))
        assertEquals(false, composerSendAllowed(composition = TextRange(0, 2), attachmentBusy = false, closed = false))
        assertEquals(false, composerSendAllowed(composition = null, attachmentBusy = true, closed = false))
        assertEquals(false, composerSendAllowed(composition = null, attachmentBusy = false, closed = true))
    }

    @Test
    fun chatDetail_pastedImagePreparationBlocksStickerAndTextUntilHandoff() = runTest {
        val repository = ProgressUploadChatRepository()
        val emojiRepository = FakeEmojiRepository(
            uploadPayload = AttachmentUploadPayload(bytes = "gif".encodeToByteArray(), fileName = "sticker.gif", mime = "image/gif"),
        )
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me", emojiRepository = emojiRepository)
        viewModel.onDraftChange("caption")
        val snapshot = checkNotNull(viewModel.beginPastedImagePreparation())
        assertEquals(null, viewModel.beginPastedImagePreparation())
        viewModel.sendSticker(StickerItem(id = "sticker", label = "sticker", imageObjectKey = "sticker.gif"))
        assertEquals(false, viewModel.sendDraft())
        runCurrent()
        assertTrue(emojiRepository.preparedStickers.isEmpty())
        assertEquals("caption", viewModel.composerState.text.toString())

        viewModel.endPastedImagePreparation()
        viewModel.uploadAndSendAttachment(
            AttachmentUploadPayload(bytes = "image".encodeToByteArray(), fileName = "image.png", mime = "image/png"),
            MessagePartType.Image,
            snapshot = snapshot,
        )
        viewModel.sendSticker(StickerItem(id = "sticker", label = "sticker", imageObjectKey = "sticker.gif"))
        assertEquals(false, viewModel.sendDraft())
        runCurrent()
        assertTrue(emojiRepository.preparedStickers.isEmpty())
        repository.gate.complete(Unit)
        advanceUntilIdle()
        assertEquals("", viewModel.composerState.text.toString())
        assertTrue(viewModel.canSendComposer)
        viewModel.close()
    }

    @Test
    fun chatDetail_cancelledPastedImagePreparationReleasesSendLock() = runTest {
        val viewModel = ChatDetailViewModel(InMemoryChatRepository(), "room-general", "user-me", "Me")
        viewModel.onDraftChange("caption")
        checkNotNull(viewModel.beginPastedImagePreparation())
        assertEquals(false, viewModel.canSendComposer)
        viewModel.endPastedImagePreparation()
        assertTrue(viewModel.canSendComposer)
        assertEquals("caption", viewModel.composerState.text.toString())
        viewModel.close()
    }

    @Test
    fun chatDetail_retryDoesNotClearUnobservedComposerEditAndRevert() = runTest {
        val gate = CompletableDeferred<Unit>()
        val repository = object : ChatRepository by InMemoryChatRepository() {
            override suspend fun sendText(roomId: String, senderId: String, senderName: String, text: String, quotedMessageId: String?): ChatMessage {
                throw com.redcode.im.androidapp.data.chat.MessageSendFailure("failed", java.io.IOException("offline"))
            }

            override suspend fun resendMessage(messageId: String): ChatMessage? {
                gate.await()
                return ChatMessage("sent", "room-general", "user-me", "Me", "first", MessageStatus.Sent, java.time.Instant.EPOCH)
            }
        }
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
        viewModel.onDraftChange("first")
        viewModel.sendDraft()
        advanceUntilIdle()
        assertEquals("first", viewModel.composerState.text.toString())
        viewModel.resendMessage("failed")
        runCurrent()
        viewModel.composerState.setTextAndPlaceCursorAtEnd("other")
        viewModel.composerState.setTextAndPlaceCursorAtEnd("first")
        gate.complete(Unit)
        advanceUntilIdle()
        assertEquals("first", viewModel.composerState.text.toString())
        viewModel.close()
    }

    @Test
    fun chatDetail_retryClearsOnlyRecoveredDraftAndOriginalError() = runTest {
        for (change in listOf("none", "draft", "quote", "new-failure", "error", "other-message", "null-result")) {
            val base = InMemoryChatRepository()
            val gate = CompletableDeferred<Unit>()
            val repository = object : ChatRepository by base {
                override suspend fun sendText(roomId: String, senderId: String, senderName: String, text: String, quotedMessageId: String?): ChatMessage {
                    throw com.redcode.im.androidapp.data.chat.MessageSendFailure("failed-1", java.io.IOException("same error"))
                }
                override suspend fun resendMessage(messageId: String): ChatMessage? {
                    gate.await()
                    return if (change == "null-result") null else base.messages("room-general").first().single()
                }
            }
            val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            viewModel.onDraftChange("recovered")
            viewModel.sendDraft()
            advanceUntilIdle()
            assertEquals("recovered", viewModel.uiState.value.draft)
            viewModel.resendMessage(if (change == "other-message") "failed-2" else "failed-1")
            runCurrent()
            if (change == "draft") viewModel.onDraftChange("new draft")
            if (change == "quote") viewModel.quoteMessage(viewModel.uiState.value.messages.single())
            if (change == "new-failure") {
                viewModel.onDraftChange("new failed draft")
                viewModel.sendDraft()
                runCurrent()
            }
            if (change == "error") viewModel.showError("same error")
            gate.complete(Unit)
            advanceUntilIdle()
            assertEquals(when (change) { "draft" -> "new draft"; "new-failure" -> "new failed draft"; "quote", "other-message", "null-result" -> "recovered"; else -> "" }, viewModel.uiState.value.draft)
            assertEquals(if (change in listOf("new-failure", "error", "other-message", "null-result")) "same error" else null, viewModel.uiState.value.errorMessage)
            if (change == "quote") assertTrue(viewModel.uiState.value.quotedMessage != null)
            collectJob.cancel()
        }
    }

    @Test
    fun chatDetail_serializesRapidDraftSendsWithoutConcatenatingText() =
        runTest {
            val repository = BlockingTextSendChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.onDraftChange("rapidA")
            viewModel.sendDraft()
            runCurrent()
            assertEquals(listOf("rapidA"), repository.sentTexts)

            viewModel.onDraftChange("rapidB")
            viewModel.sendDraft()
            runCurrent()
            assertEquals(listOf("rapidA"), repository.sentTexts)
            assertEquals("", viewModel.uiState.value.draft)

            repository.firstSendGate.complete(Unit)
            runCurrent()
            assertEquals(listOf("rapidA", "rapidB"), repository.sentTexts)

            repository.secondSendGate.complete(Unit)
            advanceUntilIdle()
            assertEquals("", viewModel.uiState.value.draft)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_completedSendDoesNotClearDraftTypedWhileRequestIsInFlight() =
        runTest {
            val repository = BlockingTextSendChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.onDraftChange("first")
            viewModel.sendDraft()
            runCurrent()
            viewModel.onDraftChange("next draft")

            repository.firstSendGate.complete(Unit)
            advanceUntilIdle()

            assertEquals("next draft", viewModel.uiState.value.draft)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_editMessageUpdatesTextAndClearsEditor() =
        runTest {
            val repository = EditableChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-edit",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            val message = viewModel.uiState.value.messages.single()

            viewModel.startEditMessage(message)
            assertEquals(message.id, viewModel.uiState.value.editingMessageId)
            assertEquals("原始消息", viewModel.uiState.value.editDraft)

            viewModel.onEditDraftChange("修改后的消息")
            viewModel.saveMessageEdit()
            advanceUntilIdle()

            assertEquals(null, viewModel.uiState.value.editingMessageId)
            assertEquals("", viewModel.uiState.value.editDraft)
            assertEquals("修改后的消息", viewModel.uiState.value.messages.single().text)
            assertEquals(true, viewModel.uiState.value.messages.single().isEdited)
            assertEquals(null, viewModel.uiState.value.errorMessage)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_editFailureKeepsEditorDraftAndShowsError() =
        runTest {
            val repository = FailingEditChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-edit",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            val message = viewModel.uiState.value.messages.single()

            viewModel.startEditMessage(message)
            viewModel.onEditDraftChange("失败内容")
            viewModel.saveMessageEdit()
            advanceUntilIdle()

            assertEquals(message.id, viewModel.uiState.value.editingMessageId)
            assertEquals("失败内容", viewModel.uiState.value.editDraft)
            assertEquals("编辑失败", viewModel.uiState.value.errorMessage)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_uploadsAttachmentAndClearsInput() =
        runTest {
            val repository = InMemoryChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.onDraftChange("caption")
            viewModel.uploadAndSendAttachment(
                file =
                    AttachmentUploadPayload(
                        bytes = "file".encodeToByteArray(),
                        fileName = "report.pdf",
                        mime = "application/pdf",
                    ),
                type = MessagePartType.File,
            )
            advanceUntilIdle()

            val sent = viewModel.uiState.value.messages.last()
            assertEquals("", viewModel.uiState.value.draft)
            assertEquals(false, viewModel.uiState.value.isUploadingAttachment)
            assertEquals("caption", sent.text)
            assertEquals("report.pdf", sent.parts.single { it.type == MessagePartType.File }.attachment?.displayName)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_attachmentCompletionPreservesNewDraftAndQuote() = runTest {
        for (change in listOf("none", "draft", "reverted", "quote", "different-text")) {
            val repository = ProgressUploadChatRepository()
            val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            val originalQuote = ChatMessage("original", "room-general", "other", "Other", "original", MessageStatus.Sent, java.time.Instant.EPOCH)
            val nextQuote = originalQuote.copy(id = "next")
            viewModel.onDraftChange("caption")
            viewModel.quoteMessage(originalQuote)
            viewModel.uploadAndSendAttachment(
                file = AttachmentUploadPayload(bytes = "file".encodeToByteArray(), fileName = "report.pdf", mime = "application/pdf"),
                type = MessagePartType.File,
                text = if (change == "different-text") "different" else "caption",
            )
            runCurrent()
            viewModel.showError("附件提示")
            assertEquals(true, viewModel.uiState.value.isUploadingAttachment)
            when (change) {
                "draft" -> viewModel.onDraftChange("next draft")
                "reverted" -> {
                    viewModel.onDraftChange("temporary")
                    viewModel.onDraftChange("caption")
                }
                "quote" -> viewModel.quoteMessage(nextQuote)
            }
            repository.gate.complete(Unit)
            advanceUntilIdle()

            assertEquals(if (change == "none") "" else if (change == "draft") "next draft" else "caption", viewModel.uiState.value.draft)
            assertEquals(if (change == "none") null else if (change == "quote") "next" else "original", viewModel.uiState.value.quotedMessage?.id)
            assertEquals(false, viewModel.uiState.value.isUploadingAttachment)
            collectJob.cancel()
        }
    }

    @Test
    fun chatDetail_pastedAttachmentRequiresPolicyAndRejectsConcurrentSend() = runTest {
        val file = AttachmentUploadPayload(bytes = "image".encodeToByteArray(), fileName = "image.png", mime = "image/png")
        val missingPolicy = ChatDetailViewModel(InMemoryChatRepository(), "room-general", "user-me", "Me")
        var rejected = 0
        var accepted = 0
        missingPolicy.uploadAndSendAttachment(file, MessagePartType.Image, requirePolicy = true, onAccepted = { accepted++ }, onNotAccepted = { rejected++ })
        advanceUntilIdle()
        assertEquals(0, accepted)
        assertEquals(1, rejected)
        assertEquals(false, missingPolicy.uiState.value.isUploadingAttachment)

        val repository = ProgressUploadChatRepository()
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me", uploadPolicyRepository = InMemoryUploadPolicyRepository())
        val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        viewModel.uploadAndSendAttachment(file, MessagePartType.Image, requirePolicy = true, onAccepted = { accepted++ }, onNotAccepted = { rejected++ })
        viewModel.uploadAndSendAttachment(file, MessagePartType.Image, requirePolicy = true, onAccepted = { accepted++ }, onNotAccepted = { rejected++ })
        runCurrent()
        assertEquals(1, accepted)
        assertEquals(2, rejected)
        viewModel.showError("粘贴失败")
        assertEquals(true, viewModel.uiState.value.isUploadingAttachment)
        viewModel.uploadAndSendAttachment(file, MessagePartType.Image, requirePolicy = true, onAccepted = { accepted++ }, onNotAccepted = { rejected++ })
        assertEquals(3, rejected)
        repository.gate.complete(Unit)
        advanceUntilIdle()
        assertEquals(false, viewModel.uiState.value.isUploadingAttachment)
        collectJob.cancel()
    }

    @Test
    fun chatDetail_attachmentWaitsForCompositionAndCapturesCommittedDraft() = runTest {
        val repository = ProgressUploadChatRepository()
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
        val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        val quote = ChatMessage("quote", "room-general", "other", "Other", "quoted", MessageStatus.Sent, java.time.Instant.EPOCH)
        viewModel.composerState.setTextAndPlaceCursorAtEnd("typing")
        setTestComposition(viewModel.composerState, true)
        assertEquals(TextRange(0, 6), viewModel.composerState.composition)
        var accepted = 0
        var rejected = 0
        viewModel.uploadAndSendAttachment(
            AttachmentUploadPayload(bytes = "file".encodeToByteArray(), fileName = "report.pdf", mime = "application/pdf"),
            MessagePartType.File,
            onAccepted = { accepted++ },
            onNotAccepted = { rejected++ },
        )
        assertEquals(true, viewModel.isAttachmentUploading)
        assertEquals(false, viewModel.sendDraft())
        runCurrent()
        assertEquals(0, accepted)
        viewModel.quoteMessage(quote)
        setTestComposition(viewModel.composerState, false, "committed")
        Snapshot.sendApplyNotifications()
        runCurrent()
        assertEquals(1, accepted)
        assertEquals(0, rejected)
        assertEquals("committed", viewModel.uiState.value.messages.single().text)
        assertEquals("quote", repository.quotedMessageId)
        repository.gate.complete(Unit)
        advanceUntilIdle()
        assertEquals("", viewModel.composerState.text.toString())
        assertEquals(null, viewModel.uiState.value.quotedMessage)
        assertEquals(false, viewModel.isAttachmentUploading)
        collectJob.cancel()
        viewModel.close()
    }

    @Test
    fun chatDetail_attachmentWaitPreservesExplicitTextAndQuote() = runTest {
        for (explicitText in listOf(null, "explicit")) {
            val base = InMemoryChatRepository()
            var sentText: String? = "unset"
            var sentQuote: String? = null
            val repository = object : ChatRepository by base {
                override suspend fun uploadAndSendAttachmentWithAcceptance(
                    roomId: String,
                    senderId: String,
                    senderName: String,
                    file: AttachmentUploadPayload,
                    type: MessagePartType,
                    text: String?,
                    quotedMessageId: String?,
                    onProgress: (String, Float) -> Unit,
                    onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
                ): ChatMessage {
                    sentText = text
                    sentQuote = quotedMessageId
                    return base.uploadAndSendAttachment(roomId, senderId, senderName, file, type, text, quotedMessageId, onProgress)
                }
            }
            val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
            viewModel.composerState.setTextAndPlaceCursorAtEnd("typing")
            setTestComposition(viewModel.composerState, true)
            viewModel.uploadAndSendAttachment(
                AttachmentUploadPayload(bytes = "audio".encodeToByteArray(), fileName = "voice.m4a", mime = "audio/mp4"),
                MessagePartType.Audio,
                text = explicitText,
            )
            viewModel.quoteMessage(ChatMessage("quote", "room-general", "other", "Other", "quoted", MessageStatus.Sent, java.time.Instant.EPOCH))
            setTestComposition(viewModel.composerState, false, "committed")
            Snapshot.sendApplyNotifications()
            advanceUntilIdle()
            assertEquals(explicitText, sentText)
            assertEquals("quote", sentQuote)
            assertEquals("committed", viewModel.composerState.text.toString())
            viewModel.close()
        }
    }

    @Test
    fun chatDetail_attachmentCompositionTimeoutAndCloseReleaseLock() = runTest {
        for (close in listOf(false, true)) {
            val viewModel = ChatDetailViewModel(InMemoryChatRepository(), "room-general", "user-me", "Me")
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            viewModel.composerState.setTextAndPlaceCursorAtEnd("typing")
            setTestComposition(viewModel.composerState, true)
            var accepted = 0
            var rejected = 0
            viewModel.uploadAndSendAttachment(
                AttachmentUploadPayload(bytes = "file".encodeToByteArray(), fileName = "report.pdf", mime = "application/pdf"),
                MessagePartType.File,
                onAccepted = { accepted++ },
                onNotAccepted = { rejected++ },
            )
            runCurrent()
            if (close) viewModel.close() else advanceTimeBy(30_001)
            runCurrent()
            assertEquals(0, accepted)
            assertEquals(1, rejected)
            assertEquals(false, viewModel.isAttachmentUploading)
            assertEquals("typing", viewModel.composerState.text.toString())
            if (!close) assertEquals("输入尚未完成，附件未发送，请重试", viewModel.uiState.value.errorMessage)
            collectJob.cancel()
            viewModel.close()
        }
    }

    // Compose foundation 的 internal 成员按模块名改写：1.8 为 `$foundation_release`，1.12 起为 `$foundation`。
    private fun Class<*>.foundationInternalMethod(name: String) =
        methods.single { it.name == "$name\$foundation_release" || it.name == "$name\$foundation" }

    private fun setTestComposition(state: TextFieldState, composing: Boolean, text: String? = null) {
        val editMethod = state.javaClass.foundationInternalMethod("editAsUser")
        val undoBehavior = requireNotNull(editMethod.parameterTypes[2].enumConstants).first()
        val edit: (TextFieldBuffer) -> Unit = { buffer ->
            if (text != null) buffer.replace(0, buffer.length, text)
            if (composing) {
                buffer.javaClass.foundationInternalMethod("setComposition")
                    .invoke(buffer, 0, buffer.length, emptyList<Any>())
            } else {
                buffer.javaClass.foundationInternalMethod("commitComposition").invoke(buffer)
            }
        }
        editMethod.invoke(state, null, false, undoBehavior, edit)
    }

    @Test
    fun chatDetail_pastedAttachmentUsesConfirmationSnapshotAfterPreparation() = runTest {
        val base = InMemoryChatRepository()
        var sentText: String? = null
        var sentQuote: String? = null
        val repository = object : ChatRepository by base {
            override suspend fun uploadAndSendAttachmentWithAcceptance(
                roomId: String,
                senderId: String,
                senderName: String,
                file: AttachmentUploadPayload,
                type: MessagePartType,
                text: String?,
                quotedMessageId: String?,
                onProgress: (String, Float) -> Unit,
                onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
            ): ChatMessage {
                sentText = text
                sentQuote = quotedMessageId
                return base.uploadAndSendAttachment(roomId, senderId, senderName, file, type, text, quotedMessageId, onProgress)
            }
        }
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me", uploadPolicyRepository = InMemoryUploadPolicyRepository())
        val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        advanceUntilIdle()
        val originalQuote = viewModel.uiState.value.messages.single()
        viewModel.onDraftChange("original")
        viewModel.quoteMessage(originalQuote)
        val snapshot = viewModel.attachmentSendDraftSnapshot()
        viewModel.onDraftChange("next")
        viewModel.clearQuote()
        viewModel.uploadAndSendAttachment(
            AttachmentUploadPayload(bytes = "image".encodeToByteArray(), fileName = "image.png", mime = "image/png"),
            MessagePartType.Image,
            snapshot = snapshot,
            requirePolicy = true,
        )
        advanceUntilIdle()
        assertEquals("original", sentText)
        assertEquals(originalQuote.id, sentQuote)
        assertEquals("next", viewModel.uiState.value.draft)
        assertEquals(null, viewModel.uiState.value.quotedMessage)
        collectJob.cancel()
    }

    @Test
    fun chatDetail_pastedAttachmentHandoffFollowsRepositoryOwnership() = runTest {
        for (outcome in listOf("before", "after", "success", "cancel-before", "cancel-after")) {
            val base = InMemoryChatRepository()
            val gate = CompletableDeferred<Unit>()
            val repository = object : ChatRepository by base {
                override suspend fun uploadAndSendAttachmentWithAcceptance(
                    roomId: String,
                    senderId: String,
                    senderName: String,
                    file: AttachmentUploadPayload,
                    type: MessagePartType,
                    text: String?,
                    quotedMessageId: String?,
                    onProgress: (String, Float) -> Unit,
                    onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
                ): ChatMessage {
                    onProgress("pending", 0.4f)
                    if (outcome == "after" || outcome == "cancel-after") {
                        onPendingAcceptance(PendingAcceptanceResult.Accepted("pending"))
                        onPendingAcceptance(PendingAcceptanceResult.Accepted("pending"))
                    }
                    gate.await()
                    if (outcome == "before" || outcome == "after") error("上传失败")
                    return base.uploadAndSendAttachment(roomId, senderId, senderName, file, type, text, quotedMessageId, onProgress)
                }
            }
            val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            viewModel.onDraftChange("caption")
            val snapshot = viewModel.attachmentSendDraftSnapshot()
            var accepted = 0
            var rejected = 0
            viewModel.uploadAndSendAttachment(
                AttachmentUploadPayload(bytes = "image".encodeToByteArray(), fileName = "image.png", mime = "image/png"),
                MessagePartType.Image,
                snapshot = snapshot,
                onAccepted = { accepted++ },
                onNotAccepted = { rejected++ },
            )
            runCurrent()
            assertEquals(if (outcome == "after" || outcome == "cancel-after") 1 else 0, accepted)
            assertEquals(0, rejected)
            if (outcome.startsWith("cancel")) viewModel.close() else gate.complete(Unit)
            advanceUntilIdle()
            assertEquals(if (outcome == "before" || outcome == "cancel-before") 0 else 1, accepted)
            assertEquals(if (outcome == "before" || outcome == "cancel-before") 1 else 0, rejected)
            assertEquals(false, viewModel.isAttachmentUploading)
            if (outcome == "before" || outcome == "after") assertEquals("上传失败", viewModel.uiState.value.errorMessage)
            collectJob.cancel()
            viewModel.close()
        }
    }

    @Test
    fun chatDetail_unknownAttachmentRetainsFileAndBlocksSessionRetries() = runTest {
        for (outcome in listOf("callback", "exception", "cancel")) {
            val localFile = File.createTempFile("redcode-unknown-", ".png")
            try {
                val base = InMemoryChatRepository()
                val gate = CompletableDeferred<Unit>()
                var uploads = 0
                var retries = 0
                val writeFailure = IllegalStateException("write failed")
                val verificationFailure = IllegalStateException("verification failed")
                val repository = object : ChatRepository by base {
                    override suspend fun uploadAndSendAttachmentWithAcceptance(
                        roomId: String,
                        senderId: String,
                        senderName: String,
                        file: AttachmentUploadPayload,
                        type: MessagePartType,
                        text: String?,
                        quotedMessageId: String?,
                        onProgress: (String, Float) -> Unit,
                        onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
                    ): ChatMessage {
                        uploads++
                        if (outcome != "exception") {
                            onPendingAcceptance(PendingAcceptanceResult.Unknown("local-unknown", writeFailure, verificationFailure))
                        }
                        if (outcome == "cancel") gate.await()
                        throw PendingAttachmentAcceptanceUnknownException("local-unknown", writeFailure, verificationFailure)
                    }

                    override suspend fun resendMessage(messageId: String): ChatMessage? {
                        retries++
                        return null
                    }
                }
                val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
                val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
                viewModel.onDraftChange("caption")
                var accepted = 0
                var rejected = 0
                var unknown = 0
                val file = AttachmentUploadPayload(bytes = "image".encodeToByteArray(), fileName = "image.png", mime = "image/png", localPath = localFile.absolutePath)
                viewModel.uploadAndSendAttachment(
                    file, MessagePartType.Image, snapshot = viewModel.attachmentSendDraftSnapshot(),
                    onAccepted = { accepted++ },
                    onNotAccepted = { rejected++; localFile.delete() },
                    onUnknown = { unknown++ },
                )
                runCurrent()
                assertEquals("local-unknown", viewModel.uiState.value.uncertainAttachmentId)
                assertTrue(localFile.exists())
                assertEquals(0, accepted)
                assertEquals(0, rejected)
                assertEquals(1, unknown)
                assertEquals(false, viewModel.sendDraft())
                viewModel.resendMessage("local-unknown")
                viewModel.uploadAndSendAttachment(file, MessagePartType.Image)
                runCurrent()
                assertEquals(1, uploads)
                assertEquals(0, retries)
                assertEquals("caption", viewModel.composerState.text.toString())
                assertEquals("附件状态无法确认，请勿重试", viewModel.uiState.value.errorMessage)
                if (outcome == "cancel") viewModel.close()
                advanceUntilIdle()
                assertEquals(0, rejected)
                assertTrue(localFile.exists())
                collectJob.cancel()
                viewModel.close()
            } finally {
                localFile.delete()
            }
        }
    }

    @Test
    fun chatDetail_reconcilesUnknownOnlyAfterConfirmedResult() = runTest {
        for (result in PendingAttachmentReconciliation.entries) {
            val base = InMemoryChatRepository()
            val gate = CompletableDeferred<Unit>()
            var reconciliationCalls = 0
            var uploads = 0
            val writeFailure = IllegalStateException("write failed")
            val verificationFailure = IllegalStateException("verification failed")
            val repository = object : ChatRepository by base {
                override suspend fun uploadAndSendAttachmentWithAcceptance(
                    roomId: String, senderId: String, senderName: String, file: AttachmentUploadPayload,
                    type: MessagePartType, text: String?, quotedMessageId: String?,
                    onProgress: (String, Float) -> Unit, onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
                ): ChatMessage {
                    uploads++
                    onPendingAcceptance(PendingAcceptanceResult.Unknown("local-unknown", writeFailure, verificationFailure))
                    throw PendingAttachmentAcceptanceUnknownException("local-unknown", writeFailure, verificationFailure)
                }

                override suspend fun reconcilePendingAttachment(roomId: String, senderId: String, messageId: String): PendingAttachmentReconciliation {
                    reconciliationCalls++
                    assertEquals("room-general", roomId)
                    assertEquals("user-me", senderId)
                    assertEquals("local-unknown", messageId)
                    if (reconciliationCalls == 1) error("verification failed again")
                    gate.await()
                    return result
                }
            }
            val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            var accepted = 0
            var rejected = 0
            viewModel.onDraftChange("caption")
            viewModel.uploadAndSendAttachment(
                AttachmentUploadPayload(bytes = "image".encodeToByteArray(), fileName = "image.png", mime = "image/png"),
                MessagePartType.Image, onAccepted = { accepted++ }, onNotAccepted = { rejected++ },
            )
            runCurrent()
            viewModel.reconcileUncertainAttachment()
            runCurrent()
            assertEquals("local-unknown", viewModel.uiState.value.uncertainAttachmentId)
            assertEquals(0, accepted + rejected)
            viewModel.reconcileUncertainAttachment()
            viewModel.reconcileUncertainAttachment()
            runCurrent()
            assertEquals(2, reconciliationCalls)
            assertEquals(true, viewModel.uiState.value.isReconcilingAttachment)
            assertEquals(false, viewModel.sendDraft())
            gate.complete(Unit)
            runCurrent()
            assertEquals(null, viewModel.uiState.value.uncertainAttachmentId)
            assertEquals(false, viewModel.uiState.value.isReconcilingAttachment)
            assertEquals(if (result == PendingAttachmentReconciliation.Accepted) 1 else 0, accepted)
            assertEquals(if (result == PendingAttachmentReconciliation.NotAccepted) 1 else 0, rejected)
            assertEquals("caption", viewModel.composerState.text.toString())
            assertEquals(1, uploads)
            viewModel.reconcileUncertainAttachment()
            runCurrent()
            assertEquals(2, reconciliationCalls)
            collectJob.cancel()
            viewModel.close()
        }
    }

    @Test
    fun chatDetail_closingDuringUnknownReconciliationDoesNotReleaseAttachment() = runTest {
        val gate = CompletableDeferred<Unit>()
        val writeFailure = IllegalStateException("write failed")
        val verificationFailure = IllegalStateException("verification failed")
        val repository = object : ChatRepository by InMemoryChatRepository() {
            override suspend fun uploadAndSendAttachmentWithAcceptance(
                roomId: String, senderId: String, senderName: String, file: AttachmentUploadPayload,
                type: MessagePartType, text: String?, quotedMessageId: String?,
                onProgress: (String, Float) -> Unit, onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
            ): ChatMessage {
                onPendingAcceptance(PendingAcceptanceResult.Unknown("local-unknown", writeFailure, verificationFailure))
                throw PendingAttachmentAcceptanceUnknownException("local-unknown", writeFailure, verificationFailure)
            }

            override suspend fun reconcilePendingAttachment(roomId: String, senderId: String, messageId: String): PendingAttachmentReconciliation {
                gate.await()
                return PendingAttachmentReconciliation.NotAccepted
            }
        }
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
        var callbacks = 0
        viewModel.uploadAndSendAttachment(
            AttachmentUploadPayload(bytes = "image".encodeToByteArray(), fileName = "image.png", mime = "image/png"),
            MessagePartType.Image, onAccepted = { callbacks++ }, onNotAccepted = { callbacks++ },
        )
        runCurrent()
        viewModel.reconcileUncertainAttachment()
        runCurrent()
        viewModel.close()
        gate.complete(Unit)
        runCurrent()
        assertEquals(0, callbacks)
    }

    @Test
    fun chatDetail_definiteNotAcceptedAllowsCleanupAndRetry() = runTest {
        val base = InMemoryChatRepository()
        val repository = object : ChatRepository by base {
            override suspend fun uploadAndSendAttachmentWithAcceptance(
                roomId: String,
                senderId: String,
                senderName: String,
                file: AttachmentUploadPayload,
                type: MessagePartType,
                text: String?,
                quotedMessageId: String?,
                onProgress: (String, Float) -> Unit,
                onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
            ): ChatMessage {
                val error = IllegalStateException("write failed")
                onPendingAcceptance(PendingAcceptanceResult.NotAccepted("local-not-accepted", error))
                throw error
            }
        }
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
        var rejected = 0
        viewModel.uploadAndSendAttachment(
            AttachmentUploadPayload(bytes = "image".encodeToByteArray(), fileName = "image.png", mime = "image/png"),
            MessagePartType.Image,
            onNotAccepted = { rejected++ },
        )
        advanceUntilIdle()
        assertEquals(1, rejected)
        assertEquals(false, viewModel.isAttachmentUploading)
        viewModel.close()
    }

    @Test
    fun chatDetail_closingDuringPastedAttachmentPolicyCheckReleasesPreparation() = runTest {
        val gate = CompletableDeferred<UploadPolicy>()
        val policyRepository = object : UploadPolicyRepository {
            override suspend fun policy(): UploadPolicy = gate.await()
        }
        val viewModel = ChatDetailViewModel(InMemoryChatRepository(), "room-general", "user-me", "Me", uploadPolicyRepository = policyRepository)
        var accepted = 0
        var rejected = 0
        viewModel.uploadAndSendAttachment(
            AttachmentUploadPayload(bytes = "image".encodeToByteArray(), fileName = "image.png", mime = "image/png"),
            MessagePartType.Image,
            requirePolicy = true,
            onAccepted = { accepted++ },
            onNotAccepted = { rejected++ },
        )
        runCurrent()
        viewModel.close()
        advanceUntilIdle()
        assertEquals(0, accepted)
        assertEquals(1, rejected)
    }

    @Test
    fun chatDetail_uploadPolicyRejectsOversizedAttachment() =
        runTest {
            val repository = InMemoryChatRepository()
            val policyRepository =
                InMemoryUploadPolicyRepository(
                    UploadPolicy.default().copy(
                        maxSizeMbByPartType =
                            UploadPolicy.default().maxSizeMbByPartType + ("image" to 1),
                    ),
                )
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                    uploadPolicyRepository = policyRepository,
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.onDraftChange("keep draft")
            viewModel.uploadAndSendAttachment(
                file =
                    AttachmentUploadPayload(
                        bytes = ByteArray(2 * 1024 * 1024),
                        fileName = "photo.png",
                        mime = "image/png",
                    ),
                type = MessagePartType.Image,
            )
            advanceUntilIdle()

            assertEquals("keep draft", viewModel.uiState.value.draft)
            assertEquals("图片超过 1 MB，请选择更小的图片或开启压缩", viewModel.uiState.value.errorMessage)
            assertEquals(false, viewModel.uiState.value.isUploadingAttachment)
            assertEquals(1, viewModel.uiState.value.messages.size)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_uploadPolicyRejectsUnsupportedMime() =
        runTest {
            val repository = InMemoryChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                    uploadPolicyRepository = InMemoryUploadPolicyRepository(),
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.uploadAndSendAttachment(
                file =
                    AttachmentUploadPayload(
                        bytes = "blocked".encodeToByteArray(),
                        fileName = "payload.bin",
                        mime = "application/octet-stream",
                    ),
                type = MessagePartType.File,
            )
            advanceUntilIdle()

            assertEquals("不支持该附件类型", viewModel.uiState.value.errorMessage)
            assertEquals(false, viewModel.uiState.value.isUploadingAttachment)
            assertEquals(1, viewModel.uiState.value.messages.size)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_uploadPolicyAllowsValidAttachment() =
        runTest {
            val repository = InMemoryChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                    uploadPolicyRepository = InMemoryUploadPolicyRepository(),
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.onDraftChange("caption")
            viewModel.uploadAndSendAttachment(
                file =
                    AttachmentUploadPayload(
                        bytes = "pdf".encodeToByteArray(),
                        fileName = "report.pdf",
                        mime = "application/pdf",
                    ),
                type = MessagePartType.File,
            )
            advanceUntilIdle()

            val sent = viewModel.uiState.value.messages.last()
            assertEquals("", viewModel.uiState.value.draft)
            assertEquals(null, viewModel.uiState.value.errorMessage)
            assertEquals("report.pdf", sent.parts.single { it.type == MessagePartType.File }.attachment?.displayName)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_exposesUploadProgressAndClearsOnSuccess() =
        runTest {
            val repository = ProgressUploadChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.uploadAndSendAttachment(
                file =
                    AttachmentUploadPayload(
                        bytes = "file".encodeToByteArray(),
                        fileName = "photo.png",
                        mime = "image/png",
                    ),
                type = MessagePartType.Image,
            )
            runCurrent()

            assertEquals(0.4f, viewModel.uiState.value.sendProgress["local-upload-1"])
            assertEquals(MessageStatus.Pending, viewModel.uiState.value.messages.single().status)

            repository.gate.complete(Unit)
            advanceUntilIdle()

            assertEquals(emptyMap<String, Float>(), viewModel.uiState.value.sendProgress)
            assertEquals(MessageStatus.Sent, viewModel.uiState.value.messages.single().status)
            assertEquals(false, viewModel.uiState.value.isUploadingAttachment)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_attachmentPickerCancellationDoesNotPolluteDraft() =
        runTest {
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.onDraftChange("keep me")
            viewModel.onAttachmentPickerCancelled()
            advanceUntilIdle()

            assertEquals("keep me", viewModel.uiState.value.draft)
            assertEquals(null, viewModel.uiState.value.errorMessage)
            assertEquals(false, viewModel.uiState.value.isUploadingAttachment)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_audioPlaybackLoadsPlaysAndPauses() =
        runTest {
            val audioPlayer = FakeAudioPlaybackController()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                    audioPlaybackController = audioPlayer,
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            val audioFile = File.createTempFile("redcode-audio", ".m4a")
            val attachment =
                MessageAttachment(
                    key = "messages/room-general/audio.m4a",
                    name = "audio.m4a",
                    mime = "audio/mp4",
                    localPath = audioFile.absolutePath,
                )
            advanceUntilIdle()

            try {
                viewModel.playOrPauseAudio(attachment)
                advanceUntilIdle()

                val playing = viewModel.uiState.value.audioPlaybackStatus.getValue(attachment.key)
                assertEquals(AudioPlaybackPhase.Playing, playing.phase)
                assertEquals(attachment.localPath, playing.localPath)
                assertEquals(listOf(attachment.localPath), audioPlayer.playedPaths)

                viewModel.playOrPauseAudio(attachment)
                advanceUntilIdle()

                val paused = viewModel.uiState.value.audioPlaybackStatus.getValue(attachment.key)
                assertEquals(AudioPlaybackPhase.Paused, paused.phase)
                assertEquals(1, audioPlayer.pauseCount)
                assertEquals("继续", paused.actionLabel)

                viewModel.playOrPauseAudio(attachment)
                advanceUntilIdle()
                audioPlayer.complete()
                advanceUntilIdle()
                val completed = viewModel.uiState.value.audioPlaybackStatus.getValue(attachment.key)
                assertEquals(AudioPlaybackPhase.Completed, completed.phase)
                assertEquals("重新播放", completed.actionLabel)

                viewModel.playOrPauseAudio(attachment)
                advanceUntilIdle()
                assertEquals(3, audioPlayer.playedPaths.size)
                val other = attachment.copy(key = "other-audio")
                viewModel.playOrPauseAudio(other)
                advanceUntilIdle()
                assertEquals(AudioPlaybackPhase.Idle, viewModel.uiState.value.audioPlaybackStatus.getValue(attachment.key).phase)
                viewModel.releaseAudio()
                advanceUntilIdle()
                assertEquals(AudioPlaybackPhase.Idle, viewModel.uiState.value.audioPlaybackStatus.getValue(other.key).phase)
            } finally {
                audioFile.delete()
                collectJob.cancel()
            }
        }

    @Test
    fun chatDetail_audioPlaybackFailureShowsFailedState() =
        runTest {
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                    audioPlaybackController = FakeAudioPlaybackController(shouldFail = true),
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            val audioFile = File.createTempFile("redcode-audio", ".m4a")
            val attachment =
                MessageAttachment(
                    key = "messages/room-general/audio.m4a",
                    name = "audio.m4a",
                    mime = "audio/mp4",
                    localPath = audioFile.absolutePath,
                )
            advanceUntilIdle()

            try {
                viewModel.playOrPauseAudio(attachment)
                advanceUntilIdle()

                val playback = viewModel.uiState.value.audioPlaybackStatus.getValue(attachment.key)
                assertEquals(AudioPlaybackPhase.Failed, playback.phase)
                assertEquals("fake playback failure", playback.message)
            } finally {
                audioFile.delete()
                collectJob.cancel()
            }
        }

    @Test
    fun chatDetail_blankDraftShowsErrorAndMarkReadClearsUnread() =
        runTest {
            val repository = InMemoryChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.onDraftChange(" ")
            viewModel.sendDraft()
            viewModel.markRead()
            advanceUntilIdle()

            assertEquals("消息不能为空", viewModel.uiState.value.errorMessage)
            assertEquals(0, repository.chats.first().single().unreadCount)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_loadOlderDisablesWhenRepositoryHasNoMoreMessages() =
        runTest {
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.loadOlderMessages()
            advanceUntilIdle()

            assertEquals(false, viewModel.uiState.value.hasOlderMessages)
            assertEquals(false, viewModel.uiState.value.isLoadingOlder)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_initialMessagesLoadingFinishesAfterRefresh() =
        runTest {
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }

            advanceUntilIdle()

            assertEquals(false, viewModel.uiState.value.isInitialMessagesLoading)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_initialRefreshFailureShowsRetryableErrorAndRetryClearsIt() =
        runTest {
            val repository = RetryableRefreshChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }

            advanceUntilIdle()

            assertEquals(1, repository.refreshCount)
            assertEquals(false, viewModel.uiState.value.isInitialMessagesLoading)
            assertEquals(null, viewModel.uiState.value.errorMessage)
            assertEquals("load failed", viewModel.uiState.value.initialMessagesError)

            viewModel.retryInitialMessages()
            runCurrent()

            assertEquals(true, viewModel.uiState.value.isInitialMessagesLoading)
            assertEquals(null, viewModel.uiState.value.errorMessage)

            repository.allowRetryRefresh.complete(Unit)
            advanceUntilIdle()

            assertEquals(2, repository.refreshCount)
            assertEquals(false, viewModel.uiState.value.isInitialMessagesLoading)
            assertEquals(null, viewModel.uiState.value.errorMessage)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_closeBalancesRoomActivationExactlyOnce() =
        runTest {
            val repository = RoomLifecycleChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.close()
            viewModel.close()
            repository.deactivated.await()

            assertEquals(1, repository.activateCount)
            assertEquals(1, repository.deactivateCount)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_searchesLocalMessagesAndClearsResults() =
        runTest {
            val repository = InMemoryChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.onDraftChange("search target")
            viewModel.sendDraft()
            advanceUntilIdle()
            viewModel.onSearchQueryChange("target")
            viewModel.searchMessages()
            advanceUntilIdle()

            assertEquals(listOf("search target"), viewModel.uiState.value.searchResults.map { it.text })
            viewModel.clearSearch()
            assertEquals("", viewModel.uiState.value.searchQuery)
            assertEquals(emptyList<Any>(), viewModel.uiState.value.searchResults)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_highlightAndOpenLocalSearchResultKeepMessageId() =
        runTest {
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.highlightMessage("seed-1")
            assertEquals("seed-1", viewModel.uiState.value.highlightedMessageId)

            viewModel.onSearchQueryChange("迁移基座")
            viewModel.searchMessages()
            advanceUntilIdle()
            assertEquals(listOf("seed-1"), viewModel.uiState.value.searchResults.map { it.id })

            viewModel.openLocalSearchResult("seed-1")
            assertEquals("seed-1", viewModel.uiState.value.highlightedMessageId)
            assertEquals("", viewModel.uiState.value.searchQuery)
            assertEquals(emptyList<Any>(), viewModel.uiState.value.searchResults)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_emojiPanelInsertsDraftAndPanelsAreExclusive() =
        runTest {
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.toggleEmojiPanel()
            viewModel.insertEmoji("😀")
            viewModel.toggleStickerPanel()
            advanceUntilIdle()

            assertEquals("😀", viewModel.uiState.value.draft)
            assertEquals(false, viewModel.uiState.value.isEmojiPanelVisible)
            assertEquals(true, viewModel.uiState.value.isStickerPanelVisible)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_loadsStickerPacksWhenStickerPanelOpens() =
        runTest {
            val emojiRepository =
                FakeEmojiRepository(
                    packs =
                        listOf(
                            StickerPack(
                                id = "remote-pack",
                                name = "远端贴纸",
                                items =
                                    listOf(
                                        StickerItem(id = "remote-ok", label = "OK", imageObjectKey = "emoji-items/remote-ok.gif"),
                                    ),
                            ),
                        ),
                )
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                    emojiRepository = emojiRepository,
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.toggleStickerPanel()
            advanceUntilIdle()

            assertEquals(1, emojiRepository.loadCount)
            assertEquals("remote-pack", viewModel.uiState.value.stickerPacks.single().id)
            assertEquals(false, viewModel.uiState.value.isLoadingStickers)
            collectJob.cancel()
        }

    /** 011 T032 观察 O2：贴纸商店添加贴纸包后，已打开过的输入框贴纸面板随之出现新包。 */
    @Test
    fun chatDetail_stickerPanelRefreshesAfterPackAddedElsewhere() =
        runTest {
            val first = StickerPack(id = "pack-a", name = "A", items = listOf(StickerItem(id = "a1", label = "A1", imageObjectKey = "a1.webp")))
            val second = StickerPack(id = "pack-b", name = "B", items = listOf(StickerItem(id = "b1", label = "B1", imageObjectKey = "b1.webp")))
            val emojiRepository = com.redcode.im.androidapp.data.emoji.InMemoryEmojiRepository(userPacks = listOf(first), availablePacks = listOf(first, second))
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                    emojiRepository = emojiRepository,
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            viewModel.toggleStickerPanel()
            advanceUntilIdle()
            assertEquals(listOf("pack-a"), viewModel.uiState.value.stickerPacks.map { it.id })

            // 面板保持打开（例如从面板“添加贴纸”进入商店再返回）。
            emojiRepository.addPack("pack-b")
            advanceUntilIdle()
            assertEquals(listOf("pack-a", "pack-b"), viewModel.uiState.value.stickerPacks.map { it.id })

            // 面板已关闭但加载过：移除后同样刷新，下次打开不显示已移除的包。
            viewModel.toggleStickerPanel()
            emojiRepository.removePack("pack-a")
            advanceUntilIdle()
            assertEquals(listOf("pack-b"), viewModel.uiState.value.stickerPacks.map { it.id })
            assertEquals(null, viewModel.uiState.value.errorMessage)
            collectJob.cancel()
            viewModel.close()
        }

    @Test
    fun chatDetail_loadStickerPacksFailureFallsBackToDefaultStickers() =
        runTest {
            val emojiRepository = FakeEmojiRepository(loadError = IllegalStateException("remote emoji unavailable"))
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                    emojiRepository = emojiRepository,
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.toggleStickerPanel()
            advanceUntilIdle()

            assertEquals(redCodeDefaultStickerPacks, viewModel.uiState.value.stickerPacks)
            assertEquals(false, viewModel.uiState.value.isLoadingStickers)
            assertEquals("remote emoji unavailable", viewModel.uiState.value.errorMessage)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_sendStickerUsesCachedEmojiUploadPath() =
        runTest {
            val repository = InMemoryChatRepository()
            val sticker = StickerItem(id = "remote-ok", label = "OK", imageObjectKey = "emoji-items/remote-ok.gif")
            val emojiRepository =
                FakeEmojiRepository(
                    uploadPayload =
                        AttachmentUploadPayload(
                            bytes = "gif".encodeToByteArray(),
                            fileName = "remote-ok.gif",
                            mime = "image/gif",
                        ),
                )
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                    emojiRepository = emojiRepository,
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.onDraftChange("caption")
            viewModel.sendSticker(sticker)
            advanceUntilIdle()

            val sent = viewModel.uiState.value.messages.last()
            assertEquals(listOf(sticker), emojiRepository.preparedStickers)
            assertEquals("", viewModel.uiState.value.draft)
            assertEquals(false, viewModel.uiState.value.isUploadingAttachment)
            assertEquals("caption", sent.text)
            assertEquals("local/remote-ok.gif", sent.parts.single { it.type == MessagePartType.Image }.attachment?.key)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_sendStickerFailureRestoresUploadingAndKeepsDraft() =
        runTest {
            val repository = InMemoryChatRepository()
            val sticker = StickerItem(id = "remote-ok", label = "OK", imageObjectKey = "emoji-items/remote-ok.gif")
            val emojiRepository = FakeEmojiRepository(prepareError = IllegalStateException("download failed"))
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                    emojiRepository = emojiRepository,
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            val originalMessages = viewModel.uiState.value.messages.size
            viewModel.onDraftChange("caption")
            viewModel.sendSticker(sticker)
            advanceUntilIdle()

            assertEquals("caption", viewModel.uiState.value.draft)
            assertEquals(false, viewModel.uiState.value.isUploadingAttachment)
            assertEquals("download failed", viewModel.uiState.value.errorMessage)
            assertEquals(originalMessages, viewModel.uiState.value.messages.size)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_sendStickerWithoutResourceKeepsDraftAndShowsError() =
        runTest {
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.onDraftChange("caption")
            viewModel.sendSticker(StickerItem(id = "broken", label = "Broken"))
            advanceUntilIdle()

            assertEquals("caption", viewModel.uiState.value.draft)
            assertEquals(false, viewModel.uiState.value.isUploadingAttachment)
            assertEquals("贴纸资源不可用", viewModel.uiState.value.errorMessage)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_chatPreferencesPersistPerRoom() =
        runTest {
            val store = InMemoryUserPreferenceStore()
            val roomA =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-a",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                    chatPreferenceStore = store,
                )
            val roomB =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-b",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                    chatPreferenceStore = store,
                )
            val collectA = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { roomA.uiState.collect() }
            val collectB = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { roomB.uiState.collect() }
            advanceUntilIdle()

            roomA.setChatBackground("warm")
            roomA.setFontScale(2.0f)
            roomA.toggleEnterToSend()
            roomA.toggleAutoDownloadMedia()
            advanceUntilIdle()

            val preferences = roomA.uiState.value.chatPreferences
            assertEquals("warm", preferences.backgroundKey)
            assertEquals(ChatRoomPreferences.MAX_FONT_SCALE, preferences.fontScale)
            assertEquals(true, preferences.enterToSend)
            assertEquals(true, preferences.autoDownloadMedia)
            assertEquals(ChatRoomPreferences(), roomB.uiState.value.chatPreferences)
            collectA.cancel()
            collectB.cancel()
        }

    @Test
    fun chatDetail_chatPreferencesMergeRapidUpdates() =
        runTest {
            val store = InMemoryUserPreferenceStore()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-a",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                    chatPreferenceStore = store,
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.setChatBackground("warm")
            viewModel.setFontScale(1.2f)
            viewModel.toggleEnterToSend()
            viewModel.toggleAutoDownloadMedia()
            advanceUntilIdle()

            val preferences = viewModel.uiState.value.chatPreferences
            assertEquals("warm", preferences.backgroundKey)
            assertEquals(1.2f, preferences.fontScale, 0.001f)
            assertEquals(true, preferences.enterToSend)
            assertEquals(true, preferences.autoDownloadMedia)
            collectJob.cancel()
        }

    @Test
    fun chatDetail_autoDownloadDeduplicatesAttachments() =
        runTest {
            val repository = CountingCacheChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            val attachment =
                MessageAttachment(
                    key = "messages/room-general/a.png",
                    name = "a.png",
                    mime = "image/png",
                )
            advanceUntilIdle()

            try {
                viewModel.autoDownloadMissingAttachments(listOf(attachment, attachment, attachment.copy(localPath = "/tmp/a.png")))
                repository.downloadCompleted.await()
                // 等缓存协程从 IO 回到 Main 并写回状态，避免它在本用例 resetMain 之后才恢复、把异常记到下一个用例。
                viewModel.uiState.first { it.attachmentCacheStatus["messages/room-general/a.png"]?.startsWith("/tmp/") == true }
                advanceUntilIdle()

                assertEquals(listOf("messages/room-general/a.png"), repository.cachedKeys)
            } finally {
                viewModel.close()
                collectJob.cancel()
                collectJob.join()
                runCurrent()
            }
        }

    @Test
    fun chatDetail_cacheThumbnailDownloadsOnceAndExposesPath() =
        runTest {
            val repository = CountingCacheChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-thumbnail",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob =
                backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
                    viewModel.uiState.collect()
                }
            val attachment =
                MessageAttachment(
                    key = "messages/room-thumbnail/a.png",
                    name = "a.png",
                    mime = "image/png",
                    thumbnailKey = "messages/room-thumbnail/thumb-a.png",
                )
            advanceUntilIdle()

            try {
                // 等待整个缓存协程结束（含从 IO 切回 Main），而不只是仓库被调用：
                // 否则 IO 回调可能在本用例 resetMain 之后才回到 Main，异常被记到下一个用例。
                viewModel.cacheAttachmentThumbnail(attachment)?.join()
                assertTrue(repository.downloadCompleted.isCompleted)
                advanceUntilIdle()
                assertEquals(null, viewModel.cacheAttachmentThumbnail(attachment))
                advanceUntilIdle()

                assertEquals(listOf("messages/room-thumbnail/thumb-a.png"), repository.cachedKeys)
                assertTrue(viewModel.uiState.value.attachmentCacheStatus.containsKey("messages/room-thumbnail/thumb-a.png"))
            } finally {
                viewModel.close()
                collectJob.cancel()
                collectJob.join()
                runCurrent()
            }
        }

    @Test
    fun chatDetail_thumbnailFailureCanBeRetriedInCurrentConversation() = runTest {
        val repository = CountingCacheChatRepository().apply { failNextDownload = true }
        val viewModel = ChatDetailViewModel(repository, "room-thumbnail", "user-me", "Me")
        val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        val attachment = MessageAttachment("messages/room-thumbnail/a.png", thumbnailKey = "messages/room-thumbnail/thumbnail.jpg")
        try {
            viewModel.cacheAttachmentThumbnail(attachment)?.join()
            viewModel.uiState.first { it.attachmentCacheStatus[attachment.thumbnailKey] == "缓存失败" }
            viewModel.cacheAttachmentThumbnail(attachment)?.join()
            viewModel.uiState.first { it.attachmentCacheStatus[attachment.thumbnailKey]?.startsWith("/tmp/") == true }
            assertEquals(listOf(attachment.thumbnailKey, attachment.thumbnailKey), repository.cachedKeys)
        } finally {
            viewModel.close()
            collectJob.cancel()
            collectJob.join()
            runCurrent()
        }
    }

    @Test
    fun chatDetail_attachmentCacheRunsOffMainDispatcher() =
        runTest {
            val repository = CountingCacheChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-cache-dispatcher",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val callerThread = Thread.currentThread().name
            viewModel.cacheAttachment(
                MessageAttachment(
                    key = "messages/room-cache-dispatcher/a.png",
                    name = "a.png",
                    mime = "image/png",
                ),
            )
            repository.downloadCompleted.await()
            // 等缓存协程从 IO 回到 Main 并写回状态，避免它在本用例 resetMain 之后才恢复。
            viewModel.uiState.first { it.attachmentCacheStatus["messages/room-cache-dispatcher/a.png"]?.startsWith("/tmp/") == true }
            advanceUntilIdle()

            assertTrue(repository.downloadThreadName != null)
            assertTrue(repository.downloadThreadName != callerThread)
            viewModel.close()
        }

    @Test
    fun chatDetail_messageActionsUpdateLocalState() =
        runTest {
            val repository = InMemoryChatRepository()
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = repository,
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            val seed = viewModel.uiState.value.messages.single()

            viewModel.toggleMessagePinned(seed)
            advanceUntilIdle()
            val pinned = viewModel.uiState.value.messages.single()
            viewModel.toggleThumbReaction(pinned)
            advanceUntilIdle()
            val reacted = viewModel.uiState.value.messages.single()
            viewModel.deleteMessage(reacted.id)
            advanceUntilIdle()

            val deleted = viewModel.uiState.value.messages.single()
            assertEquals(true, pinned.isPinned)
            assertEquals("👍", reacted.reactions.single().reactionKey)
            assertEquals(true, reacted.reactions.single().hasSelf)
            assertEquals(true, deleted.isDeleted)
            assertEquals("消息已删除", deleted.text)
            collectJob.cancel()
        }

    private class FakeAudioPlaybackController(
        private val shouldFail: Boolean = false,
    ) : AudioPlaybackController {
        val playedPaths = mutableListOf<String>()
        var pauseCount = 0
        private var completion: (() -> Unit)? = null

        fun complete() = checkNotNull(completion).invoke()

        override suspend fun play(localPath: String, onCompleted: () -> Unit) {
            if (shouldFail) error("fake playback failure")
            playedPaths += localPath
            completion = onCompleted
        }

        override fun pause() {
            pauseCount += 1
        }

        override fun stop() = Unit
    }

    private class FakeEmojiRepository(
        private val packs: List<StickerPack> = emptyList(),
        private val uploadPayload: AttachmentUploadPayload? = null,
        private val loadError: Throwable? = null,
        private val prepareError: Throwable? = null,
    ) : EmojiRepository {
        var loadCount = 0
        val preparedStickers = mutableListOf<StickerItem>()

        override suspend fun loadStickerPacks(): List<StickerPack> {
            loadCount += 1
            loadError?.let { throw it }
            return packs
        }

        override suspend fun prepareStickerUpload(sticker: StickerItem): AttachmentUploadPayload? {
            preparedStickers += sticker
            prepareError?.let { throw it }
            return uploadPayload
        }
    }

    private class CountingCacheChatRepository : ChatRepository {
        val cachedKeys = mutableListOf<String>()
        val downloadCompleted = CompletableDeferred<Unit>()
        var failNextDownload = false
        var downloadThreadName: String? = null
        override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> =
            flowOf(emptyList())

        override suspend fun sendText(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String,
            quotedMessageId: String?,
        ): ChatMessage =
            error("not used")

        override suspend fun downloadAndCacheAttachment(
            roomId: String,
            attachment: MessageAttachment,
            forceRefresh: Boolean,
        ): MessageAttachment {
            cachedKeys += attachment.key
            downloadThreadName = Thread.currentThread().name
            downloadCompleted.complete(Unit)
            if (failNextDownload) { failNextDownload = false; error("offline") }
            return attachment.copy(localPath = "/tmp/${attachment.displayName}")
        }

        override suspend fun markRead(roomId: String) = Unit
    }

    private class BlockingTextSendChatRepository : ChatRepository {
        val sentTexts = mutableListOf<String>()
        val firstSendGate = CompletableDeferred<Unit>()
        val secondSendGate = CompletableDeferred<Unit>()
        private val messageState = MutableStateFlow<List<ChatMessage>>(emptyList())

        override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> = messageState

        override suspend fun sendText(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String,
            quotedMessageId: String?,
        ): ChatMessage {
            sentTexts += text
            when (sentTexts.size) {
                1 -> firstSendGate.await()
                2 -> secondSendGate.await()
            }
            val message =
                ChatMessage(
                    id = "sent-${sentTexts.size}",
                    roomId = roomId,
                    senderId = senderId,
                    senderName = senderName,
                    text = text,
                    status = MessageStatus.Sent,
                    createdAt = java.time.Instant.now(),
                )
            messageState.value = messageState.value + message
            return message
        }

        override suspend fun markRead(roomId: String) = Unit
    }

    private class RetryableRefreshChatRepository : ChatRepository {
        var refreshCount = 0
        val allowRetryRefresh = CompletableDeferred<Unit>()
        override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> = flowOf(emptyList())

        override suspend fun refreshMessages(roomId: String, limit: Int) {
            refreshCount += 1
            if (refreshCount == 1) error("load failed")
            allowRetryRefresh.await()
        }

        override suspend fun sendText(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String,
            quotedMessageId: String?,
        ): ChatMessage = error("not used")

        override suspend fun markRead(roomId: String) = Unit
    }

    private class RoomLifecycleChatRepository : ChatRepository {
        var activateCount = 0
        var deactivateCount = 0
        val deactivated = CompletableDeferred<Unit>()
        override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> = flowOf(emptyList())

        override suspend fun activateRoom(roomId: String) {
            activateCount += 1
        }

        override suspend fun deactivateRoom(roomId: String) {
            deactivateCount += 1
            deactivated.complete(Unit)
        }

        override suspend fun sendText(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String,
            quotedMessageId: String?,
        ): ChatMessage = error("not used")

        override suspend fun markRead(roomId: String) = Unit
    }

    private class EditableChatRepository : ChatRepository {
        private val messages =
            MutableStateFlow(
                listOf(
                    ChatMessage(
                        id = "edit-1",
                        roomId = "room-edit",
                        senderId = "user-me",
                        senderName = "Me",
                        text = "原始消息",
                        status = MessageStatus.Sent,
                        createdAt = java.time.Instant.parse("2026-07-05T00:00:00Z"),
                    ),
                ),
            )

        override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> = messages

        override suspend fun sendText(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String,
            quotedMessageId: String?,
        ): ChatMessage = error("not used")

        override suspend fun markRead(roomId: String) = Unit

        override suspend fun editMessage(roomId: String, messageId: String, content: String): ChatMessage? {
            val updated =
                messages.value.single { it.id == messageId }.copy(
                    text = content.trim(),
                    isEdited = true,
                    editedAt = java.time.Instant.parse("2026-07-05T00:01:00Z"),
                )
            messages.value = listOf(updated)
            return updated
        }
    }

    private class FailingEditChatRepository : ChatRepository {
        override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> =
            flowOf(
                listOf(
                    ChatMessage(
                        id = "edit-fail-1",
                        roomId = "room-edit",
                        senderId = "user-me",
                        senderName = "Me",
                        text = "原始消息",
                        status = MessageStatus.Sent,
                        createdAt = java.time.Instant.parse("2026-07-05T00:00:00Z"),
                    ),
                ),
            )

        override suspend fun sendText(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String,
            quotedMessageId: String?,
        ): ChatMessage = error("not used")

        override suspend fun markRead(roomId: String) = Unit

        override suspend fun editMessage(roomId: String, messageId: String, content: String): ChatMessage? {
            throw IllegalStateException("编辑失败")
        }
    }

    private class FailingChatRepository : ChatRepository {
        override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> =
            flowOf(emptyList())

        override suspend fun sendText(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String,
            quotedMessageId: String?,
        ): ChatMessage = error("not used")

        override suspend fun markRead(roomId: String) = Unit

        override suspend fun forwardMessage(targetRoomId: String, originalMessageId: String): ChatMessage? {
            throw IllegalStateException("转发失败")
        }
    }

    private class ProgressUploadChatRepository : ChatRepository {
        val gate = CompletableDeferred<Unit>()
        var quotedMessageId: String? = null
        private val messageState = MutableStateFlow<List<ChatMessage>>(emptyList())

        override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> = messageState

        override suspend fun sendText(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String,
            quotedMessageId: String?,
        ): ChatMessage = error("not used")

        override suspend fun markRead(roomId: String) = Unit

        override suspend fun uploadAndSendAttachment(
            roomId: String,
            senderId: String,
            senderName: String,
            file: AttachmentUploadPayload,
            type: MessagePartType,
            text: String?,
            quotedMessageId: String?,
            onProgress: (String, Float) -> Unit,
        ): ChatMessage = uploadAndSendAttachment(roomId, senderId, senderName, file, type, text, quotedMessageId, onProgress) {}

        override suspend fun uploadAndSendAttachmentWithAcceptance(
            roomId: String,
            senderId: String,
            senderName: String,
            file: AttachmentUploadPayload,
            type: MessagePartType,
            text: String?,
            quotedMessageId: String?,
            onProgress: (String, Float) -> Unit,
            onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
        ): ChatMessage {
            this.quotedMessageId = quotedMessageId
            val pending =
                ChatMessage(
                    id = "local-upload-1",
                    roomId = roomId,
                    senderId = senderId,
                    senderName = senderName,
                    text = text.orEmpty(),
                    status = MessageStatus.Pending,
                    createdAt = java.time.Instant.now(),
                )
            messageState.value = listOf(pending)
            onPendingAcceptance(PendingAcceptanceResult.Accepted(pending.id))
            onProgress(pending.id, 0.4f)
            gate.await()
            val sent = pending.copy(id = "server-upload-1", status = MessageStatus.Sent)
            messageState.value = listOf(sent)
            onProgress(pending.id, 1f)
            return sent
        }
    }

    private class RecordingUnreadChatRepository : ChatRepository {
        val calls = mutableListOf<String>()
        override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> =
            flowOf(emptyList())

        override suspend fun refreshChats() {
            calls += "refreshChats"
        }

        override suspend fun refreshUnreadCounts() {
            calls += "refreshUnreadCounts"
        }

        override suspend fun refreshArchivedChats() {
            calls += "refreshArchivedChats"
        }

        override suspend fun sendText(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String,
            quotedMessageId: String?,
        ): ChatMessage = error("not used")

        override suspend fun markRead(roomId: String) = Unit
    }
}
