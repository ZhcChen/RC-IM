package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.NetworkFailure
import java.time.Instant
import java.time.OffsetDateTime
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

// 019 FR-001～FR-003（`specs/019-messaging-gaps/contracts/deletion-and-privacy.md` 第 1～4 节）：
// 仅自己删除、批量撤回、删除聊天、已归档列表、对方操作记录（peer-events）。

object MessageDeletionEndpoints {
    fun hide(roomId: String) = APIEndpoint(HTTPMethod.POST, "/rooms/$roomId/messages/hide")

    fun recallBatch(roomId: String) = APIEndpoint(HTTPMethod.POST, "/rooms/$roomId/messages/recall-batch")

    fun deleteChat(roomId: String) = APIEndpoint(HTTPMethod.POST, "/chats/$roomId/delete")

    val archivedChats = APIEndpoint(HTTPMethod.GET, "/chats/archived")

    fun peerEvents(roomId: String) = APIEndpoint(HTTPMethod.GET, "/rooms/$roomId/peer-events")

    /** 一次请求最多 100 条（服务端上限）。 */
    const val MAX_BATCH = 100
}

@Serializable
data class MessageIdsRequest(
    @SerialName("message_ids")
    val messageIds: List<String>,
)

@Serializable
data class HideMessagesResponse(
    @SerialName("room_id")
    val roomId: String = "",
    @SerialName("hidden_ids")
    val hiddenIds: List<String> = emptyList(),
    @SerialName("skipped_ids")
    val skippedIds: List<String> = emptyList(),
)

@Serializable
data class RecallSkipped(
    val id: String,
    /** `not_found` / `already_deleted` / `forbidden` / `owner_message`。 */
    val reason: String = "",
)

@Serializable
data class RecallBatchResponse(
    @SerialName("room_id")
    val roomId: String = "",
    @SerialName("recalled_ids")
    val recalledIds: List<String> = emptyList(),
    val skipped: List<RecallSkipped> = emptyList(),
)

@Serializable
data class DeleteChatRequest(
    @SerialName("for_both")
    val forBoth: Boolean = false,
    @SerialName("leave_group")
    val leaveGroup: Boolean = false,
)

@Serializable
data class DeleteChatResponse(
    @SerialName("room_id")
    val roomId: String = "",
    @SerialName("deleted_at")
    val deletedAt: String? = null,
    @SerialName("for_both")
    val forBoth: Boolean = false,
    @SerialName("left_group")
    val leftGroup: Boolean = false,
    @SerialName("deleted_count")
    val deletedCount: Long = 0,
) {
    val deletedAtInstant: Instant?
        get() = deletedAt?.let { raw -> runCatching { OffsetDateTime.parse(raw).toInstant() }.getOrNull() }
}

@Serializable
data class PeerEventItem(
    /** `history_cleared` / `chat_deleted` / `friend_removed`。 */
    val type: String,
    val at: String,
)

@Serializable
data class PeerEventsResponse(
    @SerialName("room_id")
    val roomId: String = "",
    val events: List<PeerEventItem> = emptyList(),
    @SerialName("removed_by_peer")
    val removedByPeer: Boolean = false,
)

/** 对方在私聊里的操作记录（开通 `chat.peer_history_view` 时在时间线插入提示）。 */
enum class PeerEventKind(val wire: String) {
    HistoryCleared("history_cleared"),
    ChatDeleted("chat_deleted"),
    FriendRemoved("friend_removed"),
    ;

    companion object {
        fun fromWire(value: String): PeerEventKind? = entries.firstOrNull { it.wire == value }
    }
}

data class PeerEvent(val kind: PeerEventKind, val at: Instant)

fun PeerEventsResponse.toDomain(): List<PeerEvent> =
    events.mapNotNull { item ->
        val kind = PeerEventKind.fromWire(item.type) ?: return@mapNotNull null
        val at = runCatching { OffsetDateTime.parse(item.at).toInstant() }.getOrNull() ?: return@mapNotNull null
        PeerEvent(kind, at)
    }.sortedBy { it.at }

/** 批量结果：成功的 id 与失败（含跳过）的条数。 */
data class MessageBatchResult(val succeededIds: List<String>, val failedCount: Int)

/** 删除聊天的方式。 */
enum class DeleteChatMode {
    /** 只删自己这边（私聊 / 群聊）。 */
    OnlyMe,

    /** 私聊：同时为对方删除。 */
    ForBoth,

    /** 群聊：退出并删除。 */
    LeaveGroup,
}

/** 019 服务端是否认为本房间是 relay_only（409/40902）：服务端不能删除，客户端只做本地删除。 */
fun Throwable.isMessageRuntimeConflict(): Boolean =
    this is NetworkFailure && (code == 40902 || (statusCode == 409 && code == null))

/** 019：旧服务端没有新接口（404/405）。 */
fun Throwable.isEndpointMissing(): Boolean =
    this is NetworkFailure && code == null && (statusCode == 404 || statusCode == 405)

/** 019 FR-015：对方已注销，发送被拒（403/40306）。 */
fun Throwable.isPeerAccountDeleted(): Boolean = this is NetworkFailure && code == 40306

/** 019 T045：同上，沿 cause 链查找（发送失败会包成 [MessageSendFailure]）。 */
fun Throwable.isPeerAccountDeletedInChain(): Boolean =
    generateSequence(this) { current -> current.cause?.takeIf { it !== current } }.take(8).any { it.isPeerAccountDeleted() }

class HttpMessageDeletionApi(private val apiClient: APIClient) {
    suspend fun hide(roomId: String, messageIds: List<String>, token: String): HideMessagesResponse =
        apiClient.post(MessageDeletionEndpoints.hide(roomId), MessageIdsRequest(messageIds), bearerToken = token)

    suspend fun recallBatch(roomId: String, messageIds: List<String>, token: String): RecallBatchResponse =
        apiClient.post(MessageDeletionEndpoints.recallBatch(roomId), MessageIdsRequest(messageIds), bearerToken = token)

    suspend fun deleteChat(roomId: String, request: DeleteChatRequest, token: String): DeleteChatResponse =
        apiClient.post(MessageDeletionEndpoints.deleteChat(roomId), request, bearerToken = token)

    suspend fun archivedChats(token: String): List<BackendChatSummary> =
        apiClient.get(MessageDeletionEndpoints.archivedChats, bearerToken = token)

    suspend fun peerEvents(roomId: String, token: String): PeerEventsResponse =
        apiClient.get(MessageDeletionEndpoints.peerEvents(roomId), bearerToken = token)
}
