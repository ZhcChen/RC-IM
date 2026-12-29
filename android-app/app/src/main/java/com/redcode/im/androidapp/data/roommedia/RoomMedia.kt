package com.redcode.im.androidapp.data.roommedia

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import java.time.Instant
import kotlinx.coroutines.flow.StateFlow
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.intOrNull
import kotlinx.serialization.json.jsonPrimitive

/**
 * 019 FR-021：资料页“媒体 / 文件 / 链接 / 语音”分段。
 * 接口 `GET /rooms/{room_id}/media?kind=media|file|link|voice&before=<cursor>&limit=50`，按消息时间倒序、游标分页；
 * E2EE / relay_only 运行时服务端返回 `available=false`，客户端改用本设备已下载的消息（[RoomMediaLocal]）。
 */
enum class RoomMediaKind(val wire: String) {
    Media("media"),
    File("file"),
    Link("link"),
    Voice("voice"),
}

enum class RoomMediaItemType { Image, Video, File, Audio, Link, Unknown }

data class RoomMediaLink(
    val url: String,
    val title: String? = null,
    val siteName: String? = null,
)

data class RoomMediaItem(
    val messageId: String,
    val senderId: String?,
    val createdAt: Instant?,
    val type: RoomMediaItemType,
    val position: Int = 0,
    val attachment: MessageAttachment? = null,
    val link: RoomMediaLink? = null,
) {
    /** 列表稳定键：同一消息可有多个部件 / 链接。 */
    val stableKey: String
        get() = "$messageId:$position:${attachment?.key ?: link?.url.orEmpty()}"
}

data class RoomMediaPage(
    val kind: RoomMediaKind,
    val available: Boolean,
    val unavailableReason: String? = null,
    val items: List<RoomMediaItem> = emptyList(),
    val hasMore: Boolean = false,
    val nextCursor: String? = null,
)

@Serializable
data class BackendRoomMediaResponse(
    val kind: String? = null,
    val available: Boolean = true,
    @SerialName("unavailable_reason")
    val unavailableReason: String? = null,
    val items: List<BackendRoomMediaItem> = emptyList(),
    @SerialName("has_more")
    val hasMore: Boolean = false,
    @SerialName("next_cursor")
    val nextCursor: String? = null,
)

@Serializable
data class BackendRoomMediaItem(
    @SerialName("message_id")
    val messageId: String,
    @SerialName("sender_id")
    val senderId: String? = null,
    @SerialName("created_at")
    val createdAt: String? = null,
    @SerialName("item_type")
    val itemType: String? = null,
    /** 链接项：019 T043 起服务端省略（此前返回 `null`）；两种都按 0 处理。 */
    val position: Int? = null,
    @SerialName("attachment_key")
    val attachmentKey: String? = null,
    @SerialName("attachment_name")
    val attachmentName: String? = null,
    @SerialName("attachment_mime")
    val attachmentMime: String? = null,
    @SerialName("attachment_size")
    val attachmentSize: Long? = null,
    val width: Int? = null,
    val height: Int? = null,
    @SerialName("duration_ms")
    val durationMs: Int? = null,
    @SerialName("thumbnail_key")
    val thumbnailKey: String? = null,
    val url: String? = null,
    @SerialName("link_preview")
    val linkPreview: JsonObject? = null,
) {
    fun toDomain(): RoomMediaItem? {
        val type =
            when (itemType?.trim()?.lowercase()) {
                "image" -> RoomMediaItemType.Image
                "video" -> RoomMediaItemType.Video
                "file" -> RoomMediaItemType.File
                "audio", "voice" -> RoomMediaItemType.Audio
                "link" -> RoomMediaItemType.Link
                else -> RoomMediaItemType.Unknown
            }
        if (type == RoomMediaItemType.Unknown) return null
        val created = createdAt?.let { runCatching { Instant.parse(it) }.getOrNull() ?: runCatching { java.time.OffsetDateTime.parse(it).toInstant() }.getOrNull() }
        if (type == RoomMediaItemType.Link) {
            val target = (url ?: linkPreview.string("url"))?.trim()?.takeIf { it.isNotEmpty() } ?: return null
            return RoomMediaItem(
                messageId = messageId,
                senderId = senderId,
                createdAt = created,
                type = type,
                position = position ?: 0,
                link = RoomMediaLink(url = target, title = linkPreview.string("title"), siteName = linkPreview.string("site_name")),
            )
        }
        val key = attachmentKey?.trim()?.takeIf { it.isNotEmpty() } ?: return null
        return RoomMediaItem(
            messageId = messageId,
            senderId = senderId,
            createdAt = created,
            type = type,
            position = position ?: 0,
            attachment =
                MessageAttachment(
                    key = key,
                    name = attachmentName,
                    mime = attachmentMime,
                    size = attachmentSize,
                    width = width,
                    height = height,
                    durationMs = durationMs,
                    thumbnailKey = thumbnailKey?.takeIf { it.isNotBlank() },
                ),
        )
    }
}

private fun JsonObject?.string(name: String): String? =
    this?.get(name)?.let { runCatching { it.jsonPrimitive.contentOrNull }.getOrNull() }?.trim()?.takeIf { it.isNotEmpty() }

@Suppress("unused")
private fun JsonObject?.int(name: String): Int? = this?.get(name)?.let { runCatching { it.jsonPrimitive.intOrNull }.getOrNull() }

