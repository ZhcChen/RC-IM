package com.redcode.im.androidapp.feature.rooms

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.GROUP_MEMBER_PROFILE_RESTRICTED_CODE
import com.redcode.im.androidapp.core.model.GeneralSettings
import com.redcode.im.androidapp.core.model.GroupAdmin
import com.redcode.im.androidapp.core.model.GroupMemberProfilePrivacy
import com.redcode.im.androidapp.core.model.MessageReadInfo
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.core.model.groupSenderDisplayName
import com.redcode.im.androidapp.core.model.memberFallbackDisplayName
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.data.chat.BackendQuotedMessage
import com.redcode.im.androidapp.data.settings.InMemoryGeneralSettingsCacheStore
import com.redcode.im.androidapp.data.settings.RemoteSettingsRepository
import com.redcode.im.androidapp.data.settings.SettingsAPIEndpoint
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.feature.notifications.NotificationMessageParser
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.network.RecordingTransport
import com.redcode.im.androidapp.network.isGroupMemberProfileRestricted
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import com.redcode.im.androidapp.ui.i18n.serverMessageRes
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.buildJsonObject
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

/** 后台开关「群成员资料仅群主/管理员可见」（group_member_profile_admin_only）的 Android 客户端行为。 */
class GroupMemberProfilePrivacyTest {
    private val json = Json { ignoreUnknownKeys = true }

    @Before
    fun resetBefore() = GroupMemberProfilePrivacy.update(false)

    @After
    fun resetAfter() = GroupMemberProfilePrivacy.update(false)

    private val members =
        listOf(
            RoomMember("u-owner", "13800000001", nickname = "Owner", role = "owner"),
            RoomMember("u-admin", "13800000002", nickname = "Admin", role = "admin"),
            RoomMember("u-me", "13800000003", nickname = "Me", role = "member"),
            RoomMember("u-bob-1234567890", "", nickname = "Bob", role = "member"),
            RoomMember("u-friend", "13800000005", nickname = "Friend", role = "member"),
        )
    private val friends = listOf(Contact(userId = "u-friend", accountName = "13800000005", displayName = "Friend"))

    private fun tap(
        target: String,
        viewer: GroupMemberRole = GroupMemberRole.Member,
        adminOnly: Boolean,
        canContactAdmins: Boolean = true,
        currentUserId: String = "u-me",
    ) = resolveGroupMemberTap(
        targetUserId = target,
        currentUserId = currentUserId,
        viewerRole = viewer,
        memberCanContactAdmins = canContactAdmins,
        members = members,
        ownerId = "u-owner",
        friends = friends,
        adminOnly = adminOnly,
    )

    // ── 设置解析 / 缓存 ──

    @Test
    fun generalSettings_switchDefaultsFalseAndParsesTrue() {
        assertFalse(json.decodeFromString<GeneralSettings>("""{"app_name":"X"}""").groupMemberProfileAdminOnly)
        assertTrue(
            json.decodeFromString<GeneralSettings>("""{"app_name":"X","group_member_profile_admin_only":true}""")
                .groupMemberProfileAdminOnly,
        )
    }

