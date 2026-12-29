package com.redcode.im.androidapp.core.model

import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.intOrNull

/**
 * 消息部件 `extra` 里 v4 新增的语义（011 FR-020/022，契约见 `specs/011-client-v4/contracts/api-v4.md`）：
 * - image 部件 `extra.sticker{pack_id,item_id}`：贴纸消息（uuid 字符串）；
 * - text 部件 `extra.link_preview{url,title,description,site_name,image_key,image_width,image_height}`：
 *   服务端写入的链接预览快照（空值键省略）。
 * 旧版客户端忽略这些键；`poll_id` 等既有键含义不变。
 */
data class MessageSticker(
    val packId: String,
    val itemId: String,
) {
    companion object {
        private val uuid = Regex("^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$")

        fun isUuid(value: String?): Boolean = value != null && uuid.matches(value)

        /**
         * 发送时的贴纸标识：只有服务端贴纸（包与贴纸 id 都是 uuid）才带；内置兜底贴纸（本地 id）返回 null，
         * 按普通图片发送（服务端会以 400 拒绝不合法的 `extra`）。
         */
        fun forSend(packId: String?, itemId: String?): MessageSticker? =
            if (isUuid(packId) && isUuid(itemId)) MessageSticker(packId!!.lowercase(), itemId!!.lowercase()) else null
    }
}

/** 链接预览快照（接收方与历史消息只读快照，不访问原网页）。所有展示字段都可能缺省。 */
data class MessageLinkPreview(
    val url: String,
    val title: String? = null,
    val description: String? = null,
    val siteName: String? = null,
    /** 封面在自有存储的 key，经 `GET /link-previews/image?key=` 换签名地址。 */
    val imageKey: String? = null,
    val imageWidth: Int? = null,
    val imageHeight: Int? = null,
    /** 只用于发送中的本地气泡：resolve 返回的封面签名地址（服务端快照里没有）。 */
    val draftImageUrl: String? = null,
) {
    /** 卡片至少要有标题或描述才显示（服务端 `no_preview` 的同一判定）。 */
    val hasDisplayableContent: Boolean
        get() = !title.isNullOrBlank() || !description.isNullOrBlank()

    /** 站点名缺省时显示网址的主机名。 */
    val displaySiteName: String?
        get() = siteName?.takeIf { it.isNotBlank() } ?: hostOf(url)

    companion object {
        fun hostOf(url: String): String? =
            runCatching { java.net.URI(url).host }.getOrNull()?.removePrefix("www.")?.takeIf { it.isNotBlank() }
    }
}

object MessagePartExtras {
    const val POLL_ID = "poll_id"
    const val STICKER = "sticker"
    const val LINK_PREVIEW = "link_preview"

    fun sticker(extra: JsonObject?): MessageSticker? {
        val obj = extra?.get(STICKER) as? JsonObject ?: return null
        val packId = obj.string("pack_id")?.trim()?.takeIf { it.isNotEmpty() } ?: return null
        val itemId = obj.string("item_id")?.trim()?.takeIf { it.isNotEmpty() } ?: return null
        return MessageSticker(packId = packId, itemId = itemId)
    }

    fun linkPreview(extra: JsonObject?): MessageLinkPreview? {
        val obj = extra?.get(LINK_PREVIEW) as? JsonObject ?: return null
        val url = obj.string("url")?.trim()?.takeIf { it.isNotEmpty() } ?: return null
        return MessageLinkPreview(
            url = url,
            title = obj.string("title")?.trim()?.takeIf { it.isNotEmpty() },
            description = obj.string("description")?.trim()?.takeIf { it.isNotEmpty() },
            siteName = obj.string("site_name")?.trim()?.takeIf { it.isNotEmpty() },
            imageKey = obj.string("image_key")?.trim()?.takeIf { it.isNotEmpty() },
            imageWidth = obj.int("image_width")?.takeIf { it > 0 },
            imageHeight = obj.int("image_height")?.takeIf { it > 0 },
        )
    }

    fun pollId(extra: JsonObject?): String? = (extra?.get(POLL_ID) as? JsonPrimitive)?.contentOrNull

    /** 部件已知语义写回 `extra`（本地缓存、WS 事件转换）；没有任何语义时为 null。 */
    fun encode(part: MessagePart): JsonObject? {
        val values = linkedMapOf<String, JsonElement>()
        part.pollId?.let { values[POLL_ID] = JsonPrimitive(it) }
        part.sticker?.let { values[STICKER] = encodeSticker(it) }
        part.linkPreview?.let { values[LINK_PREVIEW] = encodeLinkPreview(it) }
        // 群公告等服务端系统事件标记与 poll_id 同层（`system_event` / `action` / `actor_id`）。
        part.systemEvent?.toJson()?.let { values.putAll(it) }
        return values.takeIf { it.isNotEmpty() }?.let(::JsonObject)
    }

    /** 发送请求里 image 部件的 `extra`（只有贴纸，服务端拒绝其它键）。 */
    fun encodeSendExtra(part: MessagePart): JsonObject? =
        part.sticker?.takeIf { part.type == MessagePartType.Image }?.let { JsonObject(mapOf(STICKER to encodeSticker(it))) }

    private fun encodeSticker(sticker: MessageSticker): JsonObject =
        JsonObject(mapOf("pack_id" to JsonPrimitive(sticker.packId), "item_id" to JsonPrimitive(sticker.itemId)))

    private fun encodeLinkPreview(preview: MessageLinkPreview): JsonObject {
        val values = linkedMapOf<String, JsonElement>("url" to JsonPrimitive(preview.url))
        preview.title?.let { values["title"] = JsonPrimitive(it) }
        preview.description?.let { values["description"] = JsonPrimitive(it) }
        preview.siteName?.let { values["site_name"] = JsonPrimitive(it) }
        preview.imageKey?.let { values["image_key"] = JsonPrimitive(it) }
        preview.imageWidth?.let { values["image_width"] = JsonPrimitive(it) }
        preview.imageHeight?.let { values["image_height"] = JsonPrimitive(it) }
        return JsonObject(values)
    }

    private fun JsonObject.string(key: String): String? = (get(key) as? JsonPrimitive)?.takeIf { it.isString }?.contentOrNull

    private fun JsonObject.int(key: String): Int? = (get(key) as? JsonPrimitive)?.intOrNull
}

/** 贴纸消息：只有一个带 `extra.sticker` 的图片部件（服务端保证），本地取第一个。 */
val ChatMessage.stickerPart: MessagePart?
    get() = parts.firstOrNull { it.type == MessagePartType.Image && it.sticker != null && it.attachment != null }

/** 一条消息最多一个链接预览（取第一个带快照的 text 部件）。 */
val ChatMessage.linkPreview: MessageLinkPreview?
    get() = parts.firstNotNullOfOrNull { part -> part.linkPreview?.takeIf { part.type == MessagePartType.Text } }
