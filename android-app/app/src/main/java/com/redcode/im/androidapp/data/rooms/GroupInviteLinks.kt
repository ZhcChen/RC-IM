package com.redcode.im.androidapp.data.rooms

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.data.chat.isMissingRoute
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.NetworkFailure
import java.time.Instant
import java.time.OffsetDateTime
import kotlinx.coroutines.flow.StateFlow
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.intOrNull
import kotlinx.serialization.json.longOrNull
import kotlinx.serialization.json.put

// 群邀请链接（011 FR-027，接口见 `docs/reference/api/group-invite-links.md`，字段按
// `api/src/handlers/group_invite_links.rs` 核对）。解码宽松：缺字段取默认值，坏元素跳过。

/** 服务端推导的链接状态；未知值保留原文，客户端按“已撤销”保守处理。 */
enum class GroupInviteLinkStatus(val wire: String) {
    Active("active"),
    Expired("expired"),
    Full("full"),
    Revoked("revoked"),
    Dissolved("dissolved"),
    Unknown("");

    companion object {
        fun fromWire(raw: String?): GroupInviteLinkStatus = entries.firstOrNull { it != Unknown && it.wire == raw } ?: Unknown
    }
}

data class GroupInviteLink(
    val id: String,
    val roomId: String,
    val code: String,
    val createdBy: String? = null,
    val expiresAt: Instant? = null,
    val maxUses: Int? = null,
    val usedCount: Int = 0,
    val requireReview: Boolean = false,
    val revokedAt: Instant? = null,
    val createdAt: Instant? = null,
    val status: GroupInviteLinkStatus = GroupInviteLinkStatus.Active,
)

data class GroupInviteLinkList(val links: List<GroupInviteLink>, val maxActiveLinks: Int = DEFAULT_MAX_ACTIVE_LINKS) {
    companion object {
        const val DEFAULT_MAX_ACTIVE_LINKS = 20
    }
}

data class GroupInviteLinkReset(val revoked: GroupInviteLink, val link: GroupInviteLink)

/** 创建请求：永久有效 / 不限人数时对应字段省略（服务端把省略与 null 都当“不限”）。 */
data class CreateGroupInviteLinkRequest(
    val expiresInSeconds: Int? = null,
    val maxUses: Int? = null,
    val requireReview: Boolean = false,
) {
    fun toJson(): JsonObject =
        buildJsonObject {
            expiresInSeconds?.let { put("expires_in_seconds", it) }
            maxUses?.let { put("max_uses", it) }
            put("require_review", requireReview)
        }
}

data class GroupInviteLinkRoom(
    val id: String?,
    val name: String,
    val avatarUrl: String? = null,
    val memberCount: Int = 0,
)

/** `GET /invite-links/{code}`：失效链接（已撤销 / 已过期 / 已解散）的 [room] 为 null。 */
data class GroupInviteLinkPreview(
    val code: String,
    val status: GroupInviteLinkStatus,
    val requireReview: Boolean = false,
    val room: GroupInviteLinkRoom? = null,
    val isMember: Boolean = false,
    val isBanned: Boolean = false,
    val pendingReview: Boolean = false,
)

enum class GroupInviteJoinResultKind { Joined, PendingReview, Unknown }

data class GroupInviteJoinResult(val result: GroupInviteJoinResultKind, val roomId: String?)

interface GroupInviteLinkRepository {
    suspend fun list(roomId: String): GroupInviteLinkList

    suspend fun create(roomId: String, request: CreateGroupInviteLinkRequest): GroupInviteLink

    suspend fun reset(roomId: String, linkId: String): GroupInviteLinkReset

    suspend fun delete(roomId: String, linkId: String)

    suspend fun preview(code: String): GroupInviteLinkPreview

    suspend fun join(code: String): GroupInviteJoinResult
}

