package com.redcode.im.androidapp.feature.chat.v4

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.realtime.WebSocketConnectionStatus
import java.io.File
import java.time.Instant
import javax.xml.parsers.DocumentBuilderFactory
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 011 T046：连接状态提示（3 秒宽限、断网立即）与“回到底部”计数。 */
class V4ConnectionStatusTest {
    @Test
    fun banner_waitingForNetworkImmediatelyAndConnectingAfterGrace() {
        assertEquals(V4ConnectionBanner.WaitingForNetwork, v4ConnectionBanner(networkAvailable = false, authenticated = false, unauthenticatedForMillis = 0))
        assertEquals(V4ConnectionBanner.WaitingForNetwork, v4ConnectionBanner(networkAvailable = false, authenticated = true, unauthenticatedForMillis = 0))
        assertEquals(V4ConnectionBanner.Hidden, v4ConnectionBanner(networkAvailable = true, authenticated = true, unauthenticatedForMillis = 10_000))
        assertEquals(V4ConnectionBanner.Hidden, v4ConnectionBanner(networkAvailable = true, authenticated = false, unauthenticatedForMillis = 1_600))
        assertEquals(V4ConnectionBanner.Connecting, v4ConnectionBanner(networkAvailable = true, authenticated = false, unauthenticatedForMillis = V4_CONNECTING_GRACE_MILLIS))
    }

    @Test
    fun tracker_showsConnectingOnlyAfterThreeSecondsUnauthenticated() {
        var now = 1_000L
        val tracker = V4ConnectionBannerTracker { now }
        assertEquals(V4ConnectionBanner.Hidden, tracker.update(WebSocketConnectionStatus.Authenticated, true).banner)

        // 断线后进入宽限：不提示，并要求 3 秒后再检查。
        val start = tracker.update(WebSocketConnectionStatus.Connecting, true)
        assertEquals(V4ConnectionBanner.Hidden, start.banner)
        assertEquals(3_000L, start.recheckAfterMillis)

        // 状态在宽限期内变化（Connecting → Connected）不重置计时起点。
        now += 1_000
        val mid = tracker.update(WebSocketConnectionStatus.Connected, true)
        assertEquals(V4ConnectionBanner.Hidden, mid.banner)
        assertEquals(2_000L, mid.recheckAfterMillis)

        now += 2_000
        val late = tracker.update(WebSocketConnectionStatus.Connected, true)
        assertEquals(V4ConnectionBanner.Connecting, late.banner)
        assertNull(late.recheckAfterMillis)

        // 鉴权成功立即隐藏；再次断线重新计时。
        assertEquals(V4ConnectionBanner.Hidden, tracker.update(WebSocketConnectionStatus.Authenticated, true).banner)
        now += 10_000
        assertEquals(V4ConnectionBanner.Hidden, tracker.update(WebSocketConnectionStatus.Disconnected, true).banner)
    }

    @Test
    fun tracker_noNetworkShowsWaitingImmediately() {
        var now = 0L
        val tracker = V4ConnectionBannerTracker { now }
        val offline = tracker.update(WebSocketConnectionStatus.Disconnected, false)
        assertEquals(V4ConnectionBanner.WaitingForNetwork, offline.banner)
        assertNull(offline.recheckAfterMillis)
        // 网络恢复时已未鉴权超过 3 秒：直接“连接中”。
        now += 5_000
        assertEquals(V4ConnectionBanner.Connecting, tracker.update(WebSocketConnectionStatus.Connecting, true).banner)
    }

    @Test
    fun timelineAtBottom_usesNewestItemAndTolerance() {
        // 倒排时间线：第 0 项是最新一条，贴在视口底部。
        assertTrue(v4TimelineAtBottom(totalItems = 0, firstVisibleIndex = 0, firstVisibleScrollOffset = 0, tolerancePx = 48))
        assertTrue(v4TimelineAtBottom(totalItems = 10, firstVisibleIndex = 0, firstVisibleScrollOffset = 0, tolerancePx = 48))
        assertTrue(v4TimelineAtBottom(totalItems = 10, firstVisibleIndex = 0, firstVisibleScrollOffset = 48, tolerancePx = 48))
        assertFalse(v4TimelineAtBottom(totalItems = 10, firstVisibleIndex = 0, firstVisibleScrollOffset = 100, tolerancePx = 48))
        assertFalse(v4TimelineAtBottom(totalItems = 10, firstVisibleIndex = 2, firstVisibleScrollOffset = 0, tolerancePx = 48))
    }

