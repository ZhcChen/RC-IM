package com.redcode.im.androidapp.feature.chat.v4

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageLinkPreview
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.StickerItem
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.core.model.stickerPart
import com.redcode.im.androidapp.core.model.visibleText
import com.redcode.im.androidapp.feature.chat.TextEntityDetector
import com.redcode.im.androidapp.feature.chat.TextEntityType

// v4 输入区与富消息的纯逻辑（011 T027 第二部分 2b）：自绘表情目录与大表情判定、最近使用、贴纸消息判定、
// 链接检测与链接预览草稿状态。不依赖 Compose，全部在 JVM 单测里验证。

private const val VARIATION_SELECTOR_16 = '️'

/** 自绘表情目录（面板顺序与 v3 `redCodeBuiltInEmoji` 一致；文本仍存 Unicode 字符）。 */
object V4EmojiCatalog {
    val all: List<V4EmojiAsset> = V4EmojiAssets

    /** 面板里的 72 个（不含只用于快捷回应的 😮）。 */
    val panel: List<V4EmojiAsset> = all.filter { it.panel }

    private val byKey: Map<String, V4EmojiAsset> = all.associateBy { it.char.withoutVariationSelector() }

    /** 查找自绘表情；带或不带 FE0F 都能命中（键盘输入的 ❤ 与面板的 ❤️ 等价）。 */
    fun asset(char: String): V4EmojiAsset? = byKey[char.withoutVariationSelector()]

    /** 面板分组（原型“最近使用 + 全部表情”，原生端按清单分类拆成三组）。 */
    val sections: List<Pair<V4EmojiCategory, List<V4EmojiAsset>>> =
        V4EmojiCategory.entries.map { category -> category to panel.filter { it.category == category } }

    /** 首次使用时“最近使用”的默认内容（与原型一致）。 */
    val defaultRecents: List<String> = listOf("😂", "❤️", "👍", "🙏", "😍", "🔥", "🎉", "😭")

    /** 贪心匹配用：长的先匹配（多码点优先）。 */
    private val greedyOrder: List<V4EmojiAsset> = panel.sortedByDescending { it.char.withoutVariationSelector().length }

    /**
     * 大表情判定（原型 `ChatlyEmoji.emojiOnly`）：去掉所有空白后，正文恰好由 1～3 个面板表情组成
     * （FE0F 可有可无）时返回这些表情，否则 null。面板外的系统表情不算。
     */
    fun bigEmoji(text: String): List<V4EmojiAsset>? {
        var rest = text.filterNot { it.isWhitespace() }.withoutVariationSelector()
        if (rest.isEmpty()) return null
        val out = mutableListOf<V4EmojiAsset>()
        while (rest.isNotEmpty()) {
            val hit = greedyOrder.firstOrNull { rest.startsWith(it.char.withoutVariationSelector()) } ?: return null
            out += hit
            if (out.size > MAX_BIG_EMOJI) return null
            rest = rest.substring(hit.char.withoutVariationSelector().length)
        }
        return out
    }

    /** 大表情尺寸（原型：1 个 120、2 个 88、3 个 72）。 */
    fun bigEmojiSizeDp(count: Int): Int =
        when (count) {
            1 -> 120
            2 -> 88
            else -> 72
        }

    const val MAX_BIG_EMOJI = 3
}

private fun String.withoutVariationSelector(): String = filterNot { it == VARIATION_SELECTOR_16 }

/** 最近使用：新用的放最前、去重、最多 [limit] 个（原型 8 个）。 */
fun v4UpdateRecents(current: List<String>, used: String, limit: Int = 8): List<String> =
    (listOf(used) + current.filterNot { it == used }).take(limit)

/** 面板显示的最近表情：没用过时给默认值；只保留仍在目录里的表情。 */
fun v4DisplayedRecentEmoji(stored: List<String>): List<V4EmojiAsset> =
    stored.ifEmpty { V4EmojiCatalog.defaultRecents }.mapNotNull { V4EmojiCatalog.asset(it) }.distinctBy { it.codepoint }.take(8)

/** 贴纸最近使用的键 `<pack_id>/<item_id>`。 */
fun v4StickerKey(packId: String, itemId: String): String = "$packId/$itemId"

/** 按最近使用键取回贴纸（包被移除或贴纸下架的跳过）。 */
fun v4RecentStickers(keys: List<String>, packs: List<StickerPack>): List<Pair<StickerPack, StickerItem>> =
    keys.mapNotNull { key ->
        val packId = key.substringBefore('/', missingDelimiterValue = "")
        val itemId = key.substringAfter('/', missingDelimiterValue = "")
        val pack = packs.firstOrNull { it.id == packId } ?: return@mapNotNull null
        pack.items.firstOrNull { it.id == itemId }?.let { pack to it }
    }

/**
 * 贴纸消息是否“无气泡”渲染：只有一个带 `extra.sticker` 的图片部件、没有其它附件、没有可见文字（服务端写的
 * `[Sticker]` 占位已被过滤）。转发的贴纸仍是贴纸；带引用时也无气泡（引用卡片画在贴纸上方）。
 */
