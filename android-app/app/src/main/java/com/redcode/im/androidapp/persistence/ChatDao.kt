package com.redcode.im.androidapp.persistence

import androidx.room.Dao
import androidx.room.Insert
import androidx.room.OnConflictStrategy
import androidx.room.Query
import androidx.room.Transaction
import kotlinx.coroutines.flow.Flow

@Dao
interface ChatDao {
    @Query(
        """
        SELECT * FROM chat_summaries
        WHERE archivedAtMillis IS NULL
        ORDER BY isPinned DESC, updatedAtMillis DESC, title COLLATE NOCASE ASC
        """,
    )
    fun observeSummaries(): Flow<List<ChatSummaryEntity>>

    /** 本机已归档的会话，最近归档在前。 */
    @Query(
        """
        SELECT * FROM chat_summaries
        WHERE archivedAtMillis IS NOT NULL
        ORDER BY archivedAtMillis DESC, title COLLATE NOCASE ASC
        """,
    )
    fun observeArchivedSummaries(): Flow<List<ChatSummaryEntity>>

    @Query("UPDATE chat_summaries SET archivedAtMillis = :archivedAtMillis, isPinned = 0 WHERE roomId = :roomId")
    suspend fun archiveSummary(roomId: String, archivedAtMillis: Long)

    /** 拉取会话列表前清掉未归档的行；已归档的行保留（服务端列表里重新出现的会话会覆盖它）。 */
    @Query("DELETE FROM chat_summaries WHERE archivedAtMillis IS NULL")
    suspend fun clearActiveSummaries()

    @Query(
        """
        SELECT * FROM chat_messages
        WHERE roomId = :roomId
        ORDER BY createdAtMillis ASC, id ASC
        """,
    )
    fun observeMessages(roomId: String): Flow<List<ChatMessageEntity>>

    @Insert(onConflict = OnConflictStrategy.REPLACE)
    suspend fun upsertSummary(summary: ChatSummaryEntity)

    @Insert(onConflict = OnConflictStrategy.REPLACE)
    suspend fun upsertSummaries(summaries: List<ChatSummaryEntity>)

    @Insert(onConflict = OnConflictStrategy.REPLACE)
    suspend fun upsertMessage(message: ChatMessageEntity)

    @Transaction
    suspend fun persistPendingMessage(message: ChatMessageEntity) {
        upsertMessage(message)
    }

    @Insert(onConflict = OnConflictStrategy.REPLACE)
    suspend fun upsertMessages(messages: List<ChatMessageEntity>)

    @Query("SELECT * FROM chat_summaries WHERE roomId = :roomId LIMIT 1")
    suspend fun findSummary(roomId: String): ChatSummaryEntity?

    @Query("SELECT EXISTS(SELECT 1 FROM chat_messages WHERE id = :messageId)")
    suspend fun hasMessage(messageId: String): Boolean

    @Query("SELECT * FROM chat_messages WHERE id = :messageId LIMIT 1")
    suspend fun findMessage(messageId: String): ChatMessageEntity?

    @Query(
        """
        SELECT * FROM chat_messages
        WHERE roomId = :roomId
          AND (
            status IN ('Pending', 'Failed', 'Interrupted')
            OR (
              :latestFetchedAtMillis IS NOT NULL
              AND (
                createdAtMillis > :latestFetchedAtMillis
                OR (createdAtMillis = :latestFetchedAtMillis AND id > :latestFetchedId)
              )
            )
          )
        ORDER BY createdAtMillis ASC, id ASC
        """,
    )
    suspend fun findRefreshProtectedMessages(
        roomId: String,
        latestFetchedAtMillis: Long?,
        latestFetchedId: String?,
    ): List<ChatMessageEntity>

