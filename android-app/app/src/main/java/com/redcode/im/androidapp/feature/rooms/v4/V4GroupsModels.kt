package com.redcode.im.androidapp.feature.rooms.v4

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.GroupMemberProfilePrivacy
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.rooms.CreateGroupInviteLinkRequest
import com.redcode.im.androidapp.data.rooms.GroupInviteLink
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkPreview
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkStatus
import com.redcode.im.androidapp.data.rooms.isInviteLinkEndpointMissing
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.feature.rooms.groupMemberLabel
import com.redcode.im.androidapp.network.NetworkErrorKind
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.network.networkErrorPresentation
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import java.net.URI
import java.text.Normalizer
import java.time.Duration
import java.time.Instant
import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.max

// v4 群组模块（011 T029 Android）的纯逻辑，口径与 iOS `V4GroupsModels.swift` 一致：邀请码解析与状态推导、
// 链接设置校验、加群页状态与错误码映射、权限可见性矩阵、成员排序与显示名（备注优先）、我的群组分栏。
// 视图只负责显示。

// region 邀请链接码与站点

/**
 * 分享站点固定为 `https://www.imchatly.com/g/<code>`（`contracts/api-v4.md` 2026-11-20 定），
 * 识别 `www.imchatly.com` 与 `a.imchatly.com` 两个主机；不用 API 主机拼接。
 */
object V4GroupInviteSite {
    const val SHARE_ORIGIN = "https://www.imchatly.com"
    val HOSTS: Set<String> = setOf("www.imchatly.com", "a.imchatly.com")
    const val PATH_SEGMENT = "g"
}

object V4InviteLinkCode {
    const val LENGTH = 22
    private val pattern = Regex("^[A-Za-z0-9_-]{22}$")

    fun isValid(value: String): Boolean = pattern.matches(value)

    /**
     * 从链接里取邀请码：协议可省略（只接受 http / https），主机必须是 [V4GroupInviteSite.HOSTS] 之一，
     * 路径恰好是 `/g/<code>`（`g` 不区分大小写，可带结尾斜杠、查询与锚点）。其余返回 null。
     */
    fun codeFromUrl(raw: String): String? {
        val text = raw.trim()
        if (text.isEmpty() || text.any { it.isWhitespace() }) return null
        val candidate = if (text.contains("://")) text else "https://$text"
        val uri = runCatching { URI(candidate) }.getOrNull() ?: return null
        val scheme = uri.scheme?.lowercase()
        if (scheme != "https" && scheme != "http") return null
        val host = uri.host?.lowercase()?.trimEnd('.') ?: return null
        if (host !in V4GroupInviteSite.HOSTS) return null
        val segments = (uri.rawPath ?: "").split('/').filter { it.isNotEmpty() }
        if (segments.size != 2 || !segments[0].equals(V4GroupInviteSite.PATH_SEGMENT, ignoreCase = true)) return null
        return segments[1].takeIf(::isValid)
    }

    /** 粘贴 / 扫码内容：纯邀请码，或站点链接。 */
    fun code(raw: String): String? {
        val text = raw.trim()
        if (text.isEmpty()) return null
        if (isValid(text)) return text
        return codeFromUrl(text)
    }

    fun shareUrl(code: String): String = "${V4GroupInviteSite.SHARE_ORIGIN}/${V4GroupInviteSite.PATH_SEGMENT}/$code"

    /** 显示用：去掉协议（原型 `chatly.me/+67mall` 的短形式）。 */
    fun displayUrl(code: String): String = shareUrl(code).substringAfter("://")
}

/** 粘贴内容为群 ID（v3 群二维码 / 按群 ID 加群）时，转到原有按群 ID 加群页。 */
fun v4LooksLikeGroupId(raw: String): Boolean =
    runCatching { java.util.UUID.fromString(raw.trim()).toString().equals(raw.trim(), ignoreCase = true) }.getOrDefault(false)

// endregion

// region 链接状态