fun v4IsStickerMessage(message: ChatMessage): Boolean {
    if (message.isDeleted || message.isUnsupported) return false
    val sticker = message.stickerPart ?: return false
    val attachments = message.parts.filter { it.type != MessagePartType.Text && it.attachment != null }
    return attachments.size == 1 && attachments.single() === sticker && message.visibleText().isBlank()
}

/** 单发大表情：纯文字、没有引用（原型：带引用时仍是气泡）、没有附件、正文是 1～3 个面板表情。 */
fun v4BigEmojiOf(message: ChatMessage): List<V4EmojiAsset>? {
    if (message.isDeleted || message.isUnsupported || message.quotedMessage != null) return null
    if (message.parts.any { it.type != MessagePartType.Text }) return null
    return V4EmojiCatalog.bigEmoji(message.text)
}

// region 链接预览

/**
 * 输入框里的首个链接（规则同正文可点击片段：http(s):// 或 www. 开头）；`www.` 补 https://。
 * 没有链接时为 null。
 */
fun v4FirstLink(text: String): String? =
    TextEntityDetector.detect(text).firstOrNull { it.type == TextEntityType.Url }?.uri

/** 输入框上方的链接预览条状态（原型“输入框上方先出现预览，可点 × 去掉”）。 */
sealed interface V4LinkPreviewDraft {
    /** 没有链接 / 偏好关闭 / 服务端不支持：不显示。 */
    data object None : V4LinkPreviewDraft

    data class Loading(val url: String) : V4LinkPreviewDraft

    data class Ready(val url: String, val preview: MessageLinkPreview, val token: String) : V4LinkPreviewDraft

    /** 用户点了 ×：同一网址不再出现，换网址后重新检测。 */
    data class Dismissed(val url: String) : V4LinkPreviewDraft

    /** 该网址没有可显示的预览（no_preview/failed/blocked/网络错误）：不显示，换网址再试。 */
    data class Empty(val url: String) : V4LinkPreviewDraft

    val draftUrl: String?
        get() =
            when (this) {
                None -> null
                is Loading -> url
                is Ready -> url
                is Dismissed -> url
                is Empty -> url
            }
}

/**
 * 输入变化后的下一状态与是否需要请求 resolve：
 * - 偏好关闭、加密会话、服务端已确认不支持 → None；
 * - 没有链接 → None；
 * - 链接没变 → 保持（含已关闭、已无预览）；
 * - 链接变了 → Loading（需要请求）。
 */
fun v4NextLinkPreviewDraft(
    current: V4LinkPreviewDraft,
    text: String,
    enabled: Boolean,
    serverSupported: Boolean,
): Pair<V4LinkPreviewDraft, Boolean> {
    if (!enabled || !serverSupported) return V4LinkPreviewDraft.None to false
    val url = v4FirstLink(text) ?: return V4LinkPreviewDraft.None to false
    if (current.draftUrl == url) return current to false
    return V4LinkPreviewDraft.Loading(url) to true
}

/** 发送时带的 token：只有预览条处于 Ready 且网址仍在正文里才带。 */
fun v4LinkPreviewTokenForSend(draft: V4LinkPreviewDraft, text: String): V4LinkPreviewDraft.Ready? =
    (draft as? V4LinkPreviewDraft.Ready)?.takeIf { v4FirstLink(text) == it.url }

/** 卡片是否显示：偏好开启且快照有标题或描述。 */
fun v4ShowLinkPreviewCard(preview: MessageLinkPreview?, displayEnabled: Boolean): Boolean =
    displayEnabled && preview != null && preview.hasDisplayableContent

/**
 * 封面布局（Telegram 风格）：宽图（宽高比 ≥ 1.4，或尺寸未知）放在卡片下方整宽；接近方形的小图放在右侧缩略图。
 */
enum class V4LinkPreviewImageLayout { None, Large, Thumbnail }

fun v4LinkPreviewImageLayout(preview: MessageLinkPreview): V4LinkPreviewImageLayout {
    if (preview.imageKey == null && preview.draftImageUrl == null) return V4LinkPreviewImageLayout.None
    val w = preview.imageWidth
    val h = preview.imageHeight
    if (w == null || h == null) return V4LinkPreviewImageLayout.Large
    return if (w.toFloat() / h >= 1.4f && w >= 300) V4LinkPreviewImageLayout.Large else V4LinkPreviewImageLayout.Thumbnail
}

// endregion

// region 录音

/** 松手时录音不足 0.4 秒视为误触（原型提示“按住说话，松开发送”），不发送。 */
fun v4VoiceTooShort(elapsedMs: Long): Boolean = elapsedMs < 400

/** 录音时长显示（原型 `0:03,4`：分:秒,十分之一秒）。 */
fun v4RecordingClock(elapsedMs: Long): String {
    val safe = elapsedMs.coerceAtLeast(0)
    val totalSeconds = safe / 1000
    return "${totalSeconds / 60}:${(totalSeconds % 60).toString().padStart(2, '0')},${(safe % 1000) / 100}"
}

// endregion
