package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.summaryPreview
import com.redcode.im.androidapp.core.model.visibleText
import com.redcode.im.androidapp.core.model.withoutAttachmentPlaceholders
import com.redcode.im.androidapp.ui.i18n.AppText
import java.time.Instant
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.time.format.FormatStyle
import java.util.Locale

/** 置顶栏的点击行为：只有一条置顶时直接定位，多条时打开置顶列表。 */
internal enum class PinnedBarAction { None, JumpToMessage, OpenList }

internal fun pinnedBarAction(pinnedCount: Int): PinnedBarAction =
    when {
        pinnedCount <= 0 -> PinnedBarAction.None
        pinnedCount == 1 -> PinnedBarAction.JumpToMessage
        else -> PinnedBarAction.OpenList
    }

/**
 * 置顶列表条目的完整正文（不截断、保留换行）；纯附件消息为空，由 [pinnedAttachmentLabels] 展示。
 * 与 [visibleText] 一样过滤服务端为附件生成的占位摘要，但按行处理以免把多行正文压成一行。
 */
internal fun pinnedMessageBody(message: ChatMessage): String {
    val hasAttachments = message.parts.any { it.type != MessagePartType.Text && it.attachment != null }
    if (!hasAttachments) return message.visibleText()
    return message.text.trim().lines().map { it.withoutAttachmentPlaceholders() }.filter { it.isNotBlank() }.joinToString("\n")
}

/** 置顶列表条目的附件说明：复用会话预览的类型标签，文件附带文件名。 */
internal fun pinnedAttachmentLabels(message: ChatMessage): List<String> =
    message.parts
        .filter { it.type != MessagePartType.Text && it.attachment != null }
        .map { part ->
            when (part.type) {
                MessagePartType.Image -> AppText.string(R.string.g3_preview_image)
                MessagePartType.Video -> AppText.string(R.string.g3_preview_video)
                MessagePartType.Audio -> AppText.string(R.string.g3_preview_audio)
                MessagePartType.File -> "${AppText.string(R.string.g3_preview_file)} ${part.attachment?.displayName.orEmpty()}".trim()
                MessagePartType.Text -> ""
            }
        }
        .filter { it.isNotBlank() }

/** 置顶栏单行预览：正文优先，纯附件回退为类型标签。 */
internal fun pinnedBarPreview(message: ChatMessage): String = message.summaryPreview()

internal fun pinnedMessageTimeLabel(value: Instant, locale: Locale, zone: ZoneId = ZoneId.systemDefault()): String =
    DateTimeFormatter.ofLocalizedDateTime(FormatStyle.SHORT).withLocale(locale).format(value.atZone(zone))