/** 无服务端（离线预览、单测默认）：一律当作旧服务端没有该接口。 */
object UnavailableGroupInviteLinkRepository : GroupInviteLinkRepository {
    private fun missing(): Nothing = throw NetworkFailure(statusCode = 404, message = "HTTP 404")

    override suspend fun list(roomId: String): GroupInviteLinkList = missing()

    override suspend fun create(roomId: String, request: CreateGroupInviteLinkRequest): GroupInviteLink = missing()

    override suspend fun reset(roomId: String, linkId: String): GroupInviteLinkReset = missing()

    override suspend fun delete(roomId: String, linkId: String) = missing()

    override suspend fun preview(code: String): GroupInviteLinkPreview = missing()

    override suspend fun join(code: String): GroupInviteJoinResult = missing()
}

object GroupInviteLinkEndpoints {
    fun list(roomId: String) = APIEndpoint(HTTPMethod.GET, "/rooms/$roomId/invite-links")

    fun create(roomId: String) = APIEndpoint(HTTPMethod.POST, "/rooms/$roomId/invite-links")

    fun reset(roomId: String, linkId: String) = APIEndpoint(HTTPMethod.POST, "/rooms/$roomId/invite-links/$linkId/reset")

    fun delete(roomId: String, linkId: String) = APIEndpoint(HTTPMethod.DELETE, "/rooms/$roomId/invite-links/$linkId")

    fun preview(code: String) = APIEndpoint(HTTPMethod.GET, "/invite-links/$code")

    fun join(code: String) = APIEndpoint(HTTPMethod.POST, "/invite-links/$code/join")
}

/**
 * 旧服务端（v3）没有邀请链接接口：404 / 405 / 无业务码的 403（与 [isMissingRoute] 同口径）。
 * v4 服务端的业务错误都带业务码（如链接不存在 404 `40401`），不会被误判。
 */
fun Throwable.isInviteLinkEndpointMissing(): Boolean = this is NetworkFailure && code == null && isMissingRoute()

class HttpGroupInviteLinkRepository(
    private val apiClient: APIClient,
    private val session: StateFlow<AuthSession?>,
) : GroupInviteLinkRepository {
    private fun token(): String =
        session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
            ?: throw NetworkFailure(statusCode = 401, message = "HTTP 401")

    override suspend fun list(roomId: String): GroupInviteLinkList =
        GroupInviteLinkJson.list(apiClient.get<JsonElement>(GroupInviteLinkEndpoints.list(roomId), bearerToken = token()))

    override suspend fun create(roomId: String, request: CreateGroupInviteLinkRequest): GroupInviteLink =
        GroupInviteLinkJson.link(apiClient.post<JsonObject, JsonElement>(GroupInviteLinkEndpoints.create(roomId), request.toJson(), bearerToken = token()))
            ?: throw NetworkFailure(message = "invalid invite link")

    override suspend fun reset(roomId: String, linkId: String): GroupInviteLinkReset =
        GroupInviteLinkJson.reset(apiClient.post<JsonObject, JsonElement>(GroupInviteLinkEndpoints.reset(roomId, linkId), JsonObject(emptyMap()), bearerToken = token()))
            ?: throw NetworkFailure(message = "invalid invite link")

    override suspend fun delete(roomId: String, linkId: String) {
        apiClient.sendNoResponse(GroupInviteLinkEndpoints.delete(roomId, linkId), bearerToken = token())
    }

    override suspend fun preview(code: String): GroupInviteLinkPreview =
        GroupInviteLinkJson.preview(apiClient.get<JsonElement>(GroupInviteLinkEndpoints.preview(code), bearerToken = token()))
            ?: throw NetworkFailure(message = "invalid invite link preview")

    override suspend fun join(code: String): GroupInviteJoinResult =
        GroupInviteLinkJson.joinResult(apiClient.post<JsonObject, JsonElement>(GroupInviteLinkEndpoints.join(code), JsonObject(emptyMap()), bearerToken = token()))
}