enum class V4InviteLinkState(val titleRes: Int) {
    Active(R.string.v4_groups_link_state_active),
    Expired(R.string.v4_groups_link_state_expired),
    Full(R.string.v4_groups_link_state_full),
    Revoked(R.string.v4_groups_link_state_revoked),
    Dissolved(R.string.v4_groups_link_state_dissolved),
    ;

    val isUsable: Boolean get() = this == Active

    companion object {
        /**
         * 推导：群已解散 > 已撤销 > 已过期 > 满员 > 有效。能从字段判断的按字段与当前时间重算（页面停留期间过期也能体现），
         * 其余以服务端状态为准；未知状态保守按“已撤销”处理（不再提供复制分享）。
         */
        fun derive(link: GroupInviteLink, now: Instant): V4InviteLinkState {
            if (link.status == GroupInviteLinkStatus.Dissolved) return Dissolved
            if (link.revokedAt != null || link.status == GroupInviteLinkStatus.Revoked) return Revoked
            link.expiresAt?.let { if (!it.isAfter(now)) return Expired }
            if (link.status == GroupInviteLinkStatus.Expired) return Expired
            link.maxUses?.let { if (link.usedCount >= it) return Full }
            return when (link.status) {
                GroupInviteLinkStatus.Full -> Full
                GroupInviteLinkStatus.Active -> Active
                else -> Revoked
            }
        }
    }
}

object V4InviteLinkFormat {
    /** 有效期一行：永久 / 剩余 X 分钟·小时·天 / 已过期。 */
    fun expiryText(link: GroupInviteLink, now: Instant): String {
        val expiresAt = link.expiresAt ?: return AppText.string(R.string.v4_groups_link_never_expires)
        val remaining = Duration.between(now, expiresAt).seconds
        if (remaining <= 0) return AppText.string(R.string.v4_groups_link_state_expired)
        if (remaining < 3600) return AppText.string(R.string.v4_groups_link_expires_minutes, max(1, ceil(remaining / 60.0).toInt()))
        // 小时 / 天按四舍五入：设备与服务端时钟差几秒时，“7 天”链接不会显示成“8 天”。
        if (remaining < 86_400) return AppText.string(R.string.v4_groups_link_expires_hours, max(1, Math.round(remaining / 3600.0).toInt()))
        return AppText.string(R.string.v4_groups_link_expires_days, max(1, Math.round(remaining / 86_400.0).toInt()))
    }

    /** 使用人数：`N/M 人已使用` 或 `N 人已使用`。 */
    fun usageText(link: GroupInviteLink): String =
        link.maxUses?.let { AppText.string(R.string.v4_groups_link_used_of, link.usedCount, it) }
            ?: AppText.string(R.string.v4_groups_link_used, link.usedCount)
}

// endregion

// region 链接设置

enum class V4InviteExpiryOption(val seconds: Int?, val titleRes: Int) {
    Hour(3600, R.string.v4_groups_expiry_hour),
    Day(86_400, R.string.v4_groups_expiry_day),
    Week(604_800, R.string.v4_groups_expiry_week),
    Month(2_592_000, R.string.v4_groups_expiry_month),
    Never(null, R.string.v4_groups_expiry_never),
    ;

    companion object {
        fun of(seconds: Int?): V4InviteExpiryOption? = entries.firstOrNull { it.seconds == seconds }

        /** 从已有链接的时长（过期时间 - 创建时间）找最接近的选项；永久链接为 [Never]。 */
        fun closest(link: GroupInviteLink): V4InviteExpiryOption {
            val expiresAt = link.expiresAt ?: return Never
            val createdAt = link.createdAt ?: return Never
            val duration = Duration.between(createdAt, expiresAt).seconds.toDouble()
            return entries.filter { it != Never }.minByOrNull { abs(it.seconds!!.toDouble() - duration) } ?: Week
        }
    }
}

