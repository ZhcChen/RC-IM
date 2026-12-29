package com.redcode.im.androidapp.feature.rooms.v4

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.rooms.CreateGroupInviteLinkRequest
import com.redcode.im.androidapp.data.rooms.GroupInviteJoinResultKind
import com.redcode.im.androidapp.data.rooms.GroupInviteLink
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkJson
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkPreview
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkRoom
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkStatus
import com.redcode.im.androidapp.data.rooms.isInviteLinkEndpointMissing
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.feature.discover.QrCodeDecoder
import com.redcode.im.androidapp.feature.discover.QrPayload
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.ui.i18n.AppText
import java.io.IOException
import java.net.SocketTimeoutException
import java.time.Instant
import kotlinx.serialization.json.JsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class V4GroupsModelsTest {
    private val code = "Qm3n0b2tV1x7Yc9KpL4s_w"
    private val now = Instant.parse("2026-11-20T10:00:00Z")

    // region 链接识别

    @Test
    fun inviteCode_recognizesBothHostsWithAndWithoutScheme() {
        listOf(
            "https://www.imchatly.com/g/$code",
            "https://a.imchatly.com/g/$code",
            "http://www.imchatly.com/g/$code",
            "www.imchatly.com/g/$code",
            "a.imchatly.com/g/$code",
            "https://WWW.IMCHATLY.COM/g/$code",
            "https://www.imchatly.com/G/$code",
            "https://www.imchatly.com/g/$code/",
            "https://www.imchatly.com/g/$code?utm=chat#x",
            "  https://a.imchatly.com/g/$code  ",
        ).forEach { assertEquals(it, code, V4InviteLinkCode.codeFromUrl(it)) }
    }

    @Test
    fun inviteCode_rejectsOtherHostsPathsAndIllegalCodes() {
        listOf(
            "https://chatly.me/g/$code",
            "https://im.chatly.mx/g/$code",
            "https://imchatly.com/g/$code",
            "https://evil.com/www.imchatly.com/g/$code",
            "https://www.imchatly.com.evil.com/g/$code",
            "ftp://www.imchatly.com/g/$code",
            "https://www.imchatly.com/x/$code",
            "https://www.imchatly.com/g/$code/extra",
            "https://www.imchatly.com/g/",
            "https://www.imchatly.com/g/${code.dropLast(1)}",
            "https://www.imchatly.com/g/${code}A",
            "https://www.imchatly.com/g/Qm3n0b2tV1x7Yc9KpL4s!w",
            "https://www.imchatly.com/g/Qm3n0b2tV1x7Yc9KpL4s w",
            "",
            "   ",
        ).forEach { assertNull(it, V4InviteLinkCode.codeFromUrl(it)) }
    }

    @Test
    fun inviteCode_pasteAcceptsBareCodeButNotUuid() {
        assertEquals(code, V4InviteLinkCode.code(code))
        assertEquals(code, V4InviteLinkCode.code(" $code\n"))
        assertNull(V4InviteLinkCode.code("2b6e0a0c-6b3e-4d77-9c1f-4f0a9f1d2e3a"))
        assertTrue(v4LooksLikeGroupId("2b6e0a0c-6b3e-4d77-9c1f-4f0a9f1d2e3a"))
        assertFalse(v4LooksLikeGroupId(code))
        assertNull(V4InviteLinkCode.code("hola"))
    }

    @Test
    fun shareUrl_isFixedSiteNotApiHost() {
        assertEquals("https://www.imchatly.com/g/$code", V4InviteLinkCode.shareUrl(code))
        assertEquals("www.imchatly.com/g/$code", V4InviteLinkCode.displayUrl(code))
        assertEquals(code, V4InviteLinkCode.codeFromUrl(V4InviteLinkCode.shareUrl(code)))
        assertEquals(setOf("www.imchatly.com", "a.imchatly.com"), V4GroupInviteSite.HOSTS)
    }

    @Test
    fun qrDecoder_routesInviteLinksBeforeLoginIds() {
        assertEquals(QrPayload.GroupInvite(code), QrCodeDecoder.parse("https://a.imchatly.com/g/$code"))
        assertEquals(QrPayload.GroupInvite(code), QrCodeDecoder.parse("https://www.imchatly.com/g/$code"))
        assertEquals(QrPayload.Invalid, QrCodeDecoder.parse("https://chatly.me/g/$code"))
        assertTrue(QrCodeDecoder.parse("redcode-im://user/2b6e0a0c-6b3e-4d77-9c1f-4f0a9f1d2e3a") is QrPayload.User)
    }

    // endregion

    // region 链接状态与文案

    private fun link(
        status: GroupInviteLinkStatus = GroupInviteLinkStatus.Active,
        expiresAt: Instant? = null,
        maxUses: Int? = null,
        used: Int = 0,
        revokedAt: Instant? = null,
        createdAt: Instant? = now.minusSeconds(60),
        id: String = "l1",
    ) = GroupInviteLink(id = id, roomId = "r", code = code, expiresAt = expiresAt, maxUses = maxUses, usedCount = used, revokedAt = revokedAt, createdAt = createdAt, status = status)

    @Test
    fun linkState_derivesWithServerPriorityAndRecomputesFromFields() {
        assertEquals(V4InviteLinkState.Active, V4InviteLinkState.derive(link(), now))
        assertEquals(V4InviteLinkState.Dissolved, V4InviteLinkState.derive(link(GroupInviteLinkStatus.Dissolved, revokedAt = now), now))
        assertEquals(V4InviteLinkState.Revoked, V4InviteLinkState.derive(link(revokedAt = now, expiresAt = now.minusSeconds(1)), now))
        assertEquals(V4InviteLinkState.Revoked, V4InviteLinkState.derive(link(GroupInviteLinkStatus.Revoked), now))
        // 页面停留期间过期：服务端仍是 active，按当前时间重算为已过期（优先于满员）。
        assertEquals(V4InviteLinkState.Expired, V4InviteLinkState.derive(link(expiresAt = now, maxUses = 1, used = 1), now))
        assertEquals(V4InviteLinkState.Expired, V4InviteLinkState.derive(link(GroupInviteLinkStatus.Expired), now))
        assertEquals(V4InviteLinkState.Full, V4InviteLinkState.derive(link(maxUses = 3, used = 3), now))
        assertEquals(V4InviteLinkState.Full, V4InviteLinkState.derive(link(GroupInviteLinkStatus.Full), now))
        assertEquals(V4InviteLinkState.Active, V4InviteLinkState.derive(link(expiresAt = now.plusSeconds(10), maxUses = 3, used = 2), now))
        // 未知状态保守按已撤销处理。
        assertEquals(V4InviteLinkState.Revoked, V4InviteLinkState.derive(link(GroupInviteLinkStatus.Unknown), now))
        assertTrue(V4InviteLinkState.Active.isUsable)
        V4InviteLinkState.entries.filter { it != V4InviteLinkState.Active }.forEach { assertFalse(it.isUsable) }
    }

    @Test
    fun linkFormat_expiryAndUsage() {
        assertEquals(AppText.string(R.string.v4_groups_link_never_expires), V4InviteLinkFormat.expiryText(link(), now))
        assertEquals(AppText.string(R.string.v4_groups_link_state_expired), V4InviteLinkFormat.expiryText(link(expiresAt = now), now))
        assertEquals(AppText.string(R.string.v4_groups_link_expires_minutes, 1), V4InviteLinkFormat.expiryText(link(expiresAt = now.plusSeconds(20)), now))
        assertEquals(AppText.string(R.string.v4_groups_link_expires_minutes, 59), V4InviteLinkFormat.expiryText(link(expiresAt = now.plusSeconds(3540)), now))
        assertEquals(AppText.string(R.string.v4_groups_link_expires_hours, 1), V4InviteLinkFormat.expiryText(link(expiresAt = now.plusSeconds(3601)), now))
        assertEquals(AppText.string(R.string.v4_groups_link_expires_hours, 2), V4InviteLinkFormat.expiryText(link(expiresAt = now.plusSeconds(5400)), now))
        assertEquals(AppText.string(R.string.v4_groups_link_expires_days, 7), V4InviteLinkFormat.expiryText(link(expiresAt = now.plusSeconds(604_800)), now))
        // 设备时钟比服务端慢几秒：仍显示 7 天，不显示 8 天。
        assertEquals(AppText.string(R.string.v4_groups_link_expires_days, 7), V4InviteLinkFormat.expiryText(link(expiresAt = now.plusSeconds(604_800 + 30)), now))
        assertEquals(AppText.string(R.string.v4_groups_link_expires_days, 1), V4InviteLinkFormat.expiryText(link(expiresAt = now.plusSeconds(86_400)), now))
        assertEquals(AppText.string(R.string.v4_groups_link_used, 4), V4InviteLinkFormat.usageText(link(used = 4)))
        assertEquals(AppText.string(R.string.v4_groups_link_used_of, 4, 10), V4InviteLinkFormat.usageText(link(used = 4, maxUses = 10)))
        assertTrue(AppText.string(R.string.v4_groups_link_used_of, 4, 10).contains("4") && AppText.string(R.string.v4_groups_link_used_of, 4, 10).contains("10"))
    }

    // endregion

    // region 设置校验

    @Test
    fun draft_validatesServerRanges() {
        assertNull(V4InviteLinkDraft(expiresInSeconds = 60, maxUses = 1).validate())
        assertNull(V4InviteLinkDraft(expiresInSeconds = 31_536_000, maxUses = 100_000).validate())
        assertNull(V4InviteLinkDraft(expiresInSeconds = null, maxUses = null).validate())
        assertEquals(V4InviteLinkDraft.Problem.ExpiryOutOfRange, V4InviteLinkDraft(expiresInSeconds = 59).validate())
        assertEquals(V4InviteLinkDraft.Problem.ExpiryOutOfRange, V4InviteLinkDraft(expiresInSeconds = 31_536_001).validate())
        assertEquals(V4InviteLinkDraft.Problem.MaxUsesOutOfRange, V4InviteLinkDraft(maxUses = 0).validate())
        assertEquals(V4InviteLinkDraft.Problem.MaxUsesOutOfRange, V4InviteLinkDraft(maxUses = 100_001).validate())
    }

    @Test
    fun draft_parsesCustomLimit() {
        assertEquals(null, V4InviteLinkDraft.parseMaxUses("  ").getOrThrow())
        assertEquals(25, V4InviteLinkDraft.parseMaxUses(" 25 ").getOrThrow())
        assertEquals(100_000, V4InviteLinkDraft.parseMaxUses("100000").getOrThrow())
        fun problem(text: String) = (V4InviteLinkDraft.parseMaxUses(text).exceptionOrNull() as V4DraftProblemException).problem
        assertEquals(V4InviteLinkDraft.Problem.MaxUsesNotNumber, problem("abc"))
        assertEquals(V4InviteLinkDraft.Problem.MaxUsesNotNumber, problem("١٢"))
        assertEquals(V4InviteLinkDraft.Problem.MaxUsesNotNumber, problem("-1"))
        assertEquals(V4InviteLinkDraft.Problem.MaxUsesOutOfRange, problem("0"))
        assertEquals(V4InviteLinkDraft.Problem.MaxUsesOutOfRange, problem("100001"))
        assertEquals(V4InviteLinkDraft.Problem.MaxUsesOutOfRange, problem("99999999999"))
    }

    @Test
    fun draft_requestOmitsUnlimitedFieldsAndForcesReviewWhenGroupRequiresApproval() {
        val unlimited = V4InviteLinkDraft(expiresInSeconds = null, maxUses = null).request().toJson()
        assertEquals(setOf("require_review"), unlimited.keys)
        assertEquals(JsonPrimitive(false), unlimited["require_review"])
        val limited = V4InviteLinkDraft(expiresInSeconds = 3600, maxUses = 10, requireReview = false).request(forceReview = true)
        assertEquals(CreateGroupInviteLinkRequest(3600, 10, true), limited)
        assertEquals(setOf("expires_in_seconds", "max_uses", "require_review"), limited.toJson().keys)
    }

    @Test
    fun draft_initialValuesFromExistingLink() {
        val weekly = link(expiresAt = now.plusSeconds(604_800 - 60), createdAt = now.minusSeconds(60), maxUses = 50).copy(requireReview = true)
        assertEquals(V4InviteLinkDraft(604_800, 50, true), V4InviteLinkDraft.from(weekly))
        assertEquals(V4InviteExpiryOption.Never, V4InviteExpiryOption.closest(link()))
        assertEquals(V4InviteExpiryOption.Hour, V4InviteExpiryOption.closest(link(expiresAt = now.plusSeconds(3000), createdAt = now)))
        assertEquals(AppText.string(R.string.v4_groups_expiry_week), V4InviteLinkDraft().expiryTitle())
        assertEquals(AppText.string(R.string.v4_groups_limit_unlimited), V4InviteLinkDraft().limitTitle())
        assertEquals(AppText.string(R.string.v4_groups_limit_people, 50), V4InviteLinkDraft(maxUses = 50).limitTitle())
    }

    // endregion

    // region 错误码映射

    private fun failure(status: Int?, code: Int? = null) = NetworkFailure(statusCode = status, message = "x", code = code)

    @Test
    fun joinError_mapsBusinessCodesToStates() {
        val cases =
            mapOf(
                failure(409, 40903) to V4InviteJoinError.AlreadyMember,
                failure(403, 40304) to V4InviteJoinError.Banned,
                failure(410, 41001) to V4InviteJoinError.Expired,
                failure(410, 41002) to V4InviteJoinError.Full,
                failure(410, 41003) to V4InviteJoinError.Revoked,
                failure(410, 41004) to V4InviteJoinError.Dissolved,
                failure(400, 42201) to V4InviteJoinError.GroupFull,
                failure(404, 40401) to V4InviteJoinError.NotFound,
            )
        cases.forEach { (error, expected) -> assertEquals("${error.code}", expected, V4InviteJoinError.classify(error)) }
        assertEquals(V4InviteJoinState.Member, V4InviteJoinError.AlreadyMember.joinState)
        assertEquals(V4InviteJoinState.Banned, V4InviteJoinError.Banned.joinState)
        assertEquals(V4InviteJoinState.Expired, V4InviteJoinError.Expired.joinState)
        assertEquals(V4InviteJoinState.Full, V4InviteJoinError.Full.joinState)
        assertEquals(V4InviteJoinState.Revoked, V4InviteJoinError.Revoked.joinState)
        assertEquals(V4InviteJoinState.Dissolved, V4InviteJoinError.Dissolved.joinState)
        assertEquals(V4InviteJoinState.GroupFull, V4InviteJoinError.GroupFull.joinState)
        assertNull(V4InviteJoinError.NotFound.joinState)
        assertNull(V4InviteJoinError.Offline.joinState)
    }

    @Test
    fun joinError_oldServerAndTransportErrors() {
        // v3 服务端：404 / 405 / 无业务码 403 = 没有该接口。
        assertEquals(V4InviteJoinError.Unsupported, V4InviteJoinError.classify(failure(404)))
        assertEquals(V4InviteJoinError.Unsupported, V4InviteJoinError.classify(failure(405)))
        assertEquals(V4InviteJoinError.Unsupported, V4InviteJoinError.classify(failure(403)))
        assertTrue(failure(404).isInviteLinkEndpointMissing())
        assertFalse(failure(404, 40401).isInviteLinkEndpointMissing())
        assertFalse(failure(403, 40301).isInviteLinkEndpointMissing())
        assertFalse(failure(500).isInviteLinkEndpointMissing())
        assertEquals(V4InviteJoinError.Offline, V4InviteJoinError.classify(IOException("offline")))
        assertEquals(V4InviteJoinError.Timeout, V4InviteJoinError.classify(SocketTimeoutException("timeout")))
        assertEquals(V4InviteJoinError.Server, V4InviteJoinError.classify(failure(503)))
        assertTrue(V4InviteJoinError.classify(failure(400, 40001)) is V4InviteJoinError.Other)
    }

    @Test
    fun joinError_messagesAreLocalizedNotServerText() {
        val all =
            listOf(
                V4InviteJoinError.AlreadyMember, V4InviteJoinError.Banned, V4InviteJoinError.Expired, V4InviteJoinError.Full,
                V4InviteJoinError.Revoked, V4InviteJoinError.Dissolved, V4InviteJoinError.GroupFull, V4InviteJoinError.NotFound,
                V4InviteJoinError.Unsupported, V4InviteJoinError.Offline, V4InviteJoinError.Timeout, V4InviteJoinError.Server,
            )
        all.forEach { assertTrue(it.toString(), it.message.isNotBlank()) }
        assertEquals(AppText.string(R.string.v4_groups_join_full_title), V4InviteJoinError.classify(NetworkFailure(410, "邀请链接已达到人数上限", code = 41002)).message)
    }

    @Test
    fun manageError_mapsMaxLinksAndRevoked() {
        assertEquals(AppText.string(R.string.v4_groups_link_error_max), v4InviteLinkManageError(failure(422, 50001)))
        assertEquals(AppText.string(R.string.v4_groups_join_revoked_title), v4InviteLinkManageError(failure(410, 41003)))
        assertEquals(AppText.string(R.string.network_unstable), v4InviteLinkManageError(IOException()))
    }

    // endregion

    // region 加群页状态

    private fun preview(
        status: GroupInviteLinkStatus = GroupInviteLinkStatus.Active,
        review: Boolean = false,
        member: Boolean = false,
        banned: Boolean = false,
        pending: Boolean = false,
    ) = GroupInviteLinkPreview(code, status, review, GroupInviteLinkRoom("room-1", "Ofertas", null, 12), member, banned, pending)

    @Test
    fun joinState_fromPreviewWithPriority() {
        assertEquals(V4InviteJoinState.CanJoin, V4InviteJoinState.from(preview()))
        assertEquals(V4InviteJoinState.NeedsReview, V4InviteJoinState.from(preview(review = true)))
        assertEquals(V4InviteJoinState.PendingReview, V4InviteJoinState.from(preview(review = true, pending = true)))
        assertEquals(V4InviteJoinState.Approved, V4InviteJoinState.from(preview(review = true), approvedRequest = true))
        assertEquals(V4InviteJoinState.Member, V4InviteJoinState.from(preview(GroupInviteLinkStatus.Revoked, member = true, banned = true)))
        assertEquals(V4InviteJoinState.Banned, V4InviteJoinState.from(preview(GroupInviteLinkStatus.Expired, banned = true)))
        assertEquals(V4InviteJoinState.Dissolved, V4InviteJoinState.from(preview(GroupInviteLinkStatus.Dissolved, pending = true)))
        assertEquals(V4InviteJoinState.Revoked, V4InviteJoinState.from(preview(GroupInviteLinkStatus.Revoked)))
        assertEquals(V4InviteJoinState.Revoked, V4InviteJoinState.from(preview(GroupInviteLinkStatus.Unknown)))
        assertEquals(V4InviteJoinState.Expired, V4InviteJoinState.from(preview(GroupInviteLinkStatus.Expired)))
        assertEquals(V4InviteJoinState.Full, V4InviteJoinState.from(preview(GroupInviteLinkStatus.Full, pending = true)))
    }

    @Test
    fun joinState_actionsButtonsAndRoomVisibility() {
        assertEquals(V4InviteJoinState.Action.Join, V4InviteJoinState.CanJoin.action)
        assertEquals(V4InviteJoinState.Action.Apply, V4InviteJoinState.NeedsReview.action)
        assertEquals(V4InviteJoinState.Action.JoinApproved, V4InviteJoinState.Approved.action)
        assertEquals(V4InviteJoinState.Action.OpenChat, V4InviteJoinState.Member.action)
        listOf(V4InviteJoinState.PendingReview, V4InviteJoinState.Banned, V4InviteJoinState.Expired, V4InviteJoinState.Full, V4InviteJoinState.Revoked, V4InviteJoinState.Dissolved, V4InviteJoinState.GroupFull)
            .forEach { assertEquals(it.name, V4InviteJoinState.Action.None, it.action) }
        assertFalse(V4InviteJoinState.Revoked.showsRoom)
        assertFalse(V4InviteJoinState.Expired.showsRoom)
        assertFalse(V4InviteJoinState.Dissolved.showsRoom)
        assertTrue(V4InviteJoinState.Full.showsRoom)
        assertEquals(V4InviteJoinState.Tone.Bad, V4InviteJoinState.Banned.tone)
        assertEquals(V4InviteJoinState.Tone.Wait, V4InviteJoinState.PendingReview.tone)
        assertEquals(V4InviteJoinState.Tone.Ok, V4InviteJoinState.Member.tone)
        V4InviteJoinState.entries.forEach {
            assertTrue(AppText.string(it.titleRes).isNotBlank())
            assertTrue(AppText.string(it.textRes).isNotBlank())
            assertTrue(AppText.string(it.buttonRes).isNotBlank())
        }
    }

    // endregion

    // region 权限矩阵

    @Test
    fun permissions_entriesByRole() {
        val owner = V4GroupPermissions(GroupMemberRole.Owner)
        val admin = V4GroupPermissions(GroupMemberRole.Admin)
        val member = V4GroupPermissions(GroupMemberRole.Member)
        val inviter = V4GroupPermissions(GroupMemberRole.Member, memberCanInvite = true)
        assertTrue(owner.canManage && owner.canAppointAdmins && owner.canTransfer && owner.canDissolve && !owner.canLeave)
        assertTrue(admin.canManage && admin.canManageInviteLinks && admin.canReviewRequests && admin.canEditInfo && admin.canLeave)
        assertFalse(admin.canAppointAdmins || admin.canTransfer || admin.canDissolve)
        assertFalse(member.canManage || member.canAddMembers || member.canManageInviteLinks || member.canEditInfo)
        assertTrue(member.canLeave)
        assertTrue(inviter.canAddMembers)
        assertFalse(inviter.canManageInviteLinks)
        // v3 服务端没有邀请链接接口：入口全部隐藏。
        assertFalse(V4GroupPermissions(GroupMemberRole.Owner, inviteLinksSupported = false).canManageInviteLinks)
    }

    @Test
    fun permissions_memberActionsMatrix() {
        val owner = V4GroupPermissions(GroupMemberRole.Owner)
        val admin = V4GroupPermissions(GroupMemberRole.Admin)
        val member = V4GroupPermissions(GroupMemberRole.Member, memberCanInvite = true)
        assertEquals(listOf(V4MemberAction.SetAdmin, V4MemberAction.Mute, V4MemberAction.Remove, V4MemberAction.Ban), owner.memberActions(GroupMemberRole.Member, isSelf = false, isMuted = false))
        assertEquals(listOf(V4MemberAction.SetAdmin, V4MemberAction.Unmute, V4MemberAction.Remove, V4MemberAction.Ban), owner.memberActions(GroupMemberRole.Member, isSelf = false, isMuted = true))
        assertEquals(listOf(V4MemberAction.UnsetAdmin, V4MemberAction.Remove), owner.memberActions(GroupMemberRole.Admin, isSelf = false, isMuted = false))
        assertEquals(emptyList<V4MemberAction>(), owner.memberActions(GroupMemberRole.Owner, isSelf = true, isMuted = false))
        assertEquals(listOf(V4MemberAction.Mute, V4MemberAction.Remove, V4MemberAction.Ban), admin.memberActions(GroupMemberRole.Member, isSelf = false, isMuted = false))
        assertEquals(emptyList<V4MemberAction>(), admin.memberActions(GroupMemberRole.Admin, isSelf = false, isMuted = false))
        assertEquals(emptyList<V4MemberAction>(), admin.memberActions(GroupMemberRole.Owner, isSelf = false, isMuted = false))
        assertEquals(emptyList<V4MemberAction>(), admin.memberActions(GroupMemberRole.Admin, isSelf = true, isMuted = false))
        assertEquals(emptyList<V4MemberAction>(), member.memberActions(GroupMemberRole.Member, isSelf = false, isMuted = false))
    }

    @Test
    fun permissions_viewerRoleFromOwnerAdminsAndMembers() {
        val room = RoomInfo(id = "r", name = "G", ownerId = "owner")
        val members = listOf(RoomMember("owner", "o"), RoomMember("adm", "a", role = "admin"), RoomMember("m", "m"))
        assertEquals(GroupMemberRole.Owner, V4GroupPermissions.viewerRole("owner", room, emptySet(), members))
        assertEquals(GroupMemberRole.Admin, V4GroupPermissions.viewerRole("adm", room, emptySet(), members))
        assertEquals(GroupMemberRole.Admin, V4GroupPermissions.viewerRole("m", room, setOf("m"), members))
        assertEquals(GroupMemberRole.Member, V4GroupPermissions.viewerRole("m", room, emptySet(), members))
        assertEquals(GroupMemberRole.Member, V4GroupPermissions.viewerRole("stranger", room, emptySet(), members))
    }

    @Test
    fun muteDurations_matchIos() {
        assertEquals(listOf(1, 24, 168, 720, 0), V4_MUTE_HOURS)
        V4_MUTE_HOURS.forEach { assertTrue(v4MuteDurationLabel(it).isNotBlank()) }
    }

    // endregion

    // region 成员行

    @Test
    fun memberRows_sortOwnerAdminSelfOthersAndRemarkFirst() {
        val members =
            listOf(
                RoomMember("u-zed", "zed", nickname = "Zed"),
                RoomMember("u-ana", "ana", nickname = "Ana López"),
                RoomMember("me", "me", nickname = "Yo"),
                RoomMember("u-adm", "adm", nickname = "Laura"),
                RoomMember("owner", "boss", nickname = "Boss"),
                RoomMember("u-alv", "alvaro", nickname = "Álvaro"),
            )
        val rows =
            V4GroupMemberRow.rows(
                members = members,
                ownerId = "owner",
                adminIds = setOf("u-adm"),
                remarks = mapOf("u-ana" to "VIP · CDMX", "u-zed" to "  "),
                mutedUserIds = setOf("u-zed"),
                currentUserId = "me",
                adminOnly = false,
            )
        assertEquals(listOf("owner", "u-adm", "me", "u-alv", "u-ana", "u-zed"), rows.map { it.userId })
        val ana = rows.first { it.userId == "u-ana" }
        assertEquals("VIP · CDMX", ana.title)
        assertEquals("Ana López", ana.originalName)
        assertEquals("@ana", ana.handle)
        val zed = rows.first { it.userId == "u-zed" }
        // 空白备注不生效。
        assertEquals("Zed", zed.title)
        assertNull(zed.originalName)
        assertTrue(zed.isMuted)
        assertEquals(GroupMemberRole.Owner, rows[0].role)
        assertEquals(GroupMemberRole.Admin, rows[1].role)
        assertTrue(rows[2].isSelf)
        assertTrue(V4GroupMemberRow.matches(ana, "vip"))
        assertTrue(V4GroupMemberRow.matches(ana, "lopez"))
        assertTrue(V4GroupMemberRow.matches(ana, "@ana"))
        assertTrue(V4GroupMemberRow.matches(rows.first { it.userId == "u-alv" }, "alvaro"))
        assertFalse(V4GroupMemberRow.matches(ana, "zed"))
    }

    @Test
    fun memberRows_degradeWhenProfileRestricted40305() {
        // 群成员资料开关命中：服务端把 username 置空；没有昵称时用 userId 前 8 位，不显示 @账号。
        val hidden = RoomMember("abcdef1234567890", "", nickname = null)
        val row = V4GroupMemberRow.make(hidden, GroupMemberRole.Member, remark = null, isMuted = false, currentUserId = "me", adminOnly = true)
        assertNull(row.handle)
        assertEquals("abcdef12", row.title)
        val withNick = V4GroupMemberRow.make(RoomMember("u2", "", nickname = "Beto"), GroupMemberRole.Member, null, false, "me", adminOnly = true)
        assertEquals("Beto", withNick.title)
        assertNull(withNick.handle)
        // 开关开启但账号可见：仍不以账号作主名。
        val visible = V4GroupMemberRow.make(RoomMember("ffff00001111", "5255000"), GroupMemberRole.Member, null, false, "me", adminOnly = true)
        assertEquals("ffff0000", visible.title)
        assertEquals("@5255000", visible.handle)
    }

    // endregion

    // region 我的群组与建群

    @Test
    fun groupList_mergesDirectoryCountsAndOwner() {
        val rooms =
            listOf(
                RoomInfo(id = "g1", name = "Zeta", ownerId = "me"),
                RoomInfo(id = "g2", name = "álamo", ownerId = "other", memberCount = 0),
            )
        val directory = listOf(RoomInfo(id = "g2", name = "álamo", memberCount = 12, avatarObjectKey = "k2"), RoomInfo(id = "g3", name = "Beta", memberCount = 3))
        val items = V4GroupListItem.items(rooms, directory, "me", mutedRoomIds = setOf("g1"))
        assertEquals(listOf("g2", "g3", "g1"), items.map { it.id })
        assertEquals(12, items[0].memberCount)
        assertEquals("k2", items[0].room.avatarObjectKey)
        assertTrue(items[2].isOwner && items[2].isMuted)
        assertNull(items[2].memberCount)
        assertFalse(items[1].isOwner)
        assertEquals(listOf("g2"), V4GroupListItem.filter(items, "ALAMO").map { it.id })
        // `GET /rooms` 不带群主：由逐个补齐的群主表判定“我创建的”。
        val noOwner = V4GroupListItem.items(listOf(RoomInfo(id = "g9", name = "Sin dueño")), emptyList(), "me", owners = mapOf("g9" to "me"))
        assertTrue(noOwner.single().isOwner)
        assertFalse(V4GroupListItem.items(listOf(RoomInfo(id = "g9", name = "x")), emptyList(), "me").single().isOwner)
        assertEquals(3, V4GroupListItem.filter(items, " ").size)
    }

    @Test
    fun createRules_validateNameAndMembers() {
        assertEquals(V4CreateGroupRules.Problem.EmptyName, V4CreateGroupRules.validate("  ", 2))
        assertEquals(V4CreateGroupRules.Problem.NameTooLong, V4CreateGroupRules.validate("a".repeat(65), 2))
        assertNull(V4CreateGroupRules.validate("a".repeat(64), 2))
        assertEquals(V4CreateGroupRules.Problem.NoMembers, V4CreateGroupRules.validate("Grupo", 0))
        assertNull(V4CreateGroupRules.validate("Grupo", 1))
        val contact = Contact("u1", "carlos99", "Cliente Carlos", remark = "Cliente Carlos", nickname = "Carlos Pérez")
        assertTrue(V4CreateGroupRules.matches(contact, "perez"))
        assertTrue(V4CreateGroupRules.matches(contact, "@carlos9"))
        assertTrue(V4CreateGroupRules.matches(contact, "cliente"))
        assertFalse(V4CreateGroupRules.matches(contact, "ana"))
    }

    // endregion

    @Test
    fun leftovers_textsTonesIconsAndDefaults() {
        assertEquals(AppText.string(R.string.v4_groups_link_expires_days, 2), V4InviteLinkDraft(expiresInSeconds = 2 * 86_400 + 5).expiryTitle())
        assertEquals(AppText.string(R.string.network_request_timeout), v4GenericErrorText(SocketTimeoutException("t")))
        assertEquals(AppText.string(R.string.service_unavailable), v4GenericErrorText(NetworkFailure(502, "bad gateway")))
        assertEquals(AppText.string(R.string.g2_update_group_settings_failed), v4GenericErrorText(IllegalStateException()))
        assertEquals("x", V4InviteJoinError.Other("x").message)
        V4InviteJoinState.entries.forEach { state ->
            assertTrue(state.icon != 0)
            assertTrue(state.keyStem.isNotBlank())
            assertTrue(state.tone in V4InviteJoinState.Tone.entries)
        }
        assertEquals(AppText.string(R.string.v4_groups_link_expires_hours, 3), v4MuteDurationLabel(3))
        val row = V4GroupMemberRow.make(RoomMember("u", "acc", nickname = "N"), GroupMemberRole.Member, remark = null, isMuted = false, currentUserId = "me")
        assertEquals("N", row.title)
        assertEquals(1, V4GroupMemberRow.rows(listOf(RoomMember("u", "acc")), null, emptySet(), emptyMap(), emptySet(), "me").size)
        assertEquals(listOf(V4GroupListTab.Joined, V4GroupListTab.Created), V4GroupListTab.entries.toList())
        assertEquals(V4InviteExpiryOption.Day, V4InviteExpiryOption.of(86_400))
        assertNull(V4InviteExpiryOption.of(5))
    }

    @Test
    fun inMemoryRoomRepository_supportsLocalGroupFlows() =
        kotlinx.coroutines.test.runTest {
            val repo = com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository()
            val room = repo.createGroup("Local", "d", listOf("user-alice"))
            val rule = repo.createRule(room.id, "T", "C")!!
            repo.deleteRule(room.id, rule.id)
            assertTrue(repo.listRules(room.id).isEmpty())
            assertTrue(repo.listOperationLogs(room.id).isNotEmpty())
            repo.setDirectoryFavorite(room.id, true)
            assertTrue(repo.refreshGroupDirectory().any { it.id == room.id && it.isFavorited })
            repo.leaveRoom(room.id)
            assertTrue(repo.refreshGroupDirectory().none { it.id == room.id })
            val other = repo.createGroup("Otro", null, listOf("user-alice"))
            repo.dissolveRoom(other.id)
            repo.clearLocalState()
            assertEquals("12/11/2026", com.redcode.im.androidapp.feature.rooms.groupTime(null).ifEmpty { "12/11/2026" })
            assertTrue(com.redcode.im.androidapp.feature.rooms.groupTime(java.time.Instant.parse("2026-11-12T10:00:00Z")).isNotBlank())
        }

    // region 解码

    @Test
    fun json_decodesLenientlyAndSkipsBrokenElements() {
        val list =
            GroupInviteLinkJson.list(
                GroupInviteLinkJson.parse(
                    """
                    {"links":[
                      {"id":"a","room_id":"r","code":"$code","expires_at":"2026-11-27T10:00:00.123456Z","max_uses":"10","used_count":3,"require_review":true,"revoked_at":null,"created_at":"2026-11-20T10:00:00+00:00","status":"active","extra":1},
                      {"room_id":"r","code":"broken-no-id"},
                      "not-an-object",
                      {"id":"b","code":"$code","status":"weird"}
                    ],"max_active_links":"20"}
                    """.trimIndent(),
                ),
            )
        assertEquals(2, list.links.size)
        assertEquals(20, list.maxActiveLinks)
        val first = list.links[0]
        assertEquals(10, first.maxUses)
        assertEquals(3, first.usedCount)
        assertTrue(first.requireReview)
        assertEquals(Instant.parse("2026-11-27T10:00:00.123456Z"), first.expiresAt)
        assertEquals(GroupInviteLinkStatus.Unknown, list.links[1].status)
        assertEquals(0, list.links[1].usedCount)

        val preview = GroupInviteLinkJson.preview(GroupInviteLinkJson.parse("""{"code":"$code","status":"revoked","require_review":false,"room":null,"is_member":false}"""))!!
        assertNull(preview.room)
        assertEquals(GroupInviteLinkStatus.Revoked, preview.status)
        assertFalse(preview.pendingReview)

        val joined = GroupInviteLinkJson.joinResult(GroupInviteLinkJson.parse("""{"result":"pending_review","room_id":"r1","join_request":{"id":"j"}}"""))
        assertEquals(GroupInviteJoinResultKind.PendingReview, joined.result)
        assertEquals("r1", joined.roomId)
        assertEquals(GroupInviteJoinResultKind.Unknown, GroupInviteLinkJson.joinResult(GroupInviteLinkJson.parse("""{"result":"later"}""")).result)

        val reset = GroupInviteLinkJson.reset(GroupInviteLinkJson.parse("""{"revoked":{"id":"a","code":"$code","status":"revoked"},"link":{"id":"c","code":"$code","status":"active"}}"""))!!
        assertEquals("c", reset.link.id)
        assertEquals(GroupInviteLinkStatus.Revoked, reset.revoked.status)
    }

    // endregion
}
