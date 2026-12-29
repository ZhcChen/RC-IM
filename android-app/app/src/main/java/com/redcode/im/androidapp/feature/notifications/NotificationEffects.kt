package com.redcode.im.androidapp.feature.notifications

import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.core.model.ChatSummary

/**
 * 011 T050 系统通知与界面状态的衔接（主界面登录后挂一次）：
 * - 打开某会话（前台）时撤销该会话通知；会话列表里某会话未读从 >0 变 0（本机或他端读完）时同样撤销；
 *   未读减少但仍 >0（部分已读）时只裁掉通知里已读的旧行（015 FR-024）；
 * - 角标数随会话未读与“未读数包含已静音会话”更新；
 * 快捷回复的发送通道改由进程级 `ProcessAppGraph.replySender` 登记（审查 #4），不再依赖本组合存活。
 */
@Composable
fun NotificationStateEffects(
    dispatcher: AppNotificationDispatcher,
    chats: List<ChatSummary>,
    appInForeground: Boolean,
    activeRoomId: String?,
) {
    val alerts by NotificationAlertStore.preferences.collectAsStateWithLifecycle()
    LaunchedEffect(appInForeground, activeRoomId) {
        if (appInForeground && activeRoomId != null) dispatcher.cancelRoom(activeRoomId)
    }
    LaunchedEffect(chats, alerts.badgeIncludesMuted) {
        val changes = NotificationAlertStore.roomTracker.updateReads(chats, alerts.badgeIncludesMuted)
        changes.read.forEach(dispatcher::cancelRoom)
        // 015 FR-024：部分已读（本机视口已读 / 他端 `unread_count` 覆盖）只撤回已读的那部分通知行。
        changes.partiallyRead.forEach { (roomId, unread) -> dispatcher.trimRoomToUnread(roomId, unread) }
    }
}
