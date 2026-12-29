package com.redcode.im.androidapp.di

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AppSettings
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.DocumentContent
import com.redcode.im.androidapp.core.model.MessageRuntimeSettings
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.SettingsDocumentKind
import com.redcode.im.androidapp.core.model.StickerItem
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.data.emoji.EmojiRepository
import com.redcode.im.androidapp.data.media.FileResourceCache
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.data.settings.SettingsRepository
import com.redcode.im.androidapp.e2ee.E2eeAppDeviceLifecycle
import com.redcode.im.androidapp.e2ee.E2eeDeviceProfile
import com.redcode.im.androidapp.e2ee.E2eeSecureStateStore
import com.redcode.im.androidapp.e2ee.E2eeSessionLifecycle
import com.redcode.im.androidapp.e2ee.E2eeSessionStatus
import com.redcode.im.androidapp.e2ee.InMemoryE2eeStateBlobStore
import com.redcode.im.androidapp.e2ee.InMemoryE2eeStateCipher
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class AppContainerTest {
    @get:Rule
    val temporaryFolder = TemporaryFolder()

    @Test
    fun clearLocalSessionState_runsAllCleanupsBeforeSurfacingFailure() =
        runTest {
            val emojiRepository = RecordingEmojiRepository()
            val pastedDirectory = temporaryFolder.newFolder("pending-pastes")
            val pendingFile = pastedDirectory.resolve("pending.png").apply { writeBytes(byteArrayOf(1)) }
            val container =
                AppContainer(
                    environment = RedCodeEnvironment.localEmulator(),
                    chatRepositoryOverride = FailingClearChatRepository(),
                    emojiRepository = emojiRepository,
                    pastedAttachmentDirectory = pastedDirectory,
                )

            val error = runCatching { container.clearLocalSessionState() }.exceptionOrNull()

            assertTrue(error is IllegalStateException)
            assertEquals(true, emojiRepository.cleared)
            assertTrue(pendingFile.isFile)
        }

    @Test
    fun clearLocalSessionState_wipesPersistedChatDrafts() =
        runTest {
            val drafts = com.redcode.im.androidapp.data.chat.InMemoryChatDraftStore()
            drafts.setDraft("account-a", "room-1", "a 的草稿")
            drafts.setDraft("account-b", "room-1", "b 的草稿")
            val container =
                AppContainer(
                    environment = RedCodeEnvironment.localEmulator(),
                    chatRepositoryOverride = RecordingChatRepository(),
                    chatDraftStore = drafts,
                )

            container.clearLocalSessionState()

            assertTrue(drafts.drafts("account-a").isEmpty())
            assertTrue(drafts.drafts("account-b").isEmpty())
        }

    @Test
    fun clearLocalSessionState_clearsRepositoriesMediaCachesAndE2ee() =
        runTest {
            val chatRepository = RecordingChatRepository()
            val contactsRepository = RecordingContactsRepository()
            val roomRepository = RecordingRoomRepository()
            val emojiRepository = RecordingEmojiRepository()
            val pastedDirectory = temporaryFolder.newFolder("pending-pastes")
            pastedDirectory.resolve("pending.png").writeBytes(byteArrayOf(1))
            val attachmentCache =
                FileResourceCache(temporaryFolder.newFolder("attachments")).apply {
                    put(key = "attachments/a.bin", bytes = byteArrayOf(1))
                }
            val avatarCache =
                FileResourceCache(temporaryFolder.newFolder("avatars")).apply {
                    put(key = "avatars/b.bin", bytes = byteArrayOf(2))
                }
            val emojiCache =
                FileResourceCache(temporaryFolder.newFolder("emoji")).apply {
                    put(key = "emoji/c.bin", bytes = byteArrayOf(3))
                }

            val blobs = InMemoryE2eeStateBlobStore()
            val secureState =
                E2eeSecureStateStore(
                    cipher = InMemoryE2eeStateCipher(),
                    blobs = blobs,
                    validateProtocolState = { true },
                )
            secureState.write("account-a", byteArrayOf(4))
            secureState.writeProfile(
                "account-a",
                E2eeDeviceProfile(
                    deviceId = "device-a",
                    deviceLabel = "Android Test",
                    registered = true,
                    keyPackagePublished = true,
                    deviceStatus = "active",
                ),
            )
            val lifecycle =
                E2eeSessionLifecycle(
                    settings = FakeSettingsRepository(MessageRuntimeSettings()),
                    devices = FakeDeviceLifecycle(),
                    secureState = secureState,
                    deviceLabel = "Android Test",
                )
            lifecycle.onAuthenticated("account-a", "token")

            val container =
                AppContainer(
                    environment = RedCodeEnvironment.localEmulator(),
                    chatRepositoryOverride = chatRepository,
                    contactsRepositoryOverride = contactsRepository,
                    roomRepositoryOverride = roomRepository,
                    emojiRepository = emojiRepository,
                    attachmentFileCache = attachmentCache,
                    avatarFileCache = avatarCache,
                    emojiFileCache = emojiCache,
                    pastedAttachmentDirectory = pastedDirectory,
                    e2eeSessionLifecycleOverride = lifecycle,
                )

            container.clearLocalSessionState()

            assertTrue(chatRepository.cleared)
            assertTrue(contactsRepository.cleared)
            assertTrue(roomRepository.cleared)
            assertTrue(emojiRepository.cleared)
            assertEquals(0L, attachmentCache.totalSize())
            assertEquals(0L, avatarCache.totalSize())
            assertEquals(0L, emojiCache.totalSize())
            assertTrue(!pastedDirectory.exists())
            assertEquals(E2eeSessionStatus.SignedOut, lifecycle.status.value)
            assertNull(secureState.read("account-a"))
            assertNull(secureState.readProfile("account-a"))
        }

    private class FailingClearChatRepository : ChatRepository {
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

        override suspend fun markRead(roomId: String) = Unit

        override suspend fun clearLocalState() {
            error("chat clear failed")
        }
    }

    private class RecordingEmojiRepository : EmojiRepository {
        var cleared = false

        override suspend fun loadStickerPacks(): List<StickerPack> =
            emptyList()

        override suspend fun prepareStickerUpload(sticker: StickerItem) =
            null

        override suspend fun clearLocalState() {
            cleared = true
        }
    }

    private class RecordingChatRepository : ChatRepository {
        var cleared = false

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

        override suspend fun markRead(roomId: String) = Unit

        override suspend fun clearLocalState() {
            cleared = true
        }
    }

    private class RecordingContactsRepository : ContactsRepository {
        var cleared = false

        override val contacts: Flow<List<Contact>> = flowOf(emptyList())

        override suspend fun search(query: String): List<Contact> =
            emptyList()

        override suspend fun addLocalContact(contact: Contact) = Unit

        override suspend fun clearLocalState() {
            cleared = true
        }
    }

    private class RecordingRoomRepository : RoomRepository {
        var cleared = false

        override val rooms: Flow<List<RoomInfo>> = flowOf(emptyList())

        override suspend fun createGroup(
            name: String,
            description: String?,
            memberIds: List<String>,
        ): RoomInfo =
            RoomInfo(id = "room-test", name = name)

        override suspend fun getRoom(roomId: String): RoomInfo? = null

        override suspend fun updateRoom(
            roomId: String,
            name: String?,
            description: String?,
        ): RoomInfo =
            RoomInfo(id = roomId, name = name ?: "room")

        override suspend fun dissolveRoom(roomId: String) = Unit

        override suspend fun leaveRoom(roomId: String) = Unit

        override suspend fun clearLocalState() {
            cleared = true
        }
    }

    private class FakeSettingsRepository(
        runtime: MessageRuntimeSettings,
    ) : SettingsRepository {
        override val settings = MutableStateFlow(AppSettings(messageRuntime = runtime))

        override suspend fun refreshGeneralSettings(): AppSettings = settings.value

        override suspend fun setNotificationEnabled(enabled: Boolean) = Unit

        override suspend fun fetchDocument(kind: SettingsDocumentKind): DocumentContent =
            DocumentContent(kind.title, "")
    }

    private class FakeDeviceLifecycle : E2eeAppDeviceLifecycle {
        override suspend fun ensureReady(
            accountId: String,
            deviceLabel: String,
            token: String,
        ): E2eeDeviceProfile =
            E2eeDeviceProfile(
                deviceId = "device-a",
                deviceLabel = deviceLabel,
                registered = true,
                keyPackagePublished = true,
                deviceStatus = "active",
            )

        override suspend fun topUpKeyPackages(accountId: String, token: String): Int = 0
    }
}
