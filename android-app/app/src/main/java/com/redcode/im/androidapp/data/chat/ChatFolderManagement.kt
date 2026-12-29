package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.ChatFolder
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.coroutines.flow.StateFlow
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.decodeFromJsonElement

// 会话分组管理（011 FR-021 / T030）：`POST /chat-folders`、`PATCH/DELETE /chat-folders/{id}`、`PUT /chat-folders/order`。
// 读取与增量同步仍走 ChatRepository.refreshChatFolders（T027）。

/** 编辑页草稿（新建与编辑共用）；位标记见 [ChatFolder] 常量。 */
data class ChatFolderDraft(
    val name: String = "",
    val emoji: String? = null,
    val includeTypes: Int = 0,
    val includeRoomIds: List<String> = emptyList(),
    /** 新建默认排除已归档（原型 `folderForm`）。 */
    val excludeFlags: Int = ChatFolder.EXCLUDE_ARCHIVED,
    val excludeRoomIds: List<String> = emptyList(),
) {
    /**
     * 请求体。新建时省略空图标；编辑时 [clearEmoji] 为 true 发 `emoji: null` 清除图标。
     * 名称、图标去首尾空白（服务端同样按去空白后校验）。
     */
    fun toJson(clearEmoji: Boolean = false): JsonObject =
        JsonObject(
            buildMap {
                put("name", JsonPrimitive(name.trim()))
                val icon = emoji?.trim()?.takeIf { it.isNotEmpty() }
                when {
                    icon != null -> put("emoji", JsonPrimitive(icon))
                    clearEmoji -> put("emoji", JsonNull)
                }
                put("include_types", JsonPrimitive(includeTypes))
                put("include_room_ids", JsonArray(includeRoomIds.distinct().map(::JsonPrimitive)))
                put("exclude_flags", JsonPrimitive(excludeFlags))
                put("exclude_room_ids", JsonArray(excludeRoomIds.distinct().map(::JsonPrimitive)))
            },
        )

    companion object {
        fun from(folder: ChatFolder): ChatFolderDraft =
            ChatFolderDraft(
                name = folder.name,
                emoji = folder.emoji,
                includeTypes = folder.includeTypes,
                includeRoomIds = folder.includeRoomIds.toList(),
                excludeFlags = folder.excludeFlags,
                excludeRoomIds = folder.excludeRoomIds.toList(),
            )
    }
}

object ChatFolderEndpoints {
    val create: APIEndpoint get() = APIEndpoint(HTTPMethod.POST, "/chat-folders")

    fun update(id: String): APIEndpoint = APIEndpoint(HTTPMethod.PATCH, "/chat-folders/$id")

    fun delete(id: String): APIEndpoint = APIEndpoint(HTTPMethod.DELETE, "/chat-folders/$id")

    val order: APIEndpoint get() = APIEndpoint(HTTPMethod.PUT, "/chat-folders/order")
}

interface ChatFolderManagementRepository {
    suspend fun create(draft: ChatFolderDraft): ChatFolder

    suspend fun update(id: String, draft: ChatFolderDraft, clearEmoji: Boolean): ChatFolder

    /** 返回软删除后的记录（带 `deleted_at`）。 */
    suspend fun delete(id: String): ChatFolder

    /** 返回全部未删除分组的新顺序。 */
    suspend fun reorder(ids: List<String>): List<ChatFolder>
}

/** 无服务端：当作 v3 服务端没有该接口。 */
object UnavailableChatFolderManagementRepository : ChatFolderManagementRepository {
    private fun missing(): Nothing = throw NetworkFailure(statusCode = 404, message = "HTTP 404")

    override suspend fun create(draft: ChatFolderDraft): ChatFolder = missing()

    override suspend fun update(id: String, draft: ChatFolderDraft, clearEmoji: Boolean): ChatFolder = missing()

    override suspend fun delete(id: String): ChatFolder = missing()

    override suspend fun reorder(ids: List<String>): List<ChatFolder> = missing()
}

class HttpChatFolderManagementRepository(
    private val apiClient: APIClient,
    private val session: StateFlow<AuthSession?>,
) : ChatFolderManagementRepository {
    private val json = Json { ignoreUnknownKeys = true }

    private fun token(): String =
        session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
            ?: throw NetworkFailure(statusCode = 401, message = "HTTP 401")

    private fun folder(element: JsonElement): ChatFolder =
        runCatching { json.decodeFromJsonElement<BackendChatFolder>(element).toDomain() }
            .getOrElse { throw NetworkFailure(message = "invalid chat folder", cause = it) }

    override suspend fun create(draft: ChatFolderDraft): ChatFolder =
        folder(apiClient.post<JsonObject, JsonElement>(ChatFolderEndpoints.create, draft.toJson(), bearerToken = token()))

    override suspend fun update(id: String, draft: ChatFolderDraft, clearEmoji: Boolean): ChatFolder =
        folder(apiClient.patch<JsonObject, JsonElement>(ChatFolderEndpoints.update(id), draft.toJson(clearEmoji), bearerToken = token()))

    override suspend fun delete(id: String): ChatFolder =
        folder(apiClient.send<JsonElement>(ChatFolderEndpoints.delete(id), bearerToken = token()))

    override suspend fun reorder(ids: List<String>): List<ChatFolder> {
        val body = JsonObject(mapOf("folder_ids" to JsonArray(ids.map(::JsonPrimitive))))
        val response = apiClient.send<JsonElement>(ChatFolderEndpoints.order, bearerToken = token(), body = json.encodeToString(JsonObject.serializer(), body))
        val list = ((response as? JsonObject)?.get("folders") as? JsonArray).orEmpty()
        return list.mapNotNull { element -> runCatching { folder(element) }.getOrNull() }
    }
}
