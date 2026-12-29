package com.redcode.im.androidapp.core.model

import java.time.Instant

data class MessageReadInfo(
    val userId: String,
    val username: String,
    val nickname: String? = null,
    val avatarUrl: String? = null,
    val avatarObjectKey: String? = null,
    val readAt: Instant,
    /** 服务端按水位推出的近似时间（`read_at_approximate`）：只表示已读，不显示具体时间。 */
    val readAtApproximate: Boolean = false,
) {
    /** 可显示的已读时间：近似值不显示。 */
    val displayReadAt: Instant? get() = readAt.takeUnless { readAtApproximate }

    val displayName: String = memberFallbackDisplayName(nickname, username, userId)
}

/**
 * 已读名单接口结果（`GET …/reads?meta=1`）。[restricted]：服务端按策略不提供名单
 * （[restrictedReason] 为 `group_too_large`（≥ [memberLimit] 人）或 `message_too_old`（超过 [expireSeconds]）），
 * 此时只显示双勾、名单入口显示“不显示已读名单”提示。旧服务端返回纯数组，恒为 false。
 */
data class MessageReadList(
    val readers: List<MessageReadInfo>,
    val restricted: Boolean = false,
    val restrictedReason: String? = null,
    val memberLimit: Int? = null,
    val expireSeconds: Long? = null,
) {
    /** 名单为空且服务端标记受限：已读详情显示提示而不是“暂无人已读”。 */
    val showsUnavailableHint: Boolean get() = restricted && readers.isEmpty()
}

data class FavoriteMessage(
    val messageId: String,
    val roomId: String,
    val senderId: String,
    val content: String,
    val messageType: String,
    val messageCreatedAt: Instant,
    val favoritedAt: Instant,
)

data class GlobalMessageSearchResult(
    val id: String,
    val roomId: String,
    val roomName: String,
    val senderId: String,
    val senderName: String,
    val content: String,
    val messageType: String,
    val timestamp: Instant,
)

data class MessageSearchSuggestion(
    val suggestion: String,
)

data class TrendingKeyword(
    val keyword: String,
    val frequency: Long,
)