data class V4InviteLinkDraft(
    val expiresInSeconds: Int? = V4InviteExpiryOption.Week.seconds,
    val maxUses: Int? = null,
    val requireReview: Boolean = false,
) {
    enum class Problem(val messageRes: Int) {
        ExpiryOutOfRange(R.string.v4_groups_link_error_expiry),
        MaxUsesOutOfRange(R.string.v4_groups_link_error_limit),
        MaxUsesNotNumber(R.string.v4_groups_link_error_limit),
    }

    /** 与服务端同一范围：有效期 60 秒～365 天（null 为永久），人数 1～100000（null 为不限）。 */
    fun validate(): Problem? {
        if (expiresInSeconds != null && expiresInSeconds !in EXPIRY_RANGE) return Problem.ExpiryOutOfRange
        if (maxUses != null && maxUses !in MAX_USES_RANGE) return Problem.MaxUsesOutOfRange
        return null
    }

    /** 群开启入群审批时链接一律需审核（服务端以群设置为准），请求里也带上 true。 */
    fun request(forceReview: Boolean = false): CreateGroupInviteLinkRequest =
        CreateGroupInviteLinkRequest(expiresInSeconds = expiresInSeconds, maxUses = maxUses, requireReview = requireReview || forceReview)

    fun expiryTitle(): String {
        val seconds = expiresInSeconds ?: return AppText.string(R.string.v4_groups_expiry_never)
        V4InviteExpiryOption.of(seconds)?.let { return AppText.string(it.titleRes) }
        return AppText.string(R.string.v4_groups_link_expires_days, max(1, seconds / 86_400))
    }

    fun limitTitle(): String =
        maxUses?.let { AppText.string(R.string.v4_groups_limit_people, it) } ?: AppText.string(R.string.v4_groups_limit_unlimited)

    companion object {
        val EXPIRY_RANGE = 60..31_536_000
        val MAX_USES_RANGE = 1..100_000
        val MAX_USES_PRESETS: List<Int?> = listOf(1, 10, 50, 100, null)

        /** 以现有链接的设置为初值（有效期取最接近的选项）。 */
        fun from(link: GroupInviteLink): V4InviteLinkDraft =
            V4InviteLinkDraft(V4InviteExpiryOption.closest(link).seconds, link.maxUses, link.requireReview)

        /** 自定义人数输入：空为不限；非 ASCII 数字或超出范围给出问题。 */
        fun parseMaxUses(text: String): Result<Int?> {
            val trimmed = text.trim()
            if (trimmed.isEmpty()) return Result.success(null)
            if (!trimmed.all { it in '0'..'9' }) return Result.failure(V4DraftProblemException(Problem.MaxUsesNotNumber))
            val value = trimmed.toIntOrNull() ?: return Result.failure(V4DraftProblemException(Problem.MaxUsesOutOfRange))
            if (value !in MAX_USES_RANGE) return Result.failure(V4DraftProblemException(Problem.MaxUsesOutOfRange))
            return Result.success(value)
        }
    }
}

class V4DraftProblemException(val problem: V4InviteLinkDraft.Problem) : IllegalArgumentException(problem.name)

/** 管理接口错误：50001 超出有效链接数、41003 已撤销的再重置，其余沿用统一文案。 */
fun v4InviteLinkManageError(error: Throwable): String {
    val code = (error as? NetworkFailure)?.code
    if (code == 50001) return AppText.string(R.string.v4_groups_link_error_max)
    if (code == 41003) return AppText.string(R.string.v4_groups_join_revoked_title)
    return v4GenericErrorText(error)
}

/** 网络类错误按类型本地化；服务端文案按已知映射本地化，未知中文文案不直接露出。 */
fun v4GenericErrorText(error: Throwable): String {
    when (error.networkErrorPresentation()?.kind) {
        NetworkErrorKind.Connection -> return AppText.string(R.string.network_unstable)
        NetworkErrorKind.Timeout -> return AppText.string(R.string.network_request_timeout)
        NetworkErrorKind.ServiceUnavailable -> return AppText.string(R.string.service_unavailable)
        null -> Unit
    }
    localizeServerError(error)?.let { return it }
    val localized = localizeServerError(error)
    if (localized != null && localized != error.message) return localized
    return AppText.string(R.string.g2_update_group_settings_failed)
}

