package com.redcode.im.androidapp.core.model

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.data.chat.BackendQuotedMessage
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.di.AppContainer
import com.redcode.im.androidapp.feature.chat.messageReaderLabel
import com.redcode.im.androidapp.feature.notifications.NotificationMessage
import com.redcode.im.androidapp.feature.notifications.displaySenderName
import java.time.Instant
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Before
import org.junit.Test

/** V23-30：群聊发送者名 = 我的好友备注 > 昵称 > 账号（受「群成员资料仅群主/管理员可见」约束）。 */
class FriendRemarksTest {
    @Before
    fun reset() {
        FriendRemarks.clear()
        GroupMemberProfilePrivacy.update(false)
    }

    @After
    fun resetAfter() {
        FriendRemarks.clear()
        GroupMemberProfilePrivacy.update(false)
    }

    private val remarks = mapOf("u-friend" to "5530574206/11.12")

    @Test
    fun senderName_prefersRemark_thenNickname_forFriendsAndStrangers() {
        val withRemark = BackendChatMessage(id = "m1", roomId = "r", senderId = "u-friend", senderUsername = "5530574206", senderNickname = "Alvaro").toDomain()
        val noRemark = BackendChatMessage(id = "m2", roomId = "r", senderId = "u-plain", senderUsername = "bea01", senderNickname = "Bea").toDomain()
        val stranger = BackendChatMessage(id = "m3", roomId = "r", senderId = "u-other", senderUsername = "zed", senderNickname = "Zed").toDomain()

        assertEquals("5530574206/11.12", friendAwareSenderName(withRemark.senderId, withRemark.senderName, remarks))
        assertEquals("Bea", friendAwareSenderName(noRemark.senderId, noRemark.senderName, remarks))
        assertEquals("Zed", friendAwareSenderName(stranger.senderId, stranger.senderName, remarks))
        assertEquals("5530574206/11.12", groupSenderDisplayName(withRemark.senderId, withRemark.senderName, emptyList(), adminOnly = false, remarks = remarks))
        assertEquals("Bea", groupSenderDisplayName(noRemark.senderId, noRemark.senderName, emptyList(), adminOnly = false, remarks = remarks))
    }

    @Test
    fun privacySwitchOn_emptyNicknameDoesNotFallBackToAccount_butRemarkStillWins() {
        GroupMemberProfilePrivacy.update(true)
        val message = BackendChatMessage(id = "m1", roomId = "r", senderId = "abcdef12-3456", senderUsername = "13800000009", senderNickname = null).toDomain()
        val members = listOf(RoomMember("abcdef12-3456", "13800000009", nickname = null))

        assertEquals("abcdef12", groupSenderDisplayName(message.senderId, message.senderName, members, adminOnly = true, remarks = emptyMap()))
        assertEquals("abcdef12", friendAwareSenderName(message.senderId, message.senderName, emptyMap()))
        assertEquals(
            "客户A",
            groupSenderDisplayName(message.senderId, message.senderName, members, adminOnly = true, remarks = mapOf("abcdef12-3456" to "客户A")),
        )
    }

    @Test
    fun quote_andReadsLabel_useRemark() {
        val quote = BackendQuotedMessage(id = "q1", roomId = "r", senderId = "u-friend", senderUsername = "5530574206", senderNickname = "Alvaro").toDomain()
        assertEquals("5530574206/11.12", friendAwareSenderName(quote.senderId, quote.senderName, remarks))

        val reader = MessageReadInfo(userId = "u-friend", username = "5530574206", nickname = "Alvaro", readAt = Instant.EPOCH)
        val label = messageReaderLabel(reader, remarks["u-friend"])
        assertEquals("5530574206/11.12", label.primary)
        assertEquals("Alvaro · @5530574206", label.secondary)
        assertEquals("Alvaro", messageReaderLabel(reader, null).primary)
    }

    @Test
    fun notificationSender_usesRemark_butSystemMessagesStayWithoutSender() {
        val message = NotificationMessage(roomId = "r", roomType = "group", chatName = "G", senderName = "Alvaro", text = "hola", senderId = "u-friend")
        assertEquals("5530574206/11.12", message.displaySenderName(remarks))
        assertEquals("Alvaro", message.copy(senderId = "u-other").displaySenderName(remarks))
        val system = message.copy(senderName = "", messageType = "system")
        assertEquals("", system.displaySenderName(remarks))
    }

    @Test
    fun remarkMap_trimsAndIgnoresBlank() {
        val map =
            listOf(
                Contact(userId = "a", accountName = "a", displayName = "A", remark = "  备注A "),
                Contact(userId = "b", accountName = "b", displayName = "B", remark = "  "),
                Contact(userId = "c", accountName = "c", displayName = "C"),
            ).friendRemarkMap()
        assertEquals(mapOf("a" to "备注A"), map)
    }

    @Test
    fun appContainer_mirrorsContactsFlow_soRemarkChangesRefresh() =
        runBlocking {
            val contacts = FakeContacts()
            AppContainer(
                environment = RedCodeEnvironment.localEmulator(),
                contactsRepositoryOverride = contacts,
            )
            contacts.state.value = listOf(Contact(userId = "u-friend", accountName = "x", displayName = "Alvaro", remark = "旧备注"))
            withTimeout(5_000) { FriendRemarks.flow.first { it["u-friend"] == "旧备注" } }

            // 改备注
            contacts.state.value = listOf(Contact(userId = "u-friend", accountName = "x", displayName = "Alvaro", remark = "新备注"))
            withTimeout(5_000) { FriendRemarks.flow.first { it["u-friend"] == "新备注" } }
            assertEquals("新备注", friendAwareSenderName("u-friend", "Alvaro"))

            // 删好友
            contacts.state.value = emptyList()
            withTimeout(5_000) { FriendRemarks.flow.first { it.isEmpty() } }
            assertNull(FriendRemarks.current["u-friend"])
            assertEquals("Alvaro", friendAwareSenderName("u-friend", "Alvaro"))
            assertFalse(FriendRemarks.current.containsKey("u-friend"))
        }

    private class FakeContacts : ContactsRepository {
        val state = MutableStateFlow<List<Contact>>(emptyList())
        override val contacts = state

        override suspend fun search(query: String): List<Contact> = emptyList()

        override suspend fun addLocalContact(contact: Contact) = Unit
    }
}