/** 宽松解码（字符串数字、小数秒时间、坏元素跳过）。 */
object GroupInviteLinkJson {
    private val json = Json { ignoreUnknownKeys = true }

    fun parse(text: String): JsonElement = json.parseToJsonElement(text)

    fun list(element: JsonElement): GroupInviteLinkList {
        val obj = element as? JsonObject
        val array = (obj?.get("links") ?: element) as? JsonArray ?: JsonArray(emptyList())
        val max = obj?.int("max_active_links")?.takeIf { it > 0 } ?: GroupInviteLinkList.DEFAULT_MAX_ACTIVE_LINKS
        return GroupInviteLinkList(array.mapNotNull { link(it) }, max)
    }

    fun link(element: JsonElement?): GroupInviteLink? {
        val obj = element as? JsonObject ?: return null
        val id = obj.string("id") ?: return null
        val code = obj.string("code") ?: return null
        return GroupInviteLink(
            id = id,
            roomId = obj.string("room_id").orEmpty(),
            code = code,
            createdBy = obj.string("created_by"),
            expiresAt = obj.instant("expires_at"),
            maxUses = obj.int("max_uses"),
            usedCount = obj.int("used_count") ?: 0,
            requireReview = obj.bool("require_review") ?: false,
            revokedAt = obj.instant("revoked_at"),
            createdAt = obj.instant("created_at"),
            status = GroupInviteLinkStatus.fromWire(obj.string("status")),
        )
    }

    fun reset(element: JsonElement): GroupInviteLinkReset? {
        val obj = element as? JsonObject ?: return null
        val revoked = link(obj["revoked"]) ?: return null
        val link = link(obj["link"]) ?: return null
        return GroupInviteLinkReset(revoked, link)
    }

    fun preview(element: JsonElement): GroupInviteLinkPreview? {
        val obj = element as? JsonObject ?: return null
        val room =
            (obj["room"] as? JsonObject)?.let { r ->
                GroupInviteLinkRoom(
                    id = r.string("id"),
                    name = r.string("name").orEmpty(),
                    avatarUrl = r.string("avatar_url"),
                    memberCount = r.int("member_count") ?: 0,
                )
            }
        return GroupInviteLinkPreview(
            code = obj.string("code").orEmpty(),
            status = GroupInviteLinkStatus.fromWire(obj.string("status")),
            requireReview = obj.bool("require_review") ?: false,
            room = room,
            isMember = obj.bool("is_member") ?: false,
            isBanned = obj.bool("is_banned") ?: false,
            pendingReview = obj.bool("pending_review") ?: false,
        )
    }

    fun joinResult(element: JsonElement): GroupInviteJoinResult {
        val obj = element as? JsonObject
        val kind =
            when (obj?.string("result")) {
                "joined" -> GroupInviteJoinResultKind.Joined
                "pending_review" -> GroupInviteJoinResultKind.PendingReview
                else -> GroupInviteJoinResultKind.Unknown
            }
        return GroupInviteJoinResult(kind, obj?.string("room_id"))
    }

    private fun JsonObject.primitive(key: String): JsonPrimitive? = (get(key) as? JsonPrimitive)?.takeUnless { it is JsonNull }

    private fun JsonObject.string(key: String): String? = primitive(key)?.contentOrNull?.trim()?.takeIf { it.isNotEmpty() }

    private fun JsonObject.int(key: String): Int? =
        primitive(key)?.let { p -> p.intOrNull ?: p.longOrNull?.toInt() ?: p.contentOrNull?.trim()?.toIntOrNull() }

    private fun JsonObject.bool(key: String): Boolean? =
        primitive(key)?.let { p -> p.booleanOrNull ?: p.contentOrNull?.trim()?.lowercase()?.toBooleanStrictOrNull() }

    private fun JsonObject.instant(key: String): Instant? =
        string(key)?.let { raw -> runCatching { OffsetDateTime.parse(raw).toInstant() }.getOrNull() ?: runCatching { Instant.parse(raw) }.getOrNull() }
}