    @Test
    fun remoteSettings_refreshPublishesSwitchToSharedStateAndCache() =
        runTest {
            val cache = InMemoryGeneralSettingsCacheStore()
            val transport = RecordingTransport(HttpResponse(200, """{"app_name":"X","group_member_profile_admin_only":true}"""))
            val repository = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), transport), cache)
            assertFalse(GroupMemberProfilePrivacy.adminOnly)

            val settings = repository.refreshGeneralSettings()

            assertTrue(settings.groupMemberProfileAdminOnly)
            assertTrue(GroupMemberProfilePrivacy.adminOnly)
            assertEquals(true, cache.loadGroupMemberProfileAdminOnly())

            // 旧服务端 / 关闭：字段缺省即关闭，一切回到旧行为。
            val off = RecordingTransport(HttpResponse(200, """{"app_name":"X"}"""))
            RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), off), cache).refreshGeneralSettings()
            assertFalse(GroupMemberProfilePrivacy.adminOnly)
            assertEquals(false, cache.loadGroupMemberProfileAdminOnly())
        }

    @Test
    fun remoteSettings_coldStartUsesLastKnownSwitch() {
        val cache = InMemoryGeneralSettingsCacheStore(groupMemberProfileAdminOnly = true)
        val repository =
            RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), RecordingTransport(HttpResponse(500, ""))), cache)
        assertTrue(repository.settings.value.groupMemberProfileAdminOnly)
        assertTrue(GroupMemberProfilePrivacy.adminOnly)
    }

    // ── 点击判定 ──

    @Test
    fun restriction_truthTable() {
        for (adminOnly in listOf(false, true)) {
            for (viewer in GroupMemberRole.values()) {
                for (target in GroupMemberRole.values()) {
                    for (isSelf in listOf(false, true)) {
                        for (isFriend in listOf(false, true)) {
                            val expected = adminOnly && !isSelf && !isFriend && viewer == GroupMemberRole.Member && target == GroupMemberRole.Member
                            assertEquals(
                                "on=$adminOnly viewer=$viewer target=$target self=$isSelf friend=$isFriend",
                                expected,
                                isGroupMemberProfileRestricted(adminOnly, viewer, target, isSelf, isFriend),
                            )
                        }
                    }
                }
            }
        }
    }

    @Test
    fun switchOff_tapResultIdenticalToExistingContactRule() {
        for (viewer in GroupMemberRole.values()) {
            for (canContact in listOf(false, true)) {
                for (target in members.map { it.userId } + "u-left") {
                    val legacy =
                        resolveGroupMemberContact(target, "u-me", viewer, canContact, members, "u-owner", friends = friends)
                    val action = tap(target, viewer, adminOnly = false, canContactAdmins = canContact)
                    assertEquals("viewer=$viewer target=$target", legacy, (action as? GroupMemberTapAction.OpenCard)?.target)
                    if (legacy == null) assertNull(action)
                }
            }
        }
    }

    @Test
    fun switchOn_memberTappingPlainMemberIsRestricted() {
        assertEquals(GroupMemberTapAction.Restricted, tap("u-bob-1234567890", adminOnly = true))
        // 关闭群「可联系管理员」也一样给提示，而不是无反应。
        assertEquals(GroupMemberTapAction.Restricted, tap("u-bob-1234567890", adminOnly = true, canContactAdmins = false))
    }

    @Test
    fun switchOn_ownerAdminFriendSelfBehaveAsBefore() {
        // 群主/管理员：照常弹资料卡。
        assertEquals(GroupMemberRole.Owner, (tap("u-owner", adminOnly = true) as GroupMemberTapAction.OpenCard).target.role)
        assertEquals(GroupMemberRole.Admin, (tap("u-admin", adminOnly = true) as GroupMemberTapAction.OpenCard).target.role)
        // 群开关不允许联系管理员时仍是原来的无反应，而不是受限提示。
        assertNull(tap("u-admin", adminOnly = true, canContactAdmins = false))
        // 好友、自己：不受限，沿用原有判定（普通成员之间无反应）。
        assertNull(tap("u-friend", adminOnly = true))
        assertNull(tap("u-me", adminOnly = true))
    }

    @Test
    fun switchOn_managerViewerIsNotRestricted() {
        for (viewer in listOf(GroupMemberRole.Owner, GroupMemberRole.Admin)) {
            val action = tap("u-bob-1234567890", viewer = viewer, adminOnly = true, currentUserId = "u-admin")
            assertTrue("viewer=$viewer", action is GroupMemberTapAction.OpenCard)
        }
    }

    @Test
    fun managementState_memberTapActionUsesOwnerAndAdminList() {
        val list =
            listOf(
                RoomMember("u-owner", "o", role = "owner"),
                RoomMember("u-admin", "a", role = "member"), // 仅在管理员列表
                RoomMember("u-bob", "", role = "member"),
                RoomMember("u-carol", "", role = "member"),
            )
        val state =
            GroupManagementUiState(
                selectedRoom = RoomInfo(id = "r", name = "g", ownerId = "u-owner"),
                members = list,
                admins = listOf(GroupAdmin(id = "a1", roomId = "r", adminId = "u-admin", appointedBy = "u-owner")),
            )
        assertEquals(GroupMemberTapAction.Restricted, state.memberTapAction(list[3], "u-bob", adminOnly = true))
        assertNull(state.memberTapAction(list[3], "u-bob", adminOnly = false))
        assertTrue(state.memberTapAction(list[3], "u-admin", adminOnly = true) is GroupMemberTapAction.OpenCard)
        assertTrue(state.memberTapAction(list[2], "u-owner", adminOnly = true) is GroupMemberTapAction.OpenCard)
    }

    // ── 账号不渲染 / 昵称为空不回落到账号 ──

    @Test
    fun emptyUsername_isNotRenderedAsAccount() {
        val restricted = RoomMember("u-bob-1234567890", "", nickname = "Bob")
        assertEquals(GroupMemberLabel("Bob", null), groupMemberLabel(restricted, remark = null, adminOnly = true))
        assertEquals(GroupMemberLabel("Bob", null), groupMemberLabel(restricted, remark = null, adminOnly = false))
        // 可见成员（服务端仍下发账号）照常显示 @账号 副名。
        assertEquals(GroupMemberLabel("Admin", "@13800000002"), groupMemberLabel(members[1], remark = null, adminOnly = true))
    }

    @Test
    fun blankNickname_neverFallsBackToUsernameWhenSwitchOn() {
        val noNick = RoomMember("abcdef12-3456-7890", "13800000009", nickname = " ")
        // 关闭：旧行为（账号）。
        assertEquals("13800000009", memberFallbackDisplayName(noNick.nickname, noNick.username, noNick.userId, adminOnly = false))
        assertEquals(GroupMemberLabel("13800000009"), groupMemberLabel(noNick, remark = null, adminOnly = false))
        // 开启：userId 前 8 位。
        assertEquals("abcdef12", memberFallbackDisplayName(noNick.nickname, noNick.username, noNick.userId, adminOnly = true))
        assertEquals(GroupMemberLabel("abcdef12", "@13800000009"), groupMemberLabel(noNick, remark = null, adminOnly = true))
        assertEquals("abcdef12", memberFallbackDisplayName(null, "", "abcdef12-3456-7890", adminOnly = true))

        GroupMemberProfilePrivacy.update(true)
        assertEquals("abcdef12", RoomMember("abcdef12-3456-7890", "13800000009").displayName)
        assertEquals(
            "abcdef12",
            MessageReadInfo(userId = "abcdef12-3456-7890", username = "13800000009", readAt = java.time.Instant.EPOCH).displayName,
        )
        GroupMemberProfilePrivacy.update(false)
        assertEquals("13800000009", RoomMember("abcdef12-3456-7890", "13800000009").displayName)
    }

    @Test
    fun messageSenderName_ignoresSenderUsernameWhenSwitchOn() {
        val message = BackendChatMessage(id = "m1", roomId = "r", senderId = "abcdef12-3456", senderUsername = "13800000009", senderNickname = null)
        val quote = BackendQuotedMessage(id = "q1", roomId = "r", senderId = "abcdef12-3456", senderUsername = "13800000009")
        assertEquals("13800000009", message.toDomain().senderName)
        assertEquals("13800000009", quote.toDomain().senderName)

        GroupMemberProfilePrivacy.update(true)
        assertEquals("abcdef12", message.toDomain().senderName)
        assertEquals("abcdef12", quote.toDomain().senderName)
        assertEquals("Nick", message.copy(senderNickname = "Nick").toDomain().senderName)

        val ws =
            buildJsonObject {
                put("room_id", JsonPrimitive("r"))
                put("sender_id", JsonPrimitive("abcdef12-3456"))
                put("sender_username", JsonPrimitive("13800000009"))
                put("sender_name", JsonPrimitive("13800000009"))
                put("content", JsonPrimitive("hi"))
            }
        assertEquals("abcdef12", NotificationMessageParser.fromWebSocket(ws)?.senderName)
        GroupMemberProfilePrivacy.update(false)
        assertEquals("13800000009", NotificationMessageParser.fromWebSocket(ws)?.senderName)
    }

    @Test
    fun groupSenderDisplayName_overridesCachedUsernameFallbackOnlyWhenSwitchOn() {
        val list = listOf(RoomMember("abcdef12-3456", "", nickname = null), RoomMember("u-nick", "", nickname = "Nick"))
        assertEquals("13800000009", groupSenderDisplayName("abcdef12-3456", "13800000009", list, adminOnly = false))
        assertEquals("abcdef12", groupSenderDisplayName("abcdef12-3456", "13800000009", list, adminOnly = true))
        assertEquals("Nick", groupSenderDisplayName("u-nick", "old", list, adminOnly = true))
        // 已不在成员列表：沿用消息自带名（新数据已在解码时去掉账号回落）。
        assertEquals("Left", groupSenderDisplayName("u-left", "Left", list, adminOnly = true))
    }

    // ── 403 / 40305 ──

    @Test
    fun apiClient_exposesBusinessCodeAnd40305MapsToRestrictedPrompt() =
        runTest {
            val transport =
                RecordingTransport(HttpResponse(403, """{"code":40305,"message":"No tienes permiso para ver el perfil de este miembro"}"""))
            val client = APIClient(RedCodeEnvironment.localEmulator(), transport)
            val error = runCatching { client.get<GeneralSettings>(SettingsAPIEndpoint.general()) }.exceptionOrNull() as NetworkFailure

            assertEquals(403, error.statusCode)
            assertEquals(GROUP_MEMBER_PROFILE_RESTRICTED_CODE, error.code)
            assertTrue(error.isGroupMemberProfileRestricted())
            val prompt = AppText.string(R.string.group_member_profile_restricted)
            assertEquals("无权查看该成员资料", prompt)
            assertEquals(prompt, localizeServerError(error))
            // 好友申请被拒同一错误码：统一同一提示。
            assertEquals(prompt, localizeServerError(NetworkFailure(403, "无权添加该成员为好友", code = 40305)))
        }

    @Test
    fun otherForbiddenErrorsAreNotTreatedAsRestricted() {
        assertFalse(NetworkFailure(403, "只能查看自己或好友的个人资料", code = 40301).isGroupMemberProfileRestricted())
        assertFalse(NetworkFailure(400, "x", code = 40305).isGroupMemberProfileRestricted())
        assertFalse(NetworkFailure(403, "forbidden").isGroupMemberProfileRestricted())
        assertEquals(R.string.group_member_profile_restricted, serverMessageRes("无权查看该成员资料"))
    }
}
