package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.data.emoji.BackendEmojiItem
import com.redcode.im.androidapp.data.emoji.BackendEmojiPack
import com.redcode.im.androidapp.data.emoji.BackendEmojiPackWithItems
import com.redcode.im.androidapp.data.rooms.BackendGroupAdmin
import com.redcode.im.androidapp.data.rooms.BackendGroupAnnouncement
import com.redcode.im.androidapp.data.rooms.BackendGroupDirectoryEntry
import com.redcode.im.androidapp.data.rooms.BackendGroupInvitation
import com.redcode.im.androidapp.data.rooms.BackendGroupInviteApproval
import com.redcode.im.androidapp.data.rooms.BackendGroupMute
import com.redcode.im.androidapp.data.rooms.BackendGroupRule
import com.redcode.im.androidapp.data.rooms.BackendGroupSettings
import com.redcode.im.androidapp.data.rooms.BackendMyMuteInfo
import com.redcode.im.androidapp.data.rooms.BackendReceivedGroupInvitation
import com.redcode.im.androidapp.data.rooms.BackendRoomInfo
import com.redcode.im.androidapp.data.rooms.BackendRoomMember
import com.redcode.im.androidapp.data.rooms.BackendSkippedInvitee
import com.redcode.im.androidapp.data.rooms.RoomAvatarDirectUploadSignature
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 群组与贴纸 DTO 在代码里直接构造（只给必填字段、其余取默认值）时的领域映射：默认值与服务端缺字段时一致，
 * 保证旧服务端 / 部分字段缺失时界面拿到的领域对象合理（群设置默认、成员角色、邀请状态、贴纸排序与 MIME）。
 */
class RoomAndEmojiDtoMappingTest {
    @Test
    fun roomInfoAndMemberDefaults() {
        val room = BackendRoomInfo(id = "r1", name = "Ventas").toDomain()
        assertEquals("r1", room.id)
        assertEquals("Ventas", room.name)
        val member = BackendRoomMember(userId = "u1").toDomain()
        assertEquals("u1", member.userId)
        val withNames = BackendRoomMember(userId = "u2", username = "ana", nickname = "Ana", role = "owner").toDomain()
        assertEquals("u2", withNames.userId)
    }

    @Test
    fun groupSettingsAndMuteDefaults() {
        val settings = BackendGroupSettings(roomId = "r1").toDomain()
        assertEquals("r1", settings.roomId)
        assertEquals(500, settings.maxMembers)
        assertTrue(settings.memberCanInvite)
        assertFalse(settings.globalMuteEnabled)
        val custom = BackendGroupSettings(roomId = "r2", joinApprovalRequired = true, maxMembers = 50, globalMuteEnabled = true, globalMuteReason = "x").toDomain()
        assertTrue(custom.joinApprovalRequired)
        assertEquals(50, custom.maxMembers)
        val noMute = BackendMyMuteInfo().toDomain()
        assertFalse(noMute.isMuted)
        assertTrue(BackendMyMuteInfo(isMuted = true, reason = "spam").toDomain().isMuted)
    }

    @Test
    fun adminsMutesRulesDefaults() {
        val admin = BackendGroupAdmin(id = "a", roomId = "r", adminId = "u", appointedBy = "o").toDomain()
        assertEquals("u", admin.adminId)
        val mute = BackendGroupMute(id = "m", roomId = "r", userId = "u", mutedBy = "o").toDomain()
        assertEquals(24, mute.muteDurationHours)
        assertTrue(mute.isActive)
        val rule = BackendGroupRule(id = "g", roomId = "r", title = "T", content = "C", creatorId = "o").toDomain()
        assertEquals("T", rule.title)
        assertEquals(0, rule.orderIndex)
    }

    @Test
    fun directoryInvitationsApprovalsAnnouncementDefaults() {
        val entry = BackendGroupDirectoryEntry(roomId = "r", name = "Grupo").toDomain()
        assertEquals("r", entry.id)
        assertEquals("Grupo", entry.name)
        val invitation = BackendGroupInvitation(id = "i", roomId = "r", inviterId = "a", inviteeId = "b").toDomain()
        assertEquals("i", invitation.id)
        val received =
            BackendReceivedGroupInvitation(id = "i2", roomId = "r", roomName = "Grupo", inviterId = "a", inviterName = "Ana", inviteeId = "b").toDomain()
        assertEquals("i2", received.id)
        val approval = BackendGroupInviteApproval(id = "p").toDomain()
        assertEquals("p", approval.id)
        val skipped = BackendSkippedInvitee()
        assertEquals("", skipped.userId)
        assertNull(skipped.reason)
        val announcement = BackendGroupAnnouncement(roomId = "r", content = "Hola", createdBy = "a", updatedBy = "a").toDomain()
        assertEquals("Hola", announcement.content)
        val signature = RoomAvatarDirectUploadSignature(url = "https://u")
        assertEquals("PUT", signature.method)
        assertTrue(signature.headers.isEmpty())
    }