    @Test
    fun scrollDownCount_countsOnlyNewIncomingAfterLeavingBottom() {
        val base = Instant.parse("2026-12-01T08:00:00Z")
        val before = listOf(msg("m1", "peer", base), msg("m2", "me", base.plusSeconds(10)))
        val baseline = v4ScrollDownBaseline(before)
        assertEquals(base.plusSeconds(10), baseline)
        val after =
            listOf(msg("old", "peer", base.minusSeconds(600))) + // 翻页加载的更早历史不计
                before +
                listOf(
                    msg("m3", "peer", base.plusSeconds(20)),
                    msg("m4", "me", base.plusSeconds(30)), // 自己发的不计
                    msg("m5", "", base.plusSeconds(40), type = "system"), // 系统提示不计
                    msg("peer-event-friend_removed-1", "", base.plusSeconds(50)),
                    msg("m6", "peer2", base.plusSeconds(60)),
                )
        assertEquals(2, v4ScrollDownNewCount(after, baseline, "me"))
        assertEquals(0, v4ScrollDownNewCount(before, baseline, "me"))
    }

    /** 审查 #14：本地待发消息（设备时钟偏快）不进基线，之后服务端时间更早的对方消息仍计数。 */
    @Test
    fun scrollDownBaseline_ignoresLocalPendingClock() {
        val base = Instant.parse("2026-12-01T08:00:00Z")
        val pending = msg("local-1", "me", base.plusSeconds(600)).copy(status = MessageStatus.Pending)
        val before = listOf(msg("m1", "peer", base), pending)
        val baseline = v4ScrollDownBaseline(before)
        assertEquals(base, baseline)
        assertEquals(1, v4ScrollDownNewCount(before + msg("m2", "peer", base.plusSeconds(5)), baseline, "me"))
    }

    @Test
    fun scrollDownVisible_whenAwayOrViewingContext() {
        assertFalse(v4ScrollDownVisible(revealed = true, searching = false, atBottom = true, viewingContext = false))
        assertTrue(v4ScrollDownVisible(revealed = true, searching = false, atBottom = false, viewingContext = false))
        assertTrue(v4ScrollDownVisible(revealed = true, searching = false, atBottom = true, viewingContext = true))
        // 024：会话内“@”按钮只在有未读 @、首屏定位完成且不在搜索时显示，读完（0）后消失。
        assertTrue(v4MentionButtonVisible(revealed = true, searching = false, unreadMentionCount = 2))
        assertFalse(v4MentionButtonVisible(revealed = true, searching = false, unreadMentionCount = 0))
        assertFalse(v4MentionButtonVisible(revealed = false, searching = false, unreadMentionCount = 2))
        assertFalse(v4MentionButtonVisible(revealed = true, searching = true, unreadMentionCount = 2))
        assertFalse(v4ScrollDownVisible(revealed = false, searching = false, atBottom = false, viewingContext = false))
        assertFalse(v4ScrollDownVisible(revealed = true, searching = true, atBottom = false, viewingContext = false))
    }

    @Test
    fun strings_presentInNineLocales() {
        assertLocalized("strings_v4_011_t046.xml", listOf("v4_011m_conn_waiting", "v4_011m_conn_connecting"))
    }

    private fun msg(id: String, sender: String, at: Instant, type: String? = null) =
        ChatMessage(id = id, roomId = "r", senderId = sender, senderName = sender, text = id, status = MessageStatus.Sent, createdAt = at, messageType = type)
}

private val resourceRoot = listOf(File("src/main/res"), File("app/src/main/res")).first { it.isDirectory }
private val nineLocales = listOf("values", "values-es", "values-fr", "values-de", "values-ja", "values-ru", "values-hi", "values-zh-rCN", "values-zh-rTW")
private val han = Regex("[\\u4E00-\\u9FFF]")

/** 文案 9 种语言齐全、占位符一致；除 zh / ja 外不出现汉字，简体为中文。 */
internal fun assertLocalized(file: String, keys: List<String>) {
    fun read(dir: String): Map<String, String> {
        val nodes = DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(File(resourceRoot, "$dir/$file")).getElementsByTagName("string")
        return (0 until nodes.length).associate { nodes.item(it).attributes.getNamedItem("name").nodeValue to nodes.item(it).textContent }
    }
    val placeholder = Regex("%\\d\\$[sd]")
    val base = read("values")
    nineLocales.forEach { dir ->
        val values = read(dir)
        assertEquals("$dir keys", keys.toSet(), values.keys)
        keys.forEach { key ->
            val text = values.getValue(key)
            assertFalse("$dir/$key blank", text.isBlank())
            assertEquals("$dir/$key placeholders", placeholder.findAll(base.getValue(key)).map { it.value }.sorted().toList(), placeholder.findAll(text).map { it.value }.sorted().toList())
            if (!dir.startsWith("values-zh") && dir != "values-ja") assertFalse("$dir/$key has Han", han.containsMatchIn(text))
        }
    }
    val zh = read("values-zh-rCN")
    keys.forEach { assertTrue("zh-rCN/$it not Chinese", han.containsMatchIn(zh.getValue(it))) }
}