// endregion

// region 加群页

/** 邀请链接加入的错误（`POST /invite-links/{code}/join` 与预览）。 */
sealed interface V4InviteJoinError {
    data object AlreadyMember : V4InviteJoinError
    data object Banned : V4InviteJoinError
    data object Expired : V4InviteJoinError
    data object Full : V4InviteJoinError
    data object Revoked : V4InviteJoinError
    data object Dissolved : V4InviteJoinError
    data object GroupFull : V4InviteJoinError
    data object NotFound : V4InviteJoinError
    data object Unsupported : V4InviteJoinError
    data object Offline : V4InviteJoinError
    data object Timeout : V4InviteJoinError
    data object Server : V4InviteJoinError
    data class Other(val text: String) : V4InviteJoinError

    /** 能直接变成页面状态的错误（链接 / 身份状态），其余作为可重试的提示。 */
    val joinState: V4InviteJoinState?
        get() =
            when (this) {
                AlreadyMember -> V4InviteJoinState.Member
                Banned -> V4InviteJoinState.Banned
                Expired -> V4InviteJoinState.Expired
                Full -> V4InviteJoinState.Full
                Revoked -> V4InviteJoinState.Revoked
                Dissolved -> V4InviteJoinState.Dissolved
                GroupFull -> V4InviteJoinState.GroupFull
                else -> null
            }

    val message: String
        get() =
            when (this) {
                AlreadyMember -> AppText.string(R.string.v4_groups_join_member_title)
                Banned -> AppText.string(R.string.v4_groups_join_banned_title)
                Expired -> AppText.string(R.string.v4_groups_join_expired_title)
                Full -> AppText.string(R.string.v4_groups_join_full_title)
                Revoked -> AppText.string(R.string.v4_groups_join_revoked_title)
                Dissolved -> AppText.string(R.string.v4_groups_join_dissolved_title)
                GroupFull -> AppText.string(R.string.v4_groups_join_group_full_title)
                NotFound -> AppText.string(R.string.v4_groups_join_not_found_title)
                Unsupported -> AppText.string(R.string.v4_groups_join_unsupported)
                Offline -> AppText.string(R.string.network_unstable)
                Timeout -> AppText.string(R.string.network_request_timeout)
                Server -> AppText.string(R.string.service_unavailable)
                is Other -> text
            }

    companion object {
        /**
         * 错误码 → 本地化分类：40903 已在群内、40304 封禁、41001 过期、41002 满员、41003 已撤销、41004 已解散，
         * 42201 群人数达到全局上限，其余 404 为链接不存在；没有业务码的 404 / 405 / 403 为旧服务端没有该接口。
         */
        fun classify(error: Throwable): V4InviteJoinError {
            val failure = generateSequence(error) { it.cause }.take(8).filterIsInstance<NetworkFailure>().firstOrNull()
            when (failure?.code) {
                40903 -> return AlreadyMember
                40304 -> return Banned
                41001 -> return Expired
                41002 -> return Full
                41003 -> return Revoked
                41004 -> return Dissolved
                42201 -> return GroupFull
            }
            if (failure != null && failure.isInviteLinkEndpointMissing()) return Unsupported
            when (error.networkErrorPresentation()?.kind) {
                NetworkErrorKind.Connection -> return Offline
                NetworkErrorKind.Timeout -> return Timeout
                NetworkErrorKind.ServiceUnavailable -> return Server
                null -> Unit
            }
            if (failure?.statusCode == 404) return NotFound
            return Other(v4GenericErrorText(error))
        }
    }
}

/** 加群页状态（原型 `group-join/<code>`）。 */
enum class V4InviteJoinState(private val stem: String) {
    /** 无需审核，可直接加入。 */
    CanJoin("direct"),

    /** 需要审核（链接要求或群开启入群审批），可提交申请。 */
    NeedsReview("review"),

    /** 已提交申请，等待审核。 */
    PendingReview("pending"),