    @Test
    fun stickerPackSortsItemsAndFallsBackToPackName() {
        val pack = BackendEmojiPack(id = "p", name = "Caritas")
        val withItems =
            BackendEmojiPackWithItems(
                pack = pack,
                items =
                    listOf(
                        BackendEmojiItem(id = "b", packId = "p", imageUrl = "https://x/b.gif", sortOrder = 2),
                        BackendEmojiItem(id = "a", packId = "p", imageUrl = "", imageObjectKey = "k/a.png", name = "Hola", sortOrder = 1),
                        BackendEmojiItem(id = "c", packId = "p", imageUrl = "https://x/c.webp", sortOrder = 3),
                    ),
            ).toDomain(isAdded = true)
        assertEquals(listOf("a", "b", "c"), withItems.items.map { it.id })
        assertEquals("Hola", withItems.items[0].label)
        assertEquals("Caritas", withItems.items[1].label)
        assertNull(withItems.items[0].imageUrl)
        assertEquals("k/a.png", withItems.items[0].imageObjectKey)
        assertEquals(listOf("image/png", "image/gif", "image/webp"), withItems.items.map { it.mime })
        val summary = pack.toSummary(isAdded = false)
        assertEquals("p", summary.id)
        assertTrue(summary.items.isEmpty())
    }

    @Test
    fun chatDtoDefaultsMapToDomain() {
        val attachment = com.redcode.im.androidapp.data.chat.BackendMessageAttachment(key = "files/a.pdf").toDomain()
        assertEquals("files/a.pdf", attachment.key)
        assertNull(com.redcode.im.androidapp.data.chat.BackendQuotedMessage().toDomainOrNull())
        assertEquals("q", com.redcode.im.androidapp.data.chat.BackendQuotedMessage(id = "q", roomId = "r", senderId = "s").toDomain().id)
        val read = com.redcode.im.androidapp.data.chat.BackendMessageReadInfo(userId = "u", username = "ana", readAt = "2026-11-20T10:00:00Z").toDomain()
        assertEquals("u", read.userId)
        val favorite =
            com.redcode.im.androidapp.data.chat.BackendFavoriteMessage(
                messageId = "m", roomId = "r", senderId = "s", messageCreatedAt = "2026-11-20T10:00:00Z", favoritedAt = "2026-11-20T11:00:00Z",
            ).toDomain()
        assertEquals("m", favorite.messageId)
        val search =
            com.redcode.im.androidapp.data.chat.BackendMessageSearchResult(
                id = "m", roomId = "r", roomName = "Sala", senderId = "s", senderName = "Ana", timestamp = "2026-11-20T10:00:00Z",
            ).toDomain()
        assertEquals("Sala", search.roomName)
        assertEquals(0L, com.redcode.im.androidapp.data.chat.MessageSearchStats().totalResults)
        assertEquals("pedido", com.redcode.im.androidapp.data.chat.BackendTrendingKeyword(keyword = "pedido").toDomain().keyword)
        val meta = com.redcode.im.androidapp.data.chat.ChatEncryptionMetadata(protocol = "mls", version = 1, epoch = 2, senderDeviceId = "d", contentType = "text")
        assertNull(meta.controlMessageId)
        val part = com.redcode.im.androidapp.data.chat.BackendMessagePart(partType = "text", text = "hola").toDomain()
        assertEquals("hola", part.text)
    }

    @Test
    fun roomMemberFriendRemark_decodesAndIsOptional() {
        val json = kotlinx.serialization.json.Json { ignoreUnknownKeys = true }
        val withRemark =
            json.decodeFromString<BackendRoomMember>("""{"user_id":"u1","friend_remark":"  老王 ","avatar_url":"/users/u1/avatar"}""").toDomain()
        assertEquals("老王", withRemark.friendRemark)
        assertEquals("/users/u1/avatar", withRemark.avatarUrl)
        val without = json.decodeFromString<BackendRoomMember>("""{"user_id":"u2"}""").toDomain()
        assertNull(without.friendRemark)
        val blank = json.decodeFromString<BackendRoomMember>("""{"user_id":"u3","friend_remark":"  "}""").toDomain()
        assertNull(blank.friendRemark)
    }
}
