package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.feature.chat.mediaPreviewAllowsDelete
import com.redcode.im.androidapp.feature.chat.pickedAttachmentSendType
import com.redcode.im.androidapp.feature.chat.v4.V4MessageSelection
import com.redcode.im.androidapp.feature.chat.v4.V4_NOTIFY_BANNER_SNOOZE_MILLIS
import com.redcode.im.androidapp.feature.chat.v4.v4ShowNotificationsOffBanner
import com.redcode.im.androidapp.feature.network.HealthProbeResult
import com.redcode.im.androidapp.feature.network.NetworkHealthProbe
import com.redcode.im.androidapp.feature.network.healthProbeSummary
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.network.NetworkFailureCause
import com.redcode.im.androidapp.ui.i18n.AppText
import java.io.File
import java.net.UnknownHostException
import java.time.Instant
import javax.xml.parsers.DocumentBuilderFactory
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.w3c.dom.Element

/** 011 T052：Android 低优先级缺漏的逻辑部分（网络探测、复数资源、附件 / 收藏 / 查看器 / 横幅判定）。 */
class T052AndroidGapsTest {
    private class FakeTransport(private val respond: (HttpRequest) -> HttpResponse) : HttpTransport {
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return respond(request)
        }
    }

    // region AR2 /healthz 探测

    @Test
    fun healthProbe_getsHealthzUnderApiBaseWithoutToken() =
        runTest {
            var now = 0L
            val transport = FakeTransport { now += 42_000_000; HttpResponse(200, "ok") }
            val probe = NetworkHealthProbe("https://api.example.com/", transport, nanoTime = { now })

            val result = probe.run()

            assertEquals(HealthProbeResult.Reachable(200, 42), result)
            val request = transport.requests.single()
            assertEquals(HTTPMethod.GET, request.method)
            assertEquals("https://api.example.com/healthz", request.url)
            assertFalse("探测是匿名请求，不带令牌", request.headers.keys.any { it.equals("Authorization", ignoreCase = true) })
        }

    @Test
    fun healthProbe_classifiesHttpAndNetworkFailures() =
        runTest {
            val http = NetworkHealthProbe("https://api.example.com", FakeTransport { HttpResponse(503, "") }, nanoTime = { 0L }).run()
            assertEquals(HealthProbeResult.HttpError(503, 0), http)

            val dns = NetworkHealthProbe("https://api.example.com", FakeTransport { throw UnknownHostException("api.example.com") }, nanoTime = { 0L }).run()
            assertEquals(HealthProbeResult.Unreachable(NetworkFailureCause.Dns, 0), dns)
        }

    @Test
    fun healthProbeSummary_isLocalizedAndFlagsReachability() {
        assertEquals(true to "服务器可达 · 120 ms", healthProbeSummary(HealthProbeResult.Reachable(200, 120)))
        assertEquals(false to "服务器返回 HTTP 503 · 80 ms", healthProbeSummary(HealthProbeResult.HttpError(503, 80)))
        val failed = healthProbeSummary(HealthProbeResult.Unreachable(NetworkFailureCause.Timeout, 10_000))
        assertFalse(failed.first)
        assertTrue(failed.second, failed.second.startsWith("无法连接服务器："))
    }

    // endregion

    // region L2 复数

    private val resRoot = listOf(File("src/main/res"), File("app/src/main/res")).first { it.isDirectory }

    /** 每种语言必须提供的数量类别（CLDR）；ja / zh 只有 other，ru 需要 one / few / many。 */
    private val requiredQuantities =
        mapOf(
            "values" to setOf("one", "other"),
            "values-de" to setOf("one", "other"),
            "values-hi" to setOf("one", "other"),
            "values-es" to setOf("one", "many", "other"),
            "values-fr" to setOf("one", "many", "other"),
            "values-ru" to setOf("one", "few", "many", "other"),
            "values-ja" to setOf("other"),
            "values-zh-rCN" to setOf("other"),
            "values-zh-rTW" to setOf("other"),
        )

    private fun plurals(dir: String): Map<String, Map<String, String>> =
        File(resRoot, dir).listFiles { f -> f.name.startsWith("strings") && f.name.endsWith(".xml") }.orEmpty().flatMap { file ->
            val nodes = DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(file).getElementsByTagName("plurals")
            (0 until nodes.length).map { i ->
                val node = nodes.item(i) as Element
                val items = node.getElementsByTagName("item")
                node.getAttribute("name") to (0 until items.length).associate { j -> (items.item(j) as Element).let { it.getAttribute("quantity") to it.textContent } }
            }
        }.toMap()

    @Test
    fun plurals_existInAllNineLanguagesWithRequiredQuantitiesAndSameArgs() {
        val base = plurals("values")
        assertTrue("基础语言至少有高频带数量句子的复数", base.size >= 10)
        requiredQuantities.forEach { (dir, required) ->
            val local = plurals(dir)
            assertEquals("$dir 复数 key 与基础语言一致", base.keys, local.keys)
            local.forEach { (name, forms) ->
                assertTrue("$dir/$name 缺数量类别：需要 $required，实际 ${forms.keys}", forms.keys.containsAll(required))
                forms.forEach { (q, text) -> assertTrue("$dir/$name[$q] 缺 %1\$d：$text", text.contains("%1\$d")) }
            }
        }
        // 英语与俄语的 1 / 2 / 5 词形确实不同（不是同一句复制）。
        assertTrue(base.getValue("v4_t052_pl_members").let { it["one"] != it["other"] })
        val ru = plurals("values-ru").getValue("v4_t052_pl_deleted_count")
        assertEquals(3, setOf(ru["one"], ru["few"], ru["many"]).size)
    }

    @Test
    fun appTextPlural_resolvesChineseOtherFormInUnitTests() {
        assertEquals("已收藏 3 条消息", AppText.plural(R.plurals.v4_t052_pl_favorited_count, 3, 3))
        assertEquals("1 位成员", AppText.plural(R.plurals.v4_t052_pl_members, 1, 1))
    }

    // endregion

    // region 附件 / 多选收藏 / 查看器 / 列表横幅

    private fun message(
        id: String,
        parts: List<MessagePart> = emptyList(),
        deleted: Boolean = false,
    ) = ChatMessage(
        id = id,
        roomId = "r",
        senderId = "u1",
        senderName = "A",
        text = "",
        status = MessageStatus.Sent,
        createdAt = Instant.EPOCH,
        isDeleted = deleted,
        parts = parts,
    )

    private fun image(key: String) = MessagePart(position = 0, type = MessagePartType.Image, attachment = MessageAttachment(key = key, name = "$key.jpg", mime = "image/jpeg"))

    @Test
    fun sendImageAsFile_forcesFileTypeOtherwiseInfers() {
        assertEquals(MessagePartType.File, pickedAttachmentSendType("image/jpeg", "a.jpg", asFile = true))
        assertEquals(MessagePartType.File, pickedAttachmentSendType("video/mp4", "a.mp4", asFile = true))
        assertEquals(MessagePartType.Image, pickedAttachmentSendType("image/jpeg", "a.jpg", asFile = false))
        assertEquals(MessagePartType.Video, pickedAttachmentSendType("video/mp4", "a.mp4", asFile = false))
    }

    @Test
    fun batchFavorite_needsServerMessages() {
        assertTrue(V4MessageSelection.canFavorite(message("m1")))
        assertFalse(V4MessageSelection.canFavorite(message("local-1")))
        assertFalse(V4MessageSelection.canFavorite(message("m2", deleted = true)))
        val actions = V4MessageSelection.actions(listOf(message("m1"), message("local-2")), "u1")
        assertFalse(actions.favorite)
        assertTrue(V4MessageSelection.actions(listOf(message("m1"), message("m3")), "u1").favorite)
    }

    @Test
    fun mediaViewerDelete_onlyForSingleMediaMessages() {
        assertTrue(mediaPreviewAllowsDelete(message("m1", parts = listOf(image("a")))))
        assertFalse("相册多图不在查看器里整条删除", mediaPreviewAllowsDelete(message("m2", parts = listOf(image("a"), image("b")))))
        assertFalse(mediaPreviewAllowsDelete(message("m3", parts = listOf(image("a")), deleted = true)))
    }

    @Test
    fun notificationsOffBanner_showsWhenOffAndNotRecentlyDismissed() {
        val now = 10 * V4_NOTIFY_BANNER_SNOOZE_MILLIS
        assertFalse(v4ShowNotificationsOffBanner(notificationsAllowed = true, dismissedAtMillis = 0, nowMillis = now))
        assertTrue(v4ShowNotificationsOffBanner(notificationsAllowed = false, dismissedAtMillis = 0, nowMillis = now))
        assertFalse(v4ShowNotificationsOffBanner(false, dismissedAtMillis = now - 1_000, nowMillis = now))
        assertTrue(v4ShowNotificationsOffBanner(false, dismissedAtMillis = now - V4_NOTIFY_BANNER_SNOOZE_MILLIS, nowMillis = now))
        // 系统时钟被调回（关闭时间在未来）时不永久隐藏。
        assertTrue(v4ShowNotificationsOffBanner(false, dismissedAtMillis = now + 60_000, nowMillis = now))
    }

    // endregion
}