    @Query(
        """
        SELECT * FROM chat_messages
        WHERE roomId = :roomId
          AND isDeleted = 0
          AND (
            text LIKE :pattern ESCAPE '\'
            OR senderName LIKE :pattern ESCAPE '\'
            OR quotedText LIKE :pattern ESCAPE '\'
            OR partsJson LIKE :pattern ESCAPE '\'
          )
        ORDER BY createdAtMillis DESC
        LIMIT :limit
        """,
    )
    suspend fun searchMessages(roomId: String, pattern: String, limit: Int): List<ChatMessageEntity>

    @Query("UPDATE chat_messages SET text = :text WHERE roomId = :roomId AND id = :messageId")
    suspend fun updateMessageText(roomId: String, messageId: String, text: String)

    // 正文被改成不同的内容（本人另一台设备编辑）：旧原文已对不上，清掉；本机编辑的回显正文相同，原文保留。
    @Query("UPDATE chat_messages SET original_text = CASE WHEN text = :text THEN original_text ELSE NULL END, text = :text, isEdited = 1, editedAtMillis = :editedAtMillis WHERE roomId = :roomId AND id = :messageId")
    suspend fun updateMessageEdited(roomId: String, messageId: String, text: String, editedAtMillis: Long?)

    @Query("UPDATE chat_messages SET text = :text, isDeleted = 1, isPinned = 0, pinnedAtMillis = NULL, pinnedBy = NULL WHERE roomId = :roomId AND id = :messageId")
    suspend fun updateMessageDeleted(roomId: String, messageId: String, text: String)

    @Query("UPDATE chat_messages SET text = :text, isDeleted = 1, recalledByAdmin = 1, isPinned = 0, pinnedAtMillis = NULL, pinnedBy = NULL WHERE roomId = :roomId AND id = :messageId")
    suspend fun updateMessageRecalledByAdmin(roomId: String, messageId: String, text: String)

    @Query("UPDATE chat_messages SET status = :status WHERE id = :messageId")
    suspend fun updateMessageStatus(messageId: String, status: String)

    @Query("UPDATE chat_messages SET status = :status WHERE id = :messageId AND roomId = :roomId AND senderId = :senderId AND status = 'Pending'")
    suspend fun updatePendingMessageStatus(messageId: String, roomId: String, senderId: String, status: String): Int

    @Query("UPDATE chat_messages SET status = 'Interrupted' WHERE status = 'Pending' AND id LIKE 'local-%'")
    suspend fun recoverInterruptedMessages(): Int

    @Query("UPDATE chat_messages SET status = 'Pending' WHERE id = :messageId AND status = :expectedStatus")
    suspend fun claimMessageRetry(messageId: String, expectedStatus: String): Int

    @Query("UPDATE chat_messages SET isPinned = :isPinned, pinnedAtMillis = :pinnedAtMillis, pinnedBy = :pinnedBy WHERE roomId = :roomId AND id = :messageId")
    suspend fun updateMessagePin(roomId: String, messageId: String, isPinned: Boolean, pinnedAtMillis: Long?, pinnedBy: String?)

    @Query("UPDATE chat_messages SET reactionsJson = :reactionsJson WHERE roomId = :roomId AND id = :messageId")
    suspend fun updateMessageReactions(roomId: String, messageId: String, reactionsJson: String)

    @Query("DELETE FROM chat_messages WHERE id = :messageId")
    suspend fun deleteMessage(messageId: String)

    /** 019 FR-001：本人“仅自己删除”（含他端 `messages_hidden`）：从本地移除。 */
    @Query("DELETE FROM chat_messages WHERE roomId = :roomId AND id IN (:messageIds)")
    suspend fun deleteMessages(roomId: String, messageIds: List<String>)

