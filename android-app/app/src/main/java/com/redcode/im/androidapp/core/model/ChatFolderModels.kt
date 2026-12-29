package com.redcode.im.androidapp.core.model

import java.time.Instant

/**
 * 服务端会话分组（011 FR-021，`GET /chat-folders`）。位标记与 `specs/011-client-v4/data-model.md` 一致。
 * 本任务（T027 第一部分）只读取并用于筛选会话列表；新建 / 编辑 / 排序属于 T030 的分组管理页。
 */
data class ChatFolder(
    val id: String,
    val name: String,
    val emoji: String? = null,
    val includeTypes: Int = 0,
    val includeRoomIds: Set<String> = emptySet(),
    val excludeFlags: Int = 0,
    val excludeRoomIds: Set<String> = emptySet(),
    val position: Int = 0,
    val createdAt: Instant = Instant.EPOCH,
    val updatedAt: Instant = Instant.EPOCH,
    /** 软删除时间：增量同步里用来移除本地分组，不会出现在界面列表里。 */
    val deletedAt: Instant? = null,
) {
    val isDeleted: Boolean get() = deletedAt != null

    companion object {
        const val INCLUDE_PRIVATE = 1
        const val INCLUDE_GROUP = 2
        const val INCLUDE_UNREAD = 4

        /** 客户：设了好友备注的私聊（规格“未决事项”：沿用原型以备注判断的规则）。 */
        const val INCLUDE_CUSTOMER = 8
        const val INCLUDE_MUTED = 16

        const val EXCLUDE_MUTED = 1
        const val EXCLUDE_READ = 2

        /** 已归档会话不在会话列表里，这一位在列表筛选时没有可排除的对象。 */
        const val EXCLUDE_ARCHIVED = 4
    }
}

/** 会话是否算“未读”：有未读消息，或被手动标为未读（FR-028）。 */
val ChatSummary.hasUnreadMark: Boolean
    get() = unreadCount > 0 || markedUnread

/**
 * 会话是否属于分组（原型 `ChatlyPrefs.match`）：
 * 1. 排除优先：在排除名单里、或命中排除条件（已静音 / 已读）的不显示；
 * 2. 指定会话直接命中；
 * 3. 否则类型条件任一命中即可；没有任何包含条件的空分组不含任何会话。
 *
 * [customerUserIds] 是设了好友备注的用户 id（“客户”类型的判定依据）。
 */
fun ChatFolder.matches(chat: ChatSummary, customerUserIds: Set<String> = emptySet()): Boolean {
    if (chat.roomId in excludeRoomIds) return false
    if (excludeFlags and ChatFolder.EXCLUDE_MUTED != 0 && chat.isMuted) return false
    if (excludeFlags and ChatFolder.EXCLUDE_READ != 0 && !chat.hasUnreadMark) return false
    if (chat.roomId in includeRoomIds) return true
    val isPrivate = chat.roomType == ChatRoomType.Direct
    return (includeTypes and ChatFolder.INCLUDE_PRIVATE != 0 && isPrivate) ||
        (includeTypes and ChatFolder.INCLUDE_GROUP != 0 && chat.roomType == ChatRoomType.Group) ||
        (includeTypes and ChatFolder.INCLUDE_UNREAD != 0 && chat.hasUnreadMark) ||
        (includeTypes and ChatFolder.INCLUDE_CUSTOMER != 0 && isPrivate && chat.friendUserId != null && chat.friendUserId in customerUserIds) ||
        (includeTypes and ChatFolder.INCLUDE_MUTED != 0 && chat.isMuted)
}

/**
 * 合并一次分组拉取结果。[full] 为 true（不带 `since` 的全量拉取）时以服务端结果为准；
 * 增量时按 id 合并：服务端 `updated_at` 不早于本地的覆盖本地（冲突以最后写入为准），软删除的移除。
 * 结果只含未删除分组，按 `position`、`created_at`、id 排序。
 */
fun mergeChatFolders(current: List<ChatFolder>, incoming: List<ChatFolder>, full: Boolean): List<ChatFolder> {
    val merged = LinkedHashMap<String, ChatFolder>()
    if (!full) current.forEach { merged[it.id] = it }
    incoming.forEach { folder ->
        val existing = merged[folder.id]
        if (existing == null || !folder.updatedAt.isBefore(existing.updatedAt)) merged[folder.id] = folder
    }
    return merged.values
        .filterNot { it.isDeleted }
        .sortedWith(compareBy<ChatFolder> { it.position }.thenBy { it.createdAt }.thenBy { it.id })
}
