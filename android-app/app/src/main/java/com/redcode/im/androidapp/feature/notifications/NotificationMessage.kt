package com.redcode.im.androidapp.feature.notifications

data class NotificationMessage(
    val roomId: String,
    val roomType: String,
    val chatName: String,
    val senderName: String,
    val text: String,
    val messageId: String? = null,
    val senderId: String? = null,
    val messageType: String? = null,
    /** FCM data 的 event（如 group_event 的 invited）。 */
    val event: String? = null,
    /** 只用于本地诊断日志的决策上下文（来源、会话模式、前台等），不含正文；不参与显示。 */
    val diagnostics: String? = null,
) {
    val isSystemMessage: Boolean
        get() = messageType.equals("system", ignoreCase = true)

    val isGroupInvitation: Boolean
        get() = GroupInvitationPush.matches(messageType, event)
}

/**
 * 通知正文里的发送者名：我给好友设的备注 > 消息自带的发送者名（V23-30）。
 * 系统消息不显示发送者（senderName 为空），不因 senderId 存在而补上备注。
 */
fun NotificationMessage.displaySenderName(
    remarks: Map<String, String> = com.redcode.im.androidapp.core.model.FriendRemarks.current,
): String =
    if (isSystemMessage || senderName.isBlank()) {
        senderName
    } else {
        com.redcode.im.androidapp.core.model.friendAwareSenderName(senderId, senderName, remarks)
    }