    /** 申请已通过：沿用 `POST /rooms/{id}/join` 入群（T016 语义说明）。 */
    Approved("approved"),
    Member("member"),
    Banned("banned"),
    Expired("expired"),
    Full("full"),
    Revoked("revoked"),
    Dissolved("dissolved"),

    /** 群人数达到全局上限（42201）。 */
    GroupFull("group_full"),
    ;

    enum class Tone { Ok, Info, Wait, Warn, Bad }

    enum class Action { Join, Apply, JoinApproved, OpenChat, None }

    val tone: Tone
        get() =
            when (this) {
                Member, Approved -> Tone.Ok
                CanJoin, NeedsReview -> Tone.Info
                PendingReview -> Tone.Wait
                Full, GroupFull, Expired -> Tone.Warn
                Banned, Revoked, Dissolved -> Tone.Bad
            }

    val icon: Int
        get() =
            when (this) {
                Member, Approved -> R.drawable.v4_ic_check
                CanJoin -> R.drawable.v4_ic_globe
                NeedsReview -> R.drawable.v4_ic_shield
                PendingReview, Expired -> R.drawable.v4_ic_clock
                Full, GroupFull -> R.drawable.v4_ic_users
                Banned -> R.drawable.v4_ic_dp_ban
                Revoked, Dissolved -> R.drawable.v4_ic_link
            }

    val titleRes: Int
        get() =
            when (this) {
                CanJoin -> R.string.v4_groups_join_direct_title
                NeedsReview -> R.string.v4_groups_join_review_title
                PendingReview -> R.string.v4_groups_join_pending_title
                Approved -> R.string.v4_groups_join_approved_title
                Member -> R.string.v4_groups_join_member_title
                Banned -> R.string.v4_groups_join_banned_title
                Expired -> R.string.v4_groups_join_expired_title
                Full -> R.string.v4_groups_join_full_title
                Revoked -> R.string.v4_groups_join_revoked_title
                Dissolved -> R.string.v4_groups_join_dissolved_title
                GroupFull -> R.string.v4_groups_join_group_full_title
            }

    val textRes: Int
        get() =
            when (this) {
                CanJoin -> R.string.v4_groups_join_direct_text
                NeedsReview -> R.string.v4_groups_join_review_text
                PendingReview -> R.string.v4_groups_join_pending_text
                Approved -> R.string.v4_groups_join_approved_text
                Member -> R.string.v4_groups_join_member_text
                Banned -> R.string.v4_groups_join_banned_text
                Expired -> R.string.v4_groups_join_expired_text
                Full -> R.string.v4_groups_join_full_text
                Revoked -> R.string.v4_groups_join_revoked_text
                Dissolved -> R.string.v4_groups_join_dissolved_text
                GroupFull -> R.string.v4_groups_join_group_full_text
            }

    val action: Action
        get() =
            when (this) {
                CanJoin -> Action.Join
                NeedsReview -> Action.Apply
                Approved -> Action.JoinApproved
                Member -> Action.OpenChat
                else -> Action.None
            }

    /** 底部按钮文案（无动作时显示不可用的说明按钮）。 */
    val buttonRes: Int
        get() =
            when (this) {
                CanJoin, Approved -> R.string.v4_groups_join_button
                NeedsReview -> R.string.group_join_apply
                Member -> R.string.group_join_open
                PendingReview -> R.string.v4_groups_join_button_pending
                Full, GroupFull -> R.string.v4_groups_join_button_full
                else -> R.string.v4_groups_join_button_unavailable
            }

    /** 失效链接不再展示群资料（服务端 `room` 为 null）。 */
    val showsRoom: Boolean get() = this != Revoked && this != Expired && this != Dissolved

    val keyStem: String get() = stem

