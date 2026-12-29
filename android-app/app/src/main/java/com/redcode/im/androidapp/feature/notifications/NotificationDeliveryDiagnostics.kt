package com.redcode.im.androidapp.feature.notifications

import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow

/** 通知没能发出的原因。`AppDisabled` 是用户在 App 内主动关闭，不算“通知未开启”问题。 */
enum class NotificationBlockReason { AppDisabled, SystemDisabled, RuntimePermissionDenied }

/** 写进诊断日志的跳过原因。 */
fun NotificationBlockReason.skipReason(): NotificationSkipReason =
    when (this) {
        NotificationBlockReason.AppDisabled -> NotificationSkipReason.NotificationsDisabled
        NotificationBlockReason.SystemDisabled -> NotificationSkipReason.SystemNotificationsOff
        NotificationBlockReason.RuntimePermissionDenied -> NotificationSkipReason.PermissionDenied
    }

fun notificationBlockReason(
    appEnabled: Boolean,
    systemEnabled: Boolean,
    sdk: Int,
    runtimePermissionGranted: Boolean,
): NotificationBlockReason? =
    when {
        !appEnabled -> NotificationBlockReason.AppDisabled
        !systemEnabled -> NotificationBlockReason.SystemDisabled
        sdk >= 33 && !runtimePermissionGranted -> NotificationBlockReason.RuntimePermissionDenied
        else -> null
    }

/**
 * 记录最近一次因系统通知未开启而丢弃的提醒，供设置页显示“通知未开启，有消息未提醒”。
 * 发出成功或用户重新开启后调用 [report] 传入 null 清除。
 */
object NotificationDeliveryDiagnostics {
    private val state = MutableStateFlow<NotificationBlockReason?>(null)
    val systemBlockedReason: StateFlow<NotificationBlockReason?> = state

    /** @return 原因是否发生变化（用于日志去重，避免每条消息都打一行）。 */
    fun report(reason: NotificationBlockReason?): Boolean {
        val systemReason = reason?.takeIf { it != NotificationBlockReason.AppDisabled }
        val previous = state.value
        state.value = systemReason
        return previous != systemReason
    }
}
