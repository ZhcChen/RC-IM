package com.redcode.im.androidapp.ui.components

import com.redcode.im.androidapp.data.presence.UserPresence
import com.redcode.im.androidapp.ui.i18n.AppText
import java.time.Instant
import java.time.ZoneId
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class PresenceSubtitleTest {
    private val zone = ZoneId.of("Asia/Shanghai")

    /** 固定时钟：本地 2026-11-15 14:30。 */
    private val now = Instant.parse("2026-11-15T06:30:00Z")

    @Test
    fun onlineAndUnknown() {
        assertEquals("在线", text(UserPresence("u", online = true, lastSeenAt = null)))
        assertEquals(true, presenceSubtitle(UserPresence("u", true, null), now, zone)?.isOnline)
        assertNull(presenceSubtitle(null, now, zone))
    }

    @Test
    fun offlineWithoutLastSeen_fallsBackToLongAgo() {
        // 服务端返回了 presence（有权查看）但离线且 last_seen_at 为空：不再隐藏，显示「很久以前在线」。
        val subtitle = presenceSubtitle(UserPresence("u", online = false, lastSeenAt = null), now, zone)
        assertEquals(PresenceSubtitle.LongAgo, subtitle)
        assertEquals(false, subtitle?.isOnline)
        assertEquals("很久以前在线", text(UserPresence("u", online = false, lastSeenAt = null)))
        // 服务端未返回该用户（无权查看）维持隐藏。
        assertNull(presenceSubtitle(null, now, zone))
    }

    @Test
    fun relativeTimeBuckets() {
        assertEquals("刚刚在线", offline("2026-11-15T06:29:01Z"))
        // 时钟偏差导致 last_seen 在未来，也按「刚刚」
        assertEquals("刚刚在线", offline("2026-11-15T06:31:00Z"))
        assertEquals("1 分钟前在线", offline("2026-11-15T06:29:00Z"))
        assertEquals("59 分钟前在线", offline("2026-11-15T05:31:00Z"))
        assertEquals("1 小时前在线", offline("2026-11-15T05:30:00Z"))
        // 本地今天 00:10
        assertEquals("14 小时前在线", offline("2026-11-14T16:10:00Z"))
    }

    @Test
    fun yesterdayAndOlderDates() {
        // 本地昨天 23:50（距今 14h40m，但已跨天）
        assertEquals("昨天 23:50 在线", offline("2026-11-14T15:50:00Z"))
        // 本地昨天 08:05
        assertEquals("昨天 08:05 在线", offline("2026-11-14T00:05:00Z"))
        assertEquals("11-13 在线", offline("2026-11-13T04:00:00Z"))
        assertEquals("01-02 在线", offline("2026-01-02T04:00:00Z"))
        assertEquals("2025-12-31 在线", offline("2025-12-31T04:00:00Z"))
    }

    @Test
    fun crossMidnightWithinAnHourStaysMinutes() {
        val justAfterMidnight = Instant.parse("2026-11-14T16:20:00Z") // 本地 11-15 00:20
        val subtitle = presenceSubtitle(UserPresence("u", false, Instant.parse("2026-11-14T15:50:00Z")), justAfterMidnight, zone)
        assertEquals(PresenceSubtitle.MinutesAgo(30), subtitle)
    }

    private fun offline(lastSeen: String): String = text(UserPresence("u", online = false, lastSeenAt = Instant.parse(lastSeen)))

    private fun text(presence: UserPresence): String {
        val subtitle = requireNotNull(presenceSubtitle(presence, now, zone))
        return AppText.string(subtitle.resId, *subtitle.args.toTypedArray())
    }
}
