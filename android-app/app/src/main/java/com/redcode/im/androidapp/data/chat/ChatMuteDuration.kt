package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.core.model.ChatSummary
import java.time.Instant

/**
 * 019 FR-020：资料页静音快捷按钮的时长档位（三端一致）：1 小时 / 8 小时 / 1 天 / 7 天 / 永久。
 * [seconds] 为 null 表示永久静音（请求里不带 `mute_duration_seconds`）。
 */
enum class ChatMuteDuration(val seconds: Long?) {
    OneHour(3_600L),
    EightHours(28_800L),
    OneDay(86_400L),
    SevenDays(604_800L),
    Forever(null),
}

/** 静音请求体：静音 = `notification_settings: 2` + 可选时长；取消静音 = 0（服务端清空到期时间）。 */
fun chatMuteRequest(duration: ChatMuteDuration?): UpdateNotificationSettingsRequest =
    if (duration == null) {
        UpdateNotificationSettingsRequest(notificationSettings = 0)
    } else {
        UpdateNotificationSettingsRequest(notificationSettings = 2, muteDurationSeconds = duration.seconds)
    }

/**
 * 当前是否处于静音：服务端到期后 `/chats` 会按未静音返回，但本地摘要可能还没刷新，
 * 所以定时静音按 [ChatSummary.mutedUntil] 在本地判断到期（到期即显示为未静音）。
 */
fun ChatSummary.isEffectivelyMuted(now: Instant = Instant.now()): Boolean {
    if (!isMuted) return false
    val until = mutedUntil ?: return true
    return until.isAfter(now)
}

/** 仍在生效的定时静音到期时间；永久静音、未静音或已到期为 null（界面据此显示“静音至 …”）。 */
fun ChatSummary.activeMutedUntil(now: Instant = Instant.now()): Instant? =
    mutedUntil?.takeIf { isMuted && it.isAfter(now) }

/**
 * 015 FR-025：会话是否不计入总未读（底栏“聊天”角标）。静音（`is_muted` 或通知模式为静音）且未到期即不计；
 * 定时静音到期后本地摘要即使还没刷新也重新计入。会话行自己的未读数不受影响（照常灰色显示）。
 */
fun ChatSummary.excludedFromTotalUnread(now: Instant = Instant.now()): Boolean {
    if (!isMuted && notificationMode != com.redcode.im.androidapp.core.model.ChatNotificationMode.Muted) return false
    val until = mutedUntil ?: return true
    return until.isAfter(now)
}
