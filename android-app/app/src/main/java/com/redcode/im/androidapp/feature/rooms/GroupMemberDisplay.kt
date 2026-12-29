package com.redcode.im.androidapp.feature.rooms

import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.GroupMemberProfilePrivacy
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.core.model.friendRemarkMap
import com.redcode.im.androidapp.core.model.shortUserId

/**
 * 群管理成员列表/选成员界面的显示名（与桌面/iOS 统一）：
 * - 主名：当前用户给该成员的好友备注 > 昵称 > 账号(username) > userId；
 *   「群成员资料仅群主/管理员可见」开启时为 备注 > 昵称 > userId 前 8 位（不以账号作主名）；
 * - 副名（区分同名）：主名是备注时「昵称 · @账号」（昵称为空或与备注相同只显示 @账号）；
 *   主名是昵称时「@账号」；主名就是账号（或 userId）时不显示。
 * 不用于聊天消息发送者名字。
 */
data class GroupMemberLabel(
    val primary: String,
    val secondary: String? = null,
)

fun groupMemberLabel(
    member: RoomMember,
    remark: String?,
    adminOnly: Boolean = GroupMemberProfilePrivacy.adminOnly,
): GroupMemberLabel {
    val cleanRemark = remark?.trim()?.takeIf { it.isNotEmpty() }
    val nickname = member.nickname?.trim()?.takeIf { it.isNotEmpty() }
    val username = member.username.trim().takeIf { it.isNotEmpty() }
    val account = username?.let { "@$it" }
    return when {
        cleanRemark != null -> {
            val parts =
                listOfNotNull(
                    nickname?.takeIf { it != cleanRemark },
                    account?.takeIf { username != cleanRemark },
                )
            GroupMemberLabel(cleanRemark, parts.joinToString(" · ").ifEmpty { null })
        }
        nickname != null -> GroupMemberLabel(nickname, account?.takeIf { username != nickname })
        // 「群成员资料仅群主/管理员可见」开启：昵称为空不以账号作主名，改用 userId 前 8 位；可见账号仍作副名。
        adminOnly -> GroupMemberLabel(shortUserId(member.userId), account)
        username != null -> GroupMemberLabel(username)
        else -> GroupMemberLabel(member.userId)
    }
}

/** 搜索：按备注、昵称、账号与 userId 模糊匹配，忽略大小写并去首尾空格；空关键词全部匹配。 */
fun groupMemberMatches(member: RoomMember, remark: String?, query: String): Boolean {
    val keyword = query.trim().lowercase()
    if (keyword.isEmpty()) return true
    return listOfNotNull(remark, member.nickname, member.username, member.userId)
        .any { it.trim().lowercase().contains(keyword) }
}

/** 好友备注映射（userId -> 备注）；好友数据不可用时为空，显示名自然退化为昵称/账号。 */
fun List<Contact>.groupMemberRemarks(): Map<String, String> = friendRemarkMap()

/**
 * 群成员备注映射：本地联系人（已持久化、改备注即时生效）优先；联系人列表里没有该成员时，
 * 才回落服务端随成员列表返回的 [RoomMember.friendRemark]。联系人里存在但备注为空（用户刚清除）不回落，避免旧值复活。
 */
fun mergeMemberRemarks(contacts: List<Contact>, members: List<RoomMember>): Map<String, String> {
    val local = contacts.friendRemarkMap()
    val knownIds = contacts.mapTo(HashSet()) { it.userId }
    val server =
        members.mapNotNull { member ->
            if (member.userId in knownIds) return@mapNotNull null
            member.friendRemark?.trim()?.takeIf { it.isNotEmpty() }?.let { member.userId to it }
        }.toMap()
    return server + local
}

fun GroupManagementUiState.memberLabel(member: RoomMember): GroupMemberLabel =
    groupMemberLabel(member, memberRemarks[member.userId])

fun GroupManagementUiState.memberMatches(member: RoomMember, query: String): Boolean =
    groupMemberMatches(member, memberRemarks[member.userId], query)

/** 「副名 · 角色」合并为一行小字，任一为空则只显示另一项。 */
internal fun groupMemberSubtitle(label: GroupMemberLabel, role: String?): String? =
    listOfNotNull(label.secondary, role?.takeIf { it.isNotBlank() }).joinToString(" · ").ifEmpty { null }
