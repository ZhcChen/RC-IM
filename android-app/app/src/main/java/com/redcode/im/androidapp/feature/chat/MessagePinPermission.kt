package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.network.NetworkFailure

/** 当前用户在群里的角色；未知或未加载视为普通成员（服务端仍是最终裁决）。 */
enum class GroupMemberRole {
    Owner,
    Admin,
    Member,
    ;

    val isManager: Boolean get() = this != Member

    companion object {
        fun fromWire(role: String?): GroupMemberRole =
            when (role?.trim()?.lowercase()) {
                "owner" -> Owner
                "admin" -> Admin
                else -> Member
            }
    }
}

/**
 * 是否可置顶/取消置顶消息：
 * 群聊中群主、管理员恒可；普通成员仅当群设置 member_can_pin_messages 开启；私聊与收藏夹恒可。
 */
fun canPinMessages(role: GroupMemberRole, roomType: ChatRoomType, memberCanPin: Boolean): Boolean =
    when (roomType) {
        ChatRoomType.Group -> role.isManager || memberCanPin
        ChatRoomType.Direct, ChatRoomType.Favorite -> true
    }

/**
 * 是否可发起投票：仅群聊；群主、管理员恒可；普通成员仅当群设置 member_can_create_polls 开启。
 * 角色/设置未加载时按普通成员且开关关闭处理，即隐藏入口（服务端仍是最终裁决）。
 */
fun canCreatePolls(role: GroupMemberRole, roomType: ChatRoomType, memberCanCreatePolls: Boolean): Boolean =
    when (roomType) {
        ChatRoomType.Group -> role.isManager || memberCanCreatePolls
        ChatRoomType.Direct, ChatRoomType.Favorite -> false
    }

/**
 * 是否可撤回他人消息（菜单“撤回该消息”）：仅群聊且目标不是自己；
 * 群主可撤回任何成员；管理员可撤回普通成员及其他管理员，不能撤回群主（群主未知时保守隐藏）；普通成员不可。
 */
fun canRecallOthersMessage(
    myRole: GroupMemberRole,
    roomType: ChatRoomType,
    targetSenderId: String,
    currentUserId: String,
    ownerId: String?,
): Boolean {
    if (roomType != ChatRoomType.Group) return false
    if (targetSenderId.isBlank() || targetSenderId == currentUserId) return false
    return when (myRole) {
        GroupMemberRole.Owner -> true
        GroupMemberRole.Admin -> !ownerId.isNullOrBlank() && targetSenderId != ownerId
        GroupMemberRole.Member -> false
    }
}

/** 服务端对置顶接口的权限拒绝（HTTP 403 / 业务码 40301）。 */
fun Throwable.isPinPermissionDenied(): Boolean =
    generateSequence(this) { it.cause }.take(8).any {
        (it is NetworkFailure && it.statusCode == 403) || it.message?.contains("40301") == true
    }
