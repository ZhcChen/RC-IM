package com.redcode.im.androidapp.ui.i18n

import androidx.annotation.StringRes
import com.redcode.im.androidapp.R

/** 服务端为附件/加密消息生成的中文占位摘要 -> 本地化资源。 */
private val previewPlaceholderResIds: Map<String, Int> = mapOf(
    "[图片]" to R.string.g3_preview_image,
    "[视频]" to R.string.g3_preview_video,
    "[语音]" to R.string.g3_preview_audio,
    "[文件]" to R.string.g3_preview_file,
    "[消息]" to R.string.g3_preview_message,
    "[加密消息]" to R.string.g4_e2ee_encrypted_message_preview,
    "[Sticker]" to R.string.v4_preview_sticker,
)

@StringRes
fun previewPlaceholderRes(raw: String?): Int? = raw?.trim()?.let(previewPlaceholderResIds::get)

/** 会话列表/转发/搜索结果的摘要显示：服务端中文占位映射为本地化文案，再套用系统消息映射；仅用于显示。 */
fun localizeChatPreview(raw: String?): String? {
    previewPlaceholderRes(raw)?.let { return AppText.string(it) }
    return localizeSystemMessage(raw)?.let(::localizeInlinePlaceholders)
}

/**
 * 图文混合消息的摘要形如 `mira esto [图片]`：占位夹在文字里，同样替换为本地化文案，
 * 否则非中文界面会露出中文（会话列表、转发、搜索结果）。
 */
private fun localizeInlinePlaceholders(text: String): String {
    if ('[' !in text) return text
    var result = text
    for ((token, res) in previewPlaceholderResIds) {
        if (token in result) result = result.replace(token, AppText.string(res))
    }
    return result
}
