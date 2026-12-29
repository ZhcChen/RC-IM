package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import java.net.URLEncoder

object ChatAPIEndpoint {
    val chats = APIEndpoint(HTTPMethod.GET, "/chats")

    val unreadCounts = APIEndpoint(HTTPMethod.GET, "/unread_counts")

    fun unreadCount(roomId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.GET, "/rooms/$roomId/unread_count")

    fun messages(
        roomId: String,
        limit: Int = 50,
        beforeId: String? = null,
        sinceId: String? = null,
        aroundId: String? = null,
    ): APIEndpoint =
        endpointWithQuery(
            method = HTTPMethod.GET,
            path = "/rooms/$roomId/messages",
            values =
                mapOf(
                    "limit" to limit.coerceIn(1, 200).toString(),
                    "before_id" to beforeId,
                    "since_id" to sinceId,
                    "around_id" to aroundId,
                ),
        )

    /** 017：按房间序号增量同步（`after_seq` 为连续已同步序号，`limit` 默认 100、上限 200）。旧服务端没有该路由（404）。 */
    fun syncMessages(roomId: String, afterSeq: Long, limit: Int = 100): APIEndpoint =
        endpointWithQuery(
            method = HTTPMethod.GET,
            path = "/rooms/$roomId/messages/sync",
            values = mapOf("after_seq" to afterSeq.coerceAtLeast(0).toString(), "limit" to limit.coerceIn(1, 200).toString()),
        )

    /** 本房间全部置顶消息（最近置顶在前，完整消息对象）；旧服务端没有该路由时返回 404。 */
    fun pinnedMessages(roomId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.GET, "/rooms/$roomId/pinned-messages")

    fun sendMessage(roomId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.POST, "/rooms/$roomId/messages")

    fun attachmentSignature(roomId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.POST, "/rooms/$roomId/messages/attachments/signature")

    fun attachmentCommit(roomId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.POST, "/rooms/$roomId/messages/attachments/commit")

    fun attachmentDownload(roomId: String, key: String, expiresInSeconds: Int = 600): APIEndpoint =
        endpointWithQuery(
            method = HTTPMethod.GET,
            path = "/rooms/$roomId/messages/attachments/download",
            values =
                mapOf(
                    "key" to key,
                    "expires_in_seconds" to expiresInSeconds.coerceIn(60, 86_400).toString(),
                ),
        )

    fun markMessagesRead(roomId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.POST, "/rooms/$roomId/messages/read")

    fun pinRoom(roomId: String, pinned: Boolean): APIEndpoint =
        APIEndpoint(if (pinned) HTTPMethod.POST else HTTPMethod.DELETE, "/rooms/$roomId/pin")

    fun updateNotificationSettings(roomId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.POST, "/rooms/$roomId/notification-settings")

    fun deleteMessage(roomId: String, messageId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.DELETE, "/rooms/$roomId/messages/$messageId")

    fun editMessage(roomId: String, messageId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.PATCH, "/rooms/$roomId/messages/$messageId")

    fun pinMessage(roomId: String, messageId: String, pinned: Boolean): APIEndpoint =
        APIEndpoint(if (pinned) HTTPMethod.POST else HTTPMethod.DELETE, "/rooms/$roomId/messages/$messageId/pin")

    fun addReaction(roomId: String, messageId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.POST, "/rooms/$roomId/messages/$messageId/reactions")

    fun messageReactions(roomId: String, messageId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.GET, "/rooms/$roomId/messages/$messageId/reactions")

    fun removeReaction(roomId: String, messageId: String, reactionKey: String): APIEndpoint =
        endpointWithQuery(
            method = HTTPMethod.DELETE,
            path = "/rooms/$roomId/messages/$messageId/reactions",
            values = mapOf("reaction_key" to reactionKey),
        )

    fun archiveChat(roomId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.DELETE, "/chats/$roomId")

    fun restoreChat(roomId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.POST, "/chats/$roomId/restore")

    /** 011 FR-021：会话分组；带 [since] 为增量（含软删除项）。v3 服务端没有该路由（404）。 */
    fun chatFolders(since: String? = null): APIEndpoint =
        endpointWithQuery(method = HTTPMethod.GET, path = "/chat-folders", values = mapOf("since" to since))

    /** 011 FR-028：标为未读（PUT）/ 取消标记（DELETE），均幂等。 */
    fun markedUnread(roomId: String, marked: Boolean): APIEndpoint =
        APIEndpoint(if (marked) HTTPMethod.PUT else HTTPMethod.DELETE, "/rooms/$roomId/marked-unread")

    /** 011 FR-028：全部已读（同时清除全部“标为未读”）。 */
    val readAllRooms = APIEndpoint(HTTPMethod.POST, "/rooms/read-all")

    fun clearMessages(roomId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.DELETE, "/rooms/$roomId/messages")

    fun forwardMessage(roomId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.POST, "/rooms/$roomId/messages/forward")

    /** 已读名单；带 `meta=1` 时服务端返回对象（含 `restricted` 等），旧服务端忽略该参数仍返回数组。 */
    fun messageReads(roomId: String, messageId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.GET, "/rooms/$roomId/messages/$messageId/reads?meta=1")

    fun favoriteMessage(roomId: String, messageId: String, favorite: Boolean): APIEndpoint =
        APIEndpoint(if (favorite) HTTPMethod.POST else HTTPMethod.DELETE, "/rooms/$roomId/messages/$messageId/favorite")

    fun favorites(limit: Int = 50, offset: Int = 0): APIEndpoint =
        endpointWithQuery(
            method = HTTPMethod.GET,
            path = "/messages/favorites",
            values =
                mapOf(
                    "limit" to limit.coerceIn(1, 100).toString(),
                    "offset" to offset.coerceAtLeast(0).toString(),
                ),
        )

    fun searchMessagesGlobal(query: String, roomId: String? = null, limit: Int = 50, offset: Int = 0): APIEndpoint =
        endpointWithQuery(
            method = HTTPMethod.GET,
            path = "/messages/search",
            values =
                mapOf(
                    "query" to query.trim(),
                    "room_id" to roomId,
                    "limit" to limit.coerceIn(1, 100).toString(),
                    "offset" to offset.coerceAtLeast(0).toString(),
                ),
        )

    fun searchSuggestions(prefix: String, limit: Int = 10): APIEndpoint =
        endpointWithQuery(
            method = HTTPMethod.GET,
            path = "/messages/search/suggestions",
            values =
                mapOf(
                    "prefix" to prefix.trim(),
                    "limit" to limit.coerceIn(1, 20).toString(),
                ),
        )

    val trendingKeywords: APIEndpoint =
        APIEndpoint(HTTPMethod.GET, "/messages/search/trending")

    private fun endpointWithQuery(method: HTTPMethod, path: String, values: Map<String, String?>): APIEndpoint =
        APIEndpoint(method, pathWithQuery(path, values))

    private fun pathWithQuery(path: String, values: Map<String, String?>): String {
        val query =
            values.entries
                .filter { (_, value) -> !value.isNullOrBlank() }
                .joinToString("&") { (key, value) ->
                    "${encode(key)}=${encode(value.orEmpty())}"
                }
        return if (query.isBlank()) path else "$path?$query"
    }

    private fun encode(value: String): String =
        URLEncoder.encode(value, Charsets.UTF_8.name())
}