fun BackendRoomMediaResponse.toDomain(requested: RoomMediaKind): RoomMediaPage =
    RoomMediaPage(
        kind = RoomMediaKind.entries.firstOrNull { it.wire == kind } ?: requested,
        available = available,
        unavailableReason = unavailableReason,
        items = if (available) items.mapNotNull { it.toDomain() } else emptyList(),
        // 没有游标时不能继续翻页，避免死循环请求首页。
        hasMore = available && hasMore && !nextCursor.isNullOrBlank(),
        nextCursor = nextCursor?.takeIf { available && it.isNotBlank() },
    )

object RoomMediaEndpoint {
    const val PAGE_LIMIT = 50

    fun page(roomId: String, kind: RoomMediaKind, before: String?, limit: Int = PAGE_LIMIT): APIEndpoint {
        val query = linkedMapOf("kind" to kind.wire)
        if (!before.isNullOrBlank()) query["before"] = before
        query["limit"] = limit.coerceIn(1, 100).toString()
        return APIEndpoint(HTTPMethod.GET, "/rooms/$roomId/media", query)
    }
}

/**
 * 本设备已下载的消息里提取分段内容（`available=false` 时使用）：倒序，按消息时间、同一消息内按部件位置。
 * 已删除（撤回 / 清空）的消息不显示；链接取正文里的 http(s) / www. 网址（与服务端索引同口径：去末尾标点、去重）。
 */
object RoomMediaLocal {
    private val urlPattern = Regex("""(?i)\b((?:https?://|www\.)[^\s<>"']+)""")
    private val trailingPunctuation = ".,;:!?)]}>'\"，。；：！？）】」』"

    fun items(messages: List<ChatMessage>, kind: RoomMediaKind): List<RoomMediaItem> =
        messages
            .asSequence()
            .filter { !it.isDeleted }
            .sortedByDescending { it.createdAt }
            .flatMap { message -> itemsOf(message, kind).asSequence() }
            .toList()

    private fun itemsOf(message: ChatMessage, kind: RoomMediaKind): List<RoomMediaItem> =
        when (kind) {
            RoomMediaKind.Link -> {
                val texts = message.parts.filter { it.type == MessagePartType.Text }.mapNotNull { it.text }.ifEmpty { listOf(message.text) }
                val previews = message.parts.mapNotNull { it.linkPreview }
                linksIn(texts.joinToString("\n"))
                    .mapIndexed { index, url ->
                        val preview = previews.firstOrNull { normalizeUrl(it.url) == url }
                        RoomMediaItem(
                            messageId = message.id,
                            senderId = message.senderId,
                            createdAt = message.createdAt,
                            type = RoomMediaItemType.Link,
                            position = index,
                            link = RoomMediaLink(url = url, title = preview?.title, siteName = preview?.siteName),
                        )
                    }.reversed()
            }
            else ->
                message.parts
                    .filter { part -> part.attachment != null && part.sticker == null && part.type.matches(kind) }
                    .sortedByDescending { it.position }
                    .map { part ->
                        RoomMediaItem(
                            messageId = message.id,
                            senderId = message.senderId,
                            createdAt = message.createdAt,
                            type =
                                when (part.type) {
                                    MessagePartType.Image -> RoomMediaItemType.Image
                                    MessagePartType.Video -> RoomMediaItemType.Video
                                    MessagePartType.Audio -> RoomMediaItemType.Audio
                                    else -> RoomMediaItemType.File
                                },
                            position = part.position,
                            attachment = part.attachment,
                        )
                    }
        }

    private fun MessagePartType.matches(kind: RoomMediaKind): Boolean =
        when (kind) {
            RoomMediaKind.Media -> this == MessagePartType.Image || this == MessagePartType.Video
            RoomMediaKind.File -> this == MessagePartType.File
            RoomMediaKind.Voice -> this == MessagePartType.Audio
            RoomMediaKind.Link -> false
        }

    /** 正文网址（去重、最多 20 个），`www.` 补 `https://`。 */
    fun linksIn(text: String): List<String> =
        urlPattern.findAll(text)
            .map { normalizeUrl(it.value) }
            .filter { it.length > "https://".length }
            .distinct()
            .take(20)
            .toList()

    private fun normalizeUrl(raw: String): String {
        val trimmed = raw.trim().trimEnd { it in trailingPunctuation }
        return if (trimmed.startsWith("www.", ignoreCase = true)) "https://$trimmed" else trimmed
    }
}

/** 分段仓库：远端分页；服务端不可用（E2EE / relay_only）时由调用方切到本地数据。 */
interface RoomMediaRepository {
    suspend fun page(roomId: String, kind: RoomMediaKind, before: String? = null): RoomMediaPage
}

class HttpRoomMediaRepository(
    private val apiClient: APIClient,
    private val session: StateFlow<AuthSession?>,
) : RoomMediaRepository {
    override suspend fun page(roomId: String, kind: RoomMediaKind, before: String?): RoomMediaPage {
        val token = session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() } ?: error("not signed in")
        return apiClient.get<BackendRoomMediaResponse>(RoomMediaEndpoint.page(roomId, kind, before), bearerToken = token).toDomain(kind)
    }
}

/** 离线 / 内存环境：始终不可用，界面只显示本地内容。 */
object UnavailableRoomMediaRepository : RoomMediaRepository {
    override suspend fun page(roomId: String, kind: RoomMediaKind, before: String?): RoomMediaPage =
        RoomMediaPage(kind = kind, available = false, unavailableReason = "offline")
}