    /**
     * 019 撤回 / 管理员撤回：写占位文字与删除原因。[retain] 为真（开通 `msg.view_recalled` 的普通撤回）时把撤回前的正文
     * 存入 `retained_text` 并保留部件；否则清掉部件与原始 JSON，本地不留原文。
     */
    @Query(
        """
        UPDATE chat_messages SET
          retained_text = CASE WHEN :retain = 1 AND isDeleted = 0 THEN text WHEN :retain = 1 THEN retained_text ELSE NULL END,
          partsJson = CASE WHEN :retain = 1 THEN partsJson ELSE '[]' END,
          raw_json = NULL,
          text = :text,
          isDeleted = 1,
          recalledByAdmin = :byAdmin,
          deleted_reason = :reason,
          isPinned = 0, pinnedAtMillis = NULL, pinnedBy = NULL
        WHERE roomId = :roomId AND id = :messageId
        """,
    )
    suspend fun markMessageRemoved(roomId: String, messageId: String, text: String, reason: Int?, byAdmin: Boolean, retain: Boolean)

    /**
     * 019 对方清空 / 为对方删除且本人按权益保留（`room_history_cleared.retained`）：把 [untilMillis] 之前未删除的已发送消息
     * 标为已删除并保留原文，界面按权益显示“对方已清空 / 删除聊天记录”。
     */
    @Query(
        """
        UPDATE chat_messages SET
          retained_text = text, raw_json = NULL, text = :text, isDeleted = 1, deleted_reason = :reason,
          isPinned = 0, pinnedAtMillis = NULL, pinnedBy = NULL
        WHERE roomId = :roomId AND isDeleted = 0 AND status = 'Sent' AND id NOT LIKE 'local-%' AND createdAtMillis <= :untilMillis
        """,
    )
    suspend fun markHistoryRetained(roomId: String, untilMillis: Long, text: String, reason: Int)

    /**
     * 019 FR-012 / T045：本地仍带内容（保留原文、部件或原始 JSON）的已删除消息。调用方按当前权益筛出不允许保留的行再擦除
     * （筛选口径与界面显示共用 `hasUnentitledRetainedContent`，不在 SQL 里重复一份）。
     */
    @Query("SELECT * FROM chat_messages WHERE isDeleted = 1 AND (retained_text IS NOT NULL OR partsJson != '[]' OR raw_json IS NOT NULL)")
    suspend fun findDeletedMessagesWithContent(): List<ChatMessageEntity>

    /** 019 FR-012：擦除指定已删除消息的保留原文、部件与原始 JSON。 */
    @Query("UPDATE chat_messages SET retained_text = NULL, partsJson = '[]', raw_json = NULL WHERE isDeleted = 1 AND id IN (:messageIds)")
    suspend fun wipeRetainedContent(messageIds: List<String>): Int

    /** 019 T045：会话末条是被擦除的消息时，末条预览改为占位（不留原文）。 */
    @Query("UPDATE chat_summaries SET lastMessagePreview = :text WHERE lastMessageId IN (:messageIds)")
    suspend fun resetSummaryPreviews(messageIds: List<String>, text: String): Int

    /**
     * 019 T045 离线对账：重连拉取最新窗口后，删除窗口 [fromMillis, toMillis] 内服务端已不再返回的本地行（离线期间被撤回、
     * 他端仅自己删除、删除聊天等）。本地待发送 / 失败 / 中断与 `local-` 行不动。
     */
    @Query(
        """
        DELETE FROM chat_messages
        WHERE roomId = :roomId
          AND createdAtMillis >= :fromMillis AND createdAtMillis <= :toMillis
          AND status NOT IN ('Pending', 'Failed', 'Interrupted')
          AND id NOT LIKE 'local-%'
          AND id NOT IN (:keepIds)
        """,
    )
    suspend fun deleteMessagesInWindowExcept(roomId: String, fromMillis: Long, toMillis: Long, keepIds: List<String>): Int

    /** 019 FR-003：删除聊天（只删自己这边）：移除 [untilMillis] 之前的本地历史。 */
    @Query("DELETE FROM chat_messages WHERE roomId = :roomId AND createdAtMillis <= :untilMillis AND status NOT IN ('Pending', 'Failed', 'Interrupted')")
    suspend fun deleteMessagesUntil(roomId: String, untilMillis: Long)