    companion object {
        /** 预览 → 状态：已在群内 > 封禁 > 链接状态 > 待审核 > 审核通过 > 需审核 / 直接加入。 */
        fun from(preview: GroupInviteLinkPreview, approvedRequest: Boolean = false): V4InviteJoinState {
            if (preview.isMember) return Member
            if (preview.isBanned) return Banned
            when (preview.status) {
                GroupInviteLinkStatus.Dissolved -> return Dissolved
                GroupInviteLinkStatus.Revoked, GroupInviteLinkStatus.Unknown -> return Revoked
                GroupInviteLinkStatus.Expired -> return Expired
                GroupInviteLinkStatus.Full -> return Full
                GroupInviteLinkStatus.Active -> Unit
            }
            if (preview.pendingReview) return PendingReview
            if (approvedRequest) return Approved
            return if (preview.requireReview) NeedsReview else CanJoin
        }
    }
}

// endregion

// region 权限可见性矩阵

enum class V4MemberAction { SetAdmin, UnsetAdmin, Mute, Unmute, Remove, Ban }

/**
 * 群资料 / 管理页入口与成员操作的可见性（与 v3 及服务端一致）：
 * - 群主：全部管理入口，任免管理员、转让、解散；不能退出；
 * - 管理员：管理入口（资料、申请、禁言、移出、邀请链接），只能操作普通成员；不能任免管理员、转让、解散；
 * - 成员：只读，`member_can_invite` 开启时可添加成员；邀请链接只有群主 / 管理员可管理。
 */
data class V4GroupPermissions(
    val role: GroupMemberRole,
    val memberCanInvite: Boolean = false,
    /** 服务端支持邀请链接接口（v3 服务端 404/405 时为 false）。 */
    val inviteLinksSupported: Boolean = true,
) {
    val canManage: Boolean get() = role.isManager
    val canAddMembers: Boolean get() = canManage || memberCanInvite
    val canManageInviteLinks: Boolean get() = canManage && inviteLinksSupported
    val canReviewRequests: Boolean get() = canManage
    val canEditInfo: Boolean get() = canManage
    val canAppointAdmins: Boolean get() = role == GroupMemberRole.Owner
    val canTransfer: Boolean get() = role == GroupMemberRole.Owner
    val canDissolve: Boolean get() = role == GroupMemberRole.Owner
    val canLeave: Boolean get() = role != GroupMemberRole.Owner

    /** 清空聊天记录（为所有人清空）：只有群主，且服务端保存消息（与聊天页 `resolveClearHistoryPermission` 一致）。 */
    fun canClearHistory(serverStoresMessages: Boolean): Boolean = role == GroupMemberRole.Owner && serverStoresMessages

    /**
     * 对某成员可做的管理操作（顺序即菜单顺序）。群主可操作除自己外的所有人；管理员只能操作普通成员；
     * 禁言只对普通成员（服务端不允许禁言群主 / 管理员）；任免管理员只有群主。
     */
    fun memberActions(targetRole: GroupMemberRole, isSelf: Boolean, isMuted: Boolean): List<V4MemberAction> {
        if (isSelf || targetRole == GroupMemberRole.Owner) return emptyList()
        val canAct =
            when (role) {
                GroupMemberRole.Owner -> true
                GroupMemberRole.Admin -> targetRole == GroupMemberRole.Member
                GroupMemberRole.Member -> false
            }
        if (!canAct) return emptyList()
        return buildList {
            if (canAppointAdmins) add(if (targetRole == GroupMemberRole.Admin) V4MemberAction.UnsetAdmin else V4MemberAction.SetAdmin)
            if (targetRole != GroupMemberRole.Admin) add(if (isMuted) V4MemberAction.Unmute else V4MemberAction.Mute)
            add(V4MemberAction.Remove)
            // 服务端只允许封禁普通成员（不能封禁群主 / 管理员），与移除、禁言同一套操作人权限。
            if (targetRole == GroupMemberRole.Member) add(V4MemberAction.Ban)
        }
    }

    companion object {
        /** 当前用户在群里的角色：群主以 room.ownerId 为准，管理员以管理员列表或成员角色为准。 */
        fun viewerRole(currentUserId: String, room: RoomInfo?, adminIds: Set<String>, members: List<RoomMember>): GroupMemberRole =
            when {
                currentUserId.isNotBlank() && currentUserId == room?.ownerId -> GroupMemberRole.Owner
                currentUserId in adminIds -> GroupMemberRole.Admin
                else -> GroupMemberRole.fromWire(members.firstOrNull { it.userId == currentUserId }?.role)
            }
    }
}

