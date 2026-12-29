package com.redcode.im.androidapp.core.model

import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.serialization.Serializable

@Serializable
data class ChatRoomPreferences(
    val backgroundKey: String = DEFAULT_BACKGROUND_KEY,
    val fontScale: Float = DEFAULT_FONT_SCALE,
    val enterToSend: Boolean = false,
    val autoDownloadMedia: Boolean = false,
) {
    fun normalized(): ChatRoomPreferences =
        copy(
            backgroundKey = backgroundKey.takeIf { key -> chatBackgroundOptions.any { it.key == key } } ?: DEFAULT_BACKGROUND_KEY,
            fontScale = fontScale.coerceIn(MIN_FONT_SCALE, MAX_FONT_SCALE),
        )

    companion object {
        const val DEFAULT_BACKGROUND_KEY = "default"
        const val DEFAULT_FONT_SCALE = 1.0f
        const val MIN_FONT_SCALE = 0.85f
        const val MAX_FONT_SCALE = 1.3f
    }
}

data class ChatBackgroundOption(
    val key: String,
    @StringRes val labelRes: Int,
    val colorArgb: Int? = null,
) {
    val label: String
        get() = AppText.string(labelRes)
}

val chatBackgroundOptions: List<ChatBackgroundOption> =
    listOf(
        ChatBackgroundOption(ChatRoomPreferences.DEFAULT_BACKGROUND_KEY, R.string.default_chat_background),
        ChatBackgroundOption("warm", R.string.g3_chat_bg_warm, 0xFFFFF3E0.toInt()),
        ChatBackgroundOption("blue", R.string.g3_chat_bg_blue, 0xFFE3F2FD.toInt()),
        ChatBackgroundOption("mint", R.string.g3_chat_bg_mint, 0xFFE0F2F1.toInt()),
    )

data class StickerItem(
    val id: String,
    val label: String,
    val imageObjectKey: String? = null,
    val imageUrl: String? = null,
    val mime: String = "image/gif",
)

data class StickerPack(
    val id: String,
    val name: String,
    val items: List<StickerItem>,
    val description: String? = null,
    val iconUrl: String? = null,
    val iconObjectKey: String? = null,
    val isSuite: Boolean = false,
    val suiteId: String? = null,
    val isAdded: Boolean = false,
)

/** 基础表情面板，三端统一清单见 `config/client/basic-emoji.json`（单测比对）。 */
val redCodeBuiltInEmoji: List<String> =
    listOf(
        "😀", "😃", "😄", "😁", "😆", "😅", "😂", "🤣",
        "😊", "🙂", "😉", "😍", "🥰", "😘", "😋", "😎",
        "🤩", "🥳", "🤗", "🤔", "🤨", "😐", "😏", "🙄",
        "😴", "😔", "😢", "😭", "😤", "😡", "😱", "😳",
        "👍", "👎", "👏", "🙌", "🙏", "🤝", "👋", "👌",
        "✌️", "🤞", "💪", "👊", "👉", "👀", "🤦", "🤷",
        "❤️", "💔", "💕", "💯", "🔥", "✨", "⭐", "🌹",
        "🎉", "🎂", "🎁", "🍻", "☕", "☀️", "🌙", "💤",
        "✅", "❌", "❓", "❗", "⚠️", "💰", "📞", "🙈",
    )

val redCodeDefaultStickerPacks: List<StickerPack> =
    listOf(
        StickerPack(
            id = "redcode-default",
            // 展示名/标签仅为中性兜底，UI 按 id 取本地化资源（feature/stickers/StickerImage.kt）
            name = "Chatly Default",
            items =
                listOf(
                    StickerItem(id = "redcode-ok", label = "OK", imageObjectKey = "emoji-items/redcode-ok.gif"),
                    StickerItem(id = "redcode-fire", label = "Fire", imageObjectKey = "emoji-items/redcode-fire.gif"),
                    StickerItem(id = "redcode-cheers", label = "Cheers", imageObjectKey = "emoji-items/redcode-cheers.gif"),
                ),
        ),
    )

fun StickerItem.attachmentFileName(): String {
    val keyName = imageObjectKey?.fileNameSegment()
    if (!keyName.isNullOrBlank()) return keyName
    val urlName = imageUrl?.substringBefore('?')?.fileNameSegment()
    if (!urlName.isNullOrBlank()) return urlName
    val safeLabel =
        label
            .lowercase()
            .map { if (it.isLetterOrDigit()) it else '-' }
            .joinToString("")
            .trim('-')
            .ifBlank { id.ifBlank { "sticker" } }
    return "$safeLabel.${mime.defaultImageExtension()}"
}

private fun String.fileNameSegment(): String? =
    substringAfterLast('/').takeIf { it.contains('.') && it.substringAfterLast('.').isNotBlank() }

private fun String.defaultImageExtension(): String =
    when (lowercase()) {
        "image/png" -> "png"
        "image/jpeg" -> "jpg"
        "image/webp" -> "webp"
        else -> "gif"
    }
