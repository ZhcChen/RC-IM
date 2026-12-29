package com.redcode.im.androidapp.core.model

import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

/** 服务端「同群普通成员不可查看/添加」业务错误码（HTTP 403）。 */
const val GROUP_MEMBER_PROFILE_RESTRICTED_CODE: Int = 40305

/** 昵称为空且开关开启时的回落显示：用户 ID 前 8 位。 */
const val GROUP_MEMBER_SHORT_ID_LENGTH: Int = 8

/**
 * 后台开关 `group_member_profile_admin_only`（`GET /settings/general`）的进程内镜像。
 *
 * 由 [com.redcode.im.androidapp.data.settings.RemoteSettingsRepository] 在冷启动（持久化最后已知值）
 * 与每次成功刷新时写入；DTO → 领域模型的显示名回落与界面入口判定读取它。默认关闭，关闭时行为与旧版一致。
 */
object GroupMemberProfilePrivacy {
    private val state = MutableStateFlow(false)

    val adminOnlyFlow: StateFlow<Boolean> = state.asStateFlow()

    val adminOnly: Boolean
        get() = state.value

    fun update(enabled: Boolean) {
        state.value = enabled
    }
}

fun shortUserId(userId: String): String = userId.trim().take(GROUP_MEMBER_SHORT_ID_LENGTH)

/**
 * 成员/发送者显示名回落：
 * - 开关关闭：昵称 > 账号(username) > userId（旧行为）；
 * - 开关开启：昵称 > userId 前 8 位，**不**回落到账号，避免手机号类账号泄露。
 */
fun memberFallbackDisplayName(
    nickname: String?,
    username: String?,
    userId: String,
    adminOnly: Boolean = GroupMemberProfilePrivacy.adminOnly,
): String {
    if (!nickname.isNullOrBlank()) return nickname
    if (adminOnly) return shortUserId(userId)
    if (!username.isNullOrBlank()) return username
    return userId
}

/**
 * 群聊消息发送者显示名：我的好友备注优先（V23-30，见 [friendAwareSenderName]）；
 * 无备注时开关关闭原样使用消息自带的 [senderName]；
 * 开关开启时若发送者仍在成员列表，按成员当前昵称 > userId 前 8 位显示，
 * 覆盖开关开启前缓存的、以账号回落生成的旧发送者名。
 */
fun groupSenderDisplayName(
    senderId: String,
    senderName: String,
    members: List<RoomMember>,
    adminOnly: Boolean = GroupMemberProfilePrivacy.adminOnly,
    remarks: Map<String, String> = FriendRemarks.current,
): String {
    remarks[senderId]?.trim()?.takeIf { it.isNotEmpty() }?.let { return it }
    if (!adminOnly) return senderName
    val member = members.firstOrNull { it.userId == senderId } ?: return senderName
    return memberFallbackDisplayName(member.nickname, member.username, senderId, adminOnly = true)
}