/** 禁言时长（小时；0 = 永久），与 iOS 一致：1 小时 / 1 天 / 7 天 / 30 天 / 永久。 */
val V4_MUTE_HOURS: List<Int> = listOf(1, 24, 168, 720, 0)

fun v4MuteDurationLabel(hours: Int): String =
    when (hours) {
        0 -> AppText.string(R.string.v4_groups_mute_forever)
        1 -> AppText.string(R.string.v4_groups_expiry_hour)
        24 -> AppText.string(R.string.v4_groups_expiry_day)
        168 -> AppText.string(R.string.v4_groups_expiry_week)
        720 -> AppText.string(R.string.v4_groups_expiry_month)
        else -> AppText.string(R.string.v4_groups_link_expires_hours, hours)
    }

// endregion

// region 成员行

data class V4GroupMemberRow(
    val userId: String,
    /** 备注 > 昵称 > 账号 > userId 前 8 位（资料开关命中时不以账号作主名）。 */
    val title: String,
    /** 主名是备注时的原昵称。 */
    val originalName: String?,
    /** `@账号`；账号为空（群成员资料开关 40305 命中，服务端置空）时为 null。 */
    val handle: String?,
    val role: GroupMemberRole,
    val isMuted: Boolean,
    val isSelf: Boolean,
    val member: RoomMember,
) {
    /** 排序名次：群主 0、管理员 1、自己 2、其他 3（原型 `rank`），同名次按显示名。 */
    val rank: Int
        get() =
            when (role) {
                GroupMemberRole.Owner -> 0
                GroupMemberRole.Admin -> 1
                GroupMemberRole.Member -> if (isSelf) 2 else 3
            }

    companion object {
        fun make(
            member: RoomMember,
            role: GroupMemberRole,
            remark: String?,
            isMuted: Boolean,
            currentUserId: String,
            adminOnly: Boolean = GroupMemberProfilePrivacy.adminOnly,
        ): V4GroupMemberRow {
            val label = groupMemberLabel(member, remark, adminOnly)
            val nickname = member.nickname?.trim()?.takeIf { it.isNotEmpty() }
            val cleanRemark = remark?.trim()?.takeIf { it.isNotEmpty() }
            return V4GroupMemberRow(
                userId = member.userId,
                title = label.primary,
                originalName = nickname?.takeIf { cleanRemark != null && it != cleanRemark },
                handle = member.username.trim().takeIf { it.isNotEmpty() }?.let { "@$it" },
                role = role,
                isMuted = isMuted,
                isSelf = member.userId == currentUserId,
                member = member,
            )
        }

        /** 成员列表：按群主 / 管理员数据校正角色，带禁言标记，排序后返回。 */
        fun rows(
            members: List<RoomMember>,
            ownerId: String?,
            adminIds: Set<String>,
            remarks: Map<String, String>,
            mutedUserIds: Set<String>,
            currentUserId: String,
            adminOnly: Boolean = GroupMemberProfilePrivacy.adminOnly,
        ): List<V4GroupMemberRow> =
            members
                .map { member ->
                    make(
                        member = member,
                        role = com.redcode.im.androidapp.feature.rooms.groupMemberRoleOf(member, ownerId, adminIds),
                        remark = remarks[member.userId],
                        isMuted = member.userId in mutedUserIds,
                        currentUserId = currentUserId,
                        adminOnly = adminOnly,
                    )
                }
                .sortedWith(compareBy<V4GroupMemberRow> { it.rank }.thenBy(V4Text.sortKey) { it.title })

        fun matches(row: V4GroupMemberRow, query: String): Boolean {
            val needle = V4Text.fold(query.trim().removePrefix("@"))
            if (needle.isEmpty()) return true
            return listOfNotNull(row.title, row.originalName, row.handle?.removePrefix("@"), row.member.nickname)
                .any { V4Text.fold(it).contains(needle) }
        }
    }
}

