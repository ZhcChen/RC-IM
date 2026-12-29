package com.redcode.im.androidapp.feature.notifications

/** 会话通知里的一行（MessagingStyle 的一条消息）。[senderName] 为 null 表示我自己（快捷回复）。 */
data class ConversationNotificationLine(
    val senderName: String?,
    val text: String,
    val timestampMillis: Long,
)

/**
 * 011 T050：按会话聚合系统通知。每个会话一条通知（MessagingStyle 展示最近几条），
 * 多个会话由同一组的摘要通知收拢；读完 / 打开会话后撤销该会话并清掉历史。
 * 进程级共享：界面层与 FCM Service 各有一个派发器实例，历史必须共用。
 */
class ConversationNotificationHistory(private val maxLines: Int = MAX_LINES) {
    private val lines = LinkedHashMap<String, MutableList<ConversationNotificationLine>>()

    @Synchronized
    fun append(
        roomId: String,
        line: ConversationNotificationLine,
    ): List<ConversationNotificationLine> {
        val list = lines.getOrPut(roomId) { mutableListOf() }
        list += line
        while (list.size > maxLines) list.removeAt(0)
        return list.toList()
    }

    /** 用系统里仍显示的通知恢复某会话的历史（只在内存历史为空时生效）。 */
    @Synchronized
    fun restore(
        roomId: String,
        restored: List<ConversationNotificationLine>,
    ) {
        if (restored.isEmpty() || lines[roomId]?.isNotEmpty() == true) return
        lines[roomId] = restored.takeLast(maxLines).toMutableList()
    }

    @Synchronized
    fun lines(roomId: String): List<ConversationNotificationLine> = lines[roomId]?.toList().orEmpty()

    /**
     * 015 FR-024：部分已读后只保留仍未读的行（见 [ConversationNotificationTrim.keepUnread]）。
     * 返回裁剪后的行；与原来相同（无需重发通知）时返回 null。会话没有历史时也返回 null。
     */
    @Synchronized
    fun trimToUnread(
        roomId: String,
        unreadCount: Int,
    ): List<ConversationNotificationLine>? {
        val current = lines[roomId] ?: return null
        val kept = ConversationNotificationTrim.keepUnread(current, unreadCount)
        if (kept.size == current.size) return null
        if (kept.isEmpty()) lines.remove(roomId) else lines[roomId] = kept.toMutableList()
        return kept
    }

    /** 撤销会话；返回该会话此前是否有通知。 */
    @Synchronized
    fun remove(roomId: String): Boolean = lines.remove(roomId) != null

    @Synchronized
    fun activeRoomIds(): Set<String> = lines.keys.toSet()

    @Synchronized
    fun clear() = lines.clear()

    companion object {
        const val MAX_LINES = 6
        val shared = ConversationNotificationHistory()
    }
}

/**
 * 015 FR-024：会话部分已读（本机视口已读或他端已读同步）后，系统通知只保留仍未读的消息。
 * 通知行按到达顺序排列，未读的总是最新的那几条：保留最后 [unreadCount] 条他人消息行，以及它们之后的“我”的回复行；
 * 更早的行（已读部分）裁掉。通知行数有上限，行数不超过未读数时原样保留。
 */
object ConversationNotificationTrim {
    fun keepUnread(
        lines: List<ConversationNotificationLine>,
        unreadCount: Int,
    ): List<ConversationNotificationLine> {
        if (unreadCount <= 0) return emptyList()
        var othersSeen = 0
        // 他人行不足未读数：全部仍未读，原样保留。
        var start = 0
        for (index in lines.indices.reversed()) {
            if (lines[index].senderName == null) continue
            othersSeen += 1
            if (othersSeen == unreadCount) {
                start = index
                break
            }
        }
        // 只剩“我”的回复行（他人消息都已读）时整条撤销。
        val kept = lines.subList(start, lines.size)
        return if (kept.none { it.senderName != null }) emptyList() else kept.toList()
    }
}

/**
 * 消息组摘要的判定（纯逻辑）。Android 撤销分组摘要会连带撤销该组全部子通知，所以必须以系统里仍在显示的
 * 子通知为准；系统查询不到（[activeChildIds] 为 null）时退回进程内历史。
 */
object ConversationNotificationGroup {
    fun shouldCancelSummary(
        activeChildIds: Set<Int>?,
        cancelledId: Int,
        historyRoomIds: Set<String>,
    ): Boolean =
        if (activeChildIds != null) {
            (activeChildIds - cancelledId).isEmpty() && historyRoomIds.isEmpty()
        } else {
            historyRoomIds.isEmpty()
        }

    /** 摘要里显示的会话数：系统显示的子通知与内存历史取较大者。 */
    fun summaryCount(
        activeChildIds: Set<Int>?,
        historyRoomIds: Set<String>,
    ): Int = maxOf(activeChildIds?.size ?: 0, historyRoomIds.size)
}

/** 通知 id：会话按 roomId 固定，摘要用常量；群邀请另用一套前缀避免覆盖同群消息。 */
object MessageNotificationIds {
    const val GROUP_KEY = "redcode.messages"
    const val SUMMARY_ID = 0x52430001

    fun forRoom(roomId: String): Int = roomId.hashCode().let { if (it == SUMMARY_ID) it + 1 else it }
}