    /**
     * 水位线已读：把 [senderId]（本人）在 [roomId] 里、创建时间不晚于 [untilMillis] 的已发送消息全部标为“已被他人读到”。
     * 本地待发送 / 失败消息（`local-` 前缀或非 Sent）不受影响。返回实际变化的行数。
     */
    @Query(
        """
        UPDATE chat_messages SET read_by_others = 1
        WHERE roomId = :roomId
          AND senderId = :senderId
          AND read_by_others = 0
          AND status = 'Sent'
          AND id NOT LIKE 'local-%'
          AND createdAtMillis <= :untilMillis
        """,
    )
    suspend fun markOwnMessagesReadUntil(roomId: String, senderId: String, untilMillis: Long): Int

    /** 本房间已标为“已被他人读到”的消息 id（刷新替换前保留水位推断结果）。 */
    @Query("SELECT id FROM chat_messages WHERE roomId = :roomId AND read_by_others = 1")
    suspend fun readByOthersMessageIds(roomId: String): List<String>

    /** 会话行双勾：各会话最后一条消息里已被他人读到的那些（按会话摘要的 lastMessageId 关联本地消息）。 */
    @Query(
        """
        SELECT m.id FROM chat_messages m
        INNER JOIN chat_summaries s ON s.lastMessageId = m.id
        WHERE m.read_by_others = 1
        """,
    )
    fun observeReadLastMessageIds(): Flow<List<String>>

    /** 已读同时清除“手动标为未读”（011 FR-028：任何已读上报都会清除标记）。 */
    @Query("UPDATE chat_summaries SET unreadCount = 0, markedUnread = 0, unreadMentionCount = 0, firstUnreadMentionMessageId = NULL WHERE roomId = :roomId")
    suspend fun markRead(roomId: String)

    /** 024：未读 @ 数与最早一条未读 @（实时增量 / 水位重算写入）。 */
    @Query("UPDATE chat_summaries SET unreadMentionCount = :count, firstUnreadMentionMessageId = :firstMessageId WHERE roomId = :roomId")
    suspend fun updateMentions(roomId: String, count: Int, firstMessageId: String?)

    @Query("UPDATE chat_summaries SET markedUnread = :marked WHERE roomId = :roomId")
    suspend fun updateMarkedUnread(roomId: String, marked: Boolean)

    @Query("UPDATE chat_summaries SET unreadCount = 0, markedUnread = 0, unreadMentionCount = 0, firstUnreadMentionMessageId = NULL")
    suspend fun markAllRead()

    @Query("UPDATE chat_summaries SET unreadCount = :unreadCount WHERE roomId = :roomId")
    suspend fun updateUnreadCount(roomId: String, unreadCount: Int)

    @Query(
        """
        DELETE FROM chat_messages
        WHERE roomId = :roomId
          AND status NOT IN ('Pending', 'Failed', 'Interrupted')
          AND id NOT IN (
            SELECT id FROM chat_messages
            WHERE roomId = :roomId
              AND status NOT IN ('Pending', 'Failed', 'Interrupted')
            ORDER BY createdAtMillis DESC
            LIMIT :keep
          )
        """,
    )
    suspend fun pruneMessages(roomId: String, keep: Int)

    /** 017：房间内已确认（非待发 / 失败 / 中断）消息数；超过上限才需要裁剪。 */
    @Query("SELECT COUNT(*) FROM chat_messages WHERE roomId = :roomId AND status NOT IN ('Pending', 'Failed', 'Interrupted')")
    suspend fun countConfirmedMessages(roomId: String): Int

    /** 017：裁剪用的排序键（序号优先，见 `orderMessages`），只取必要列。 */
    @Query(
        """
        SELECT id, room_seq AS roomSeq, createdAtMillis FROM chat_messages
        WHERE roomId = :roomId AND status NOT IN ('Pending', 'Failed', 'Interrupted')
        """,
    )
    suspend fun confirmedMessageKeys(roomId: String): List<MessageOrderKey>