object V4Text {
    /** 去重音、忽略大小写。 */
    fun fold(value: String): String =
        Normalizer.normalize(value, Normalizer.Form.NFD).replace(Regex("\\p{M}+"), "").lowercase()

    val sortKey: Comparator<String> = Comparator { a, b -> fold(a).compareTo(fold(b)) }
}

// endregion

// region 我的群组

data class V4GroupListItem(
    val room: RoomInfo,
    val memberCount: Int?,
    val isOwner: Boolean,
    val isMuted: Boolean = false,
) {
    val id: String get() = room.id
    val name: String get() = room.name

    companion object {
        /** 合并群列表（含群主 ID）与目录（含人数），按名称排序；人数为 0 / 缺失时不显示。 */
        fun items(
            rooms: List<RoomInfo>,
            directory: List<RoomInfo>,
            currentUserId: String,
            mutedRoomIds: Set<String> = emptySet(),
            /** 群列表 / 目录不带群主时，由 `GET /rooms/{id}` 补齐的群主（roomId -> ownerId）。 */
            owners: Map<String, String> = emptyMap(),
        ): List<V4GroupListItem> {
            val byId = LinkedHashMap<String, V4GroupListItem>()
            directory.forEach { entry ->
                byId[entry.id] = V4GroupListItem(entry, entry.memberCount?.takeIf { it > 0 }, isOwner = false, isMuted = entry.id in mutedRoomIds)
            }
            rooms.forEach { room ->
                val existing = byId[room.id]
                val merged =
                    room.copy(
                        avatarUrl = room.avatarUrl ?: existing?.room?.avatarUrl,
                        avatarObjectKey = room.avatarObjectKey ?: existing?.room?.avatarObjectKey,
                        description = room.description ?: existing?.room?.description,
                    )
                byId[room.id] =
                    V4GroupListItem(
                        room = merged,
                        memberCount = existing?.memberCount ?: room.memberCount?.takeIf { it > 0 },
                        isOwner = currentUserId.isNotBlank() && (room.ownerId ?: owners[room.id]) == currentUserId,
                        isMuted = room.id in mutedRoomIds,
                    )
            }
            return byId.values.sortedWith(compareBy(V4Text.sortKey) { it.name })
        }

        fun filter(items: List<V4GroupListItem>, query: String): List<V4GroupListItem> {
            val needle = V4Text.fold(query.trim())
            if (needle.isEmpty()) return items
            return items.filter { V4Text.fold(it.name).contains(needle) }
        }
    }
}

enum class V4GroupListTab { Joined, Created }

// endregion

// region 建群

object V4CreateGroupRules {
    const val NAME_LIMIT = 64
    const val DESCRIPTION_LIMIT = 255
    const val MEMBER_LIMIT = 200

    enum class Problem(val messageRes: Int) {
        EmptyName(R.string.v4_groups_new_error_name),
        NameTooLong(R.string.v4_groups_new_error_name_long),
        NoMembers(R.string.g2_pick_friend),
    }

    fun validate(name: String, memberCount: Int): Problem? {
        val trimmed = name.trim()
        if (trimmed.isEmpty()) return Problem.EmptyName
        if (trimmed.codePointCount(0, trimmed.length) > NAME_LIMIT) return Problem.NameTooLong
        if (memberCount == 0) return Problem.NoMembers
        return null
    }

    /** 选人页搜索：去重音、忽略大小写，匹配备注 / 昵称 / 账号，忽略前导 `@`。 */
    fun matches(contact: Contact, query: String): Boolean {
        val needle = V4Text.fold(query.trim().removePrefix("@"))
        if (needle.isEmpty()) return true
        return listOfNotNull(contact.remark, contact.displayName, contact.nickname, contact.accountName)
            .any { V4Text.fold(it).contains(needle) }
    }
}

// endregion
