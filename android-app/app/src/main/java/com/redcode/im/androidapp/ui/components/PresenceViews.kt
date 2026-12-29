package com.redcode.im.androidapp.ui.components

import androidx.lifecycle.repeatOnLifecycle

import androidx.annotation.StringRes
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.data.presence.LastSeenBucket
import com.redcode.im.androidapp.data.presence.UserPresence
import com.redcode.im.androidapp.ui.i18n.appString
import java.time.Duration
import java.time.Instant
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import kotlinx.coroutines.delay

/** 在线绿色（与顶栏 presence 点一致）。 */
val RedCodePresenceOnline = Color(0xFF22C55E)

/** 私聊页副标题的在线状态文案；资源 id + 参数，界面与单测共用同一映射。 */
sealed class PresenceSubtitle(
    @StringRes val resId: Int,
    val args: List<Any> = emptyList(),
) {
    data object Online : PresenceSubtitle(R.string.presence_online)

    data object JustNow : PresenceSubtitle(R.string.presence_just_now)

    data class MinutesAgo(val minutes: Long) : PresenceSubtitle(R.string.presence_minutes_ago, listOf(minutes))

    data class HoursAgo(val hours: Long) : PresenceSubtitle(R.string.presence_hours_ago, listOf(hours))

    data class Yesterday(val time: String) : PresenceSubtitle(R.string.presence_yesterday, listOf(time))

    data class OnDate(val date: String) : PresenceSubtitle(R.string.presence_on_date, listOf(date))

    /** 服务端返回了 presence（有权查看）但离线且没有 last_seen_at：显示「很久以前在线」兜底。 */
    data object LongAgo : PresenceSubtitle(R.string.presence_long_ago)

    /** 对方隐藏了最后在线时间（011 FR-024）：按服务端模糊档位显示「最近在线 / 1 周内 / 1 个月内 / 很久以前」。 */
    data class Bucket(val bucket: LastSeenBucket) :
        PresenceSubtitle(
            when (bucket) {
                LastSeenBucket.Recently -> R.string.v4_presence_recently
                LastSeenBucket.WithinWeek -> R.string.v4_presence_within_week
                LastSeenBucket.WithinMonth -> R.string.v4_presence_within_month
                LastSeenBucket.LongAgo -> R.string.presence_long_ago
            },
        )

    val isOnline: Boolean get() = this == Online
}

/**
 * 在线 →「在线」；离线按 last_seen_at 距今：<1 分钟「刚刚」、<60 分钟「X 分钟前」、同一天「X 小时前」、
 * 前一天「昨天 HH:mm」、更早「MM-dd」（跨年 yyyy-MM-dd）。
 * 服务端未返回该用户（[presence] 为 null，无权查看或未知）返回 null 不显示；
 * 返回了但离线且无 last_seen_at 时显示「很久以前在线」。
 */
fun presenceSubtitle(
    presence: UserPresence?,
    now: Instant,
    zone: ZoneId = ZoneId.systemDefault(),
): PresenceSubtitle? {
    presence ?: return null
    if (presence.online) return PresenceSubtitle.Online
    // 隐藏最后在线时间：服务端不给精确时间与在线状态，只给档位（旧服务端没有该字段，走原逻辑）。
    if (presence.lastSeenAt == null) presence.lastSeenBucket?.let { return PresenceSubtitle.Bucket(it) }
    val lastSeen = presence.lastSeenAt ?: return PresenceSubtitle.LongAgo
    val elapsed = Duration.between(lastSeen, now)
    val minutes = elapsed.toMinutes()
    if (elapsed.seconds < 60) return PresenceSubtitle.JustNow
    if (minutes < 60) return PresenceSubtitle.MinutesAgo(minutes)
    val seenAt = lastSeen.atZone(zone)
    val today = now.atZone(zone).toLocalDate()
    val seenDate = seenAt.toLocalDate()
    return when {
        seenDate == today -> PresenceSubtitle.HoursAgo(elapsed.toHours())
        seenDate == today.minusDays(1) -> PresenceSubtitle.Yesterday(seenAt.format(TIME))
        seenDate.year == today.year -> PresenceSubtitle.OnDate(seenAt.format(MONTH_DAY))
        else -> PresenceSubtitle.OnDate(seenAt.format(FULL_DATE))
    }
}

@Composable
fun presenceSubtitleText(subtitle: PresenceSubtitle): String = appString(subtitle.resId, *subtitle.args.toTypedArray())

/** 每 [intervalMillis] 递增的当前时间，用于相对时间文案随时间推进刷新。 */
@Composable
fun rememberTickingNow(intervalMillis: Long = 30_000L): Instant {
    var now by remember { mutableStateOf(Instant.now()) }
    val lifecycleOwner = androidx.lifecycle.compose.LocalLifecycleOwner.current
    LaunchedEffect(lifecycleOwner, intervalMillis) {
        lifecycleOwner.lifecycle.repeatOnLifecycle(androidx.lifecycle.Lifecycle.State.STARTED) {
            now = Instant.now()
            while (true) {
                delay(intervalMillis)
                now = Instant.now()
            }
        }
    }
    return now
}

/**
 * 头像右下角在线小绿点（带与背景同色的描边）；离线/未知不显示。
 * 放在头像外层 Box 中（头像自身会 clip，绿点不能放在 clip 内）。
 */
@Composable
fun BoxScope.PresenceOnlineDot(
    online: Boolean,
    borderColor: Color,
    modifier: Modifier = Modifier,
    size: Dp = 12.dp,
    borderWidth: Dp = 2.dp,
) {
    if (!online) return
    val label = appString(R.string.presence_online)
    Box(
        modifier =
            modifier
                .align(Alignment.BottomEnd)
                .size(size)
                .border(borderWidth, borderColor, CircleShape)
                .background(borderColor, CircleShape)
                .semantics { contentDescription = label },
    ) {
        Box(
            Modifier
                .align(Alignment.Center)
                .size(size - borderWidth * 2)
                .background(RedCodePresenceOnline, CircleShape)
                .testTag("presence-online-dot"),
        )
    }
}

private val TIME = DateTimeFormatter.ofPattern("HH:mm")
private val MONTH_DAY = DateTimeFormatter.ofPattern("MM-dd")
private val FULL_DATE = DateTimeFormatter.ofPattern("yyyy-MM-dd")