    @Query("DELETE FROM chat_messages WHERE roomId = :roomId AND id IN (:ids)")
    suspend fun deleteMessagesByIds(roomId: String, ids: List<String>)

    /** 017：本房间本地已有、序号大于 [after] 的序号（升序），用来把已到的乱序帧并入连续已同步序号。 */
    @Query("SELECT room_seq FROM chat_messages WHERE roomId = :roomId AND room_seq > :after ORDER BY room_seq ASC")
    suspend fun seqsAbove(roomId: String, after: Long): List<Long>

    @Query("SELECT MAX(room_seq) FROM chat_messages WHERE roomId = :roomId")
    suspend fun maxSeq(roomId: String): Long?

    @Query("SELECT * FROM room_sync_state WHERE roomId = :roomId LIMIT 1")
    suspend fun findSyncState(roomId: String): RoomSyncStateEntity?

    @Insert(onConflict = OnConflictStrategy.REPLACE)
    suspend fun upsertSyncState(state: RoomSyncStateEntity)

    @Query("DELETE FROM room_sync_state WHERE roomId = :roomId")
    suspend fun deleteSyncState(roomId: String)

    @Query("DELETE FROM room_sync_state")
    suspend fun clearSyncStates()

    /**
     * 017 积压后只保留最新一页：删除缺口边界 [gapTo] 及以下序号的已确认行，以及没有序号且早于 [beforeMillis] 的已确认行
     * （旧缓存），避免最新一页之上悬着一段与它不连续的旧消息。待发 / 失败 / 中断与本地行不动。
     */
    @Query(
        """
        DELETE FROM chat_messages
        WHERE roomId = :roomId
          AND status NOT IN ('Pending', 'Failed', 'Interrupted')
          AND id NOT LIKE 'local-%'
          AND (room_seq <= :gapTo OR (room_seq IS NULL AND createdAtMillis < :beforeMillis))
        """,
    )
    suspend fun deleteBelowGap(roomId: String, gapTo: Long, beforeMillis: Long): Int

    @Query("DELETE FROM chat_messages")
    suspend fun clearMessages()

    @Query("DELETE FROM chat_summaries")
    suspend fun clearSummaries()

    @Query("DELETE FROM chat_messages WHERE roomId = :roomId")
    suspend fun clearMessages(roomId: String)

    @Query("DELETE FROM chat_summaries WHERE roomId = :roomId")
    suspend fun deleteSummary(roomId: String)

    @Transaction
    suspend fun replaceMessages(roomId: String, messages: List<ChatMessageEntity>, keep: Int) {
        upsertMessages(messages)
        pruneMessages(roomId, keep)
    }

    @Transaction
    suspend fun replaceMessagesForRefresh(roomId: String, messages: List<ChatMessageEntity>) {
        clearMessages(roomId)
        upsertMessages(messages)
    }

    @Transaction
    suspend fun replaceSummaries(summaries: List<ChatSummaryEntity>) {
        clearActiveSummaries()
        upsertSummaries(summaries)
    }

    @Query("DELETE FROM chat_summaries WHERE archivedAtMillis IS NOT NULL")
    suspend fun clearArchivedSummaries()

    /** 019：用服务端已归档列表整体替换本机“已归档”。 */
    @Transaction
    suspend fun replaceArchivedSummaries(summaries: List<ChatSummaryEntity>) {
        clearArchivedSummaries()
        upsertSummaries(summaries)
    }

    @Transaction
    suspend fun clearAll() {
        clearMessages()
        clearSummaries()
        clearSyncStates()
    }

    @Transaction
    suspend fun deleteRoom(roomId: String) {
        clearMessages(roomId)
        deleteSummary(roomId)
        deleteSyncState(roomId)
    }
}

/** [ChatDao.confirmedMessageKeys] 的行：用来在不加载整行的情况下计算裁剪顺序。 */
data class MessageOrderKey(val id: String, val roomSeq: Long?, val createdAtMillis: Long)
