package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.isSystemNotice
import com.redcode.im.androidapp.core.model.pollId
import com.redcode.im.androidapp.core.model.visibleText

/** 消息操作面板的条目；顺序即展示顺序（三端统一）。 */
internal enum class MessageMenuAction {
    Quote,
    Copy,
    Forward,
    Favorite,
    Translate,
    ReadDetails,
    Pin,
    Edit,
    Recall,
    Delete,
}

/**
 * 可复制的正文：有可见文本的消息（纯文本、带说明文字的图片/文件等）返回正文；
 * 撤回、系统消息、投票卡片或无可见文本时返回 null。
 */
internal fun messageCopyText(message: ChatMessage): String? {
    // 019 FR-012：保留的原文允许复制。
    if ((message.isDeleted && message.retainedNotice == null) || message.isSystemNotice || message.pollId != null || message.isUnsupported) return null
    return message.visibleText().takeIf { it.isNotBlank() }
}

/** “已读详情”只对群聊里自己发出、已发送成功且未撤回的消息显示。 */
internal fun canShowReadDetails(message: ChatMessage, roomType: ChatRoomType, currentUserId: String): Boolean =
    roomType == ChatRoomType.Group &&
        message.senderId == currentUserId &&
        message.status == MessageStatus.Sent &&
        !message.isDeleted

/**
 * 按统一顺序（引用、复制、转发、收藏、翻译、已读详情、置顶、编辑、撤回/删除）生成可见条目。
 * 权限类条件（翻译可用、置顶权限、撤回他人消息权限）由调用方预先计算。
 */
internal fun messageMenuActions(
    message: ChatMessage,
    roomType: ChatRoomType,
    currentUserId: String,
    canTranslate: Boolean,
    canPin: Boolean,
    canRecall: Boolean,
): List<MessageMenuAction> {
    val isOwn = message.senderId == currentUserId
    return buildList {
        add(MessageMenuAction.Quote)
        if (messageCopyText(message) != null) add(MessageMenuAction.Copy)
        if (message.pollId == null) add(MessageMenuAction.Forward)
        add(MessageMenuAction.Favorite)
        if (canTranslate) add(MessageMenuAction.Translate)
        if (canShowReadDetails(message, roomType, currentUserId)) add(MessageMenuAction.ReadDetails)
        if (canPin) add(MessageMenuAction.Pin)
        if (isOwn && !message.hasUnknownContentType && message.visibleText().isNotBlank() && message.pollId == null) add(MessageMenuAction.Edit)
        if (!message.isDeleted && canRecall) add(MessageMenuAction.Recall)
        if (isOwn) add(MessageMenuAction.Delete)
    }
}
