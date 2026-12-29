package com.redcode.im.androidapp.realtime

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.logging.AppLog
import com.redcode.im.androidapp.core.logging.MemoryLogSink
import com.redcode.im.androidapp.network.ClientUpgradeRequiredException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 016 FR-040：指数退避 + 抖动、立即重连触发源、服务端关闭码与鉴权分支。 */
@OptIn(ExperimentalCoroutinesApi::class)
class RedCodeWebSocketReconnectTest {
    // ---------- 退避策略 ----------

    @Test
    fun policy_defaultSequenceDoublesFromOneSecondAndCapsAtThirtySeconds() {
        val policy = WebSocketReconnectPolicy.Default
        assertEquals(
            listOf(1_000L, 2_000, 4_000, 8_000, 16_000, 30_000, 30_000, 30_000),
            (1..8).map { policy.baseDelayMillis(it) },
        )
        // 指数溢出（inf）仍取上限；序号 <1 视为 1。
        assertEquals(30_000L, policy.baseDelayMillis(5_000))
        assertEquals(1_000L, policy.baseDelayMillis(0))
    }

    @Test
    fun policy_jitterStaysWithinTwentyPercentAndNeverExceedsCap() {
        val policy = WebSocketReconnectPolicy.Default
        assertEquals(800L, policy.delayMillis(1, 0.0))
        assertEquals(1_000L, policy.delayMillis(1, 0.5))
        assertEquals(1_200L, policy.delayMillis(1, 1.0))
        assertEquals(24_000L, policy.delayMillis(6, 0.0))
        assertEquals(30_000L, policy.delayMillis(6, 1.0))
        repeat(200) { index ->
            val random = index / 199.0
            (1..10).forEach { attempt ->
                val base = policy.baseDelayMillis(attempt)
                val delay = policy.delayMillis(attempt, random)
                assertTrue("attempt=$attempt random=$random delay=$delay", delay in (base * 0.8).toLong()..minOf((base * 1.2).toLong() + 1, 30_000))
            }
        }
    }

    @Test
    fun policy_clampsInvalidParameters() {
        val policy = WebSocketReconnectPolicy(initialDelayMillis = -5, multiplier = 0.5, maxDelayMillis = -1, jitter = 3.0)
        assertEquals(0L, policy.baseDelayMillis(3))
        val flat = WebSocketReconnectPolicy(initialDelayMillis = 500, multiplier = 0.1, maxDelayMillis = 100, jitter = -1.0)
        assertEquals(500L, flat.baseDelayMillis(4)) // 上限不低于起始值，倍数至少为 1
        assertEquals(500L, flat.delayMillis(4, 0.0)) // 抖动钳到 0
    }

    @Test
    fun classifier_mapsCloseCodesHandshakeStatusesAndAuthErrors() {
        listOf(1001, 1012, 1013).forEach {
            assertEquals(WebSocketDisconnectKind.ServerRestart(it), WebSocketDisconnectClassifier.classifyClose(it))
        }
        listOf(1000, 1006, 1011, 4000).forEach {
            assertEquals(WebSocketDisconnectKind.Other, WebSocketDisconnectClassifier.classifyClose(it))
        }
        // 011 T044：1008（设备撤销 / 封禁）直接走刷新令牌流程。
        assertEquals(WebSocketDisconnectKind.AuthenticationRejected, WebSocketDisconnectClassifier.classifyClose(1008))
        assertEquals(
            WebSocketDisconnectKind.UpgradeRequired,
            WebSocketDisconnectClassifier.classifyFailure(ClientUpgradeRequiredException(message = "old")),
        )
        assertEquals(WebSocketDisconnectKind.AuthenticationRejected, WebSocketDisconnectClassifier.classifyFailure(WebSocketHandshakeException(401, "HTTP 401")))
        assertEquals(WebSocketDisconnectKind.AuthenticationRejected, WebSocketDisconnectClassifier.classifyFailure(WebSocketHandshakeException(403, "HTTP 403")))
        assertEquals(WebSocketDisconnectKind.Other, WebSocketDisconnectClassifier.classifyFailure(WebSocketHandshakeException(502, "HTTP 502")))
        assertEquals(WebSocketDisconnectKind.Other, WebSocketDisconnectClassifier.classifyFailure(java.io.IOException("reset")))
        assertTrue(WebSocketDisconnectClassifier.isAuthenticationError("unauthorized"))
        assertTrue(WebSocketDisconnectClassifier.isAuthenticationError(" Unauthorized "))
        assertTrue(WebSocketDisconnectClassifier.isAuthenticationError("设备已被撤销，连接即将关闭"))
        assertFalse(WebSocketDisconnectClassifier.isAuthenticationError("bad auth"))
        assertFalse(WebSocketDisconnectClassifier.isAuthenticationError(null))
        assertFalse(WebSocketDisconnectClassifier.isAuthenticationError(" "))
    }

    @Test
    fun handshakeFailure_401And403AreWrappedOtherStatusesKeepOriginal() {
        val original = java.io.IOException("Expected HTTP 101 response but was '401 Unauthorized'")
        val mapped = mapHandshakeFailure(original, 401, upgradeSignal = null)
        assertTrue(mapped is WebSocketHandshakeException)
        assertEquals(401, (mapped as WebSocketHandshakeException).statusCode)
        assertEquals(403, (mapHandshakeFailure(original, 403, upgradeSignal = null) as WebSocketHandshakeException).statusCode)
        assertTrue(mapHandshakeFailure(original, 502, upgradeSignal = null) === original)
    }

    // ---------- 默认退避：不限次数 ----------

    @Test
    fun defaultPolicy_keepsRetryingWithExponentialDelaysAndResetsAfterAuthed() =
        runTest {
            val sink = MemoryLogSink(java.time.ZoneOffset.UTC)
            AppLog.install(sink, clock = { testScheduler.currentTime })
            try {
                val connector = FakeWebSocketConnector()
                val client = client(connector, reconnectDelaysMillis = null)
                client.connect("token")
                val expected = listOf(1_000L, 2_000, 4_000, 8_000, 16_000, 30_000, 30_000, 30_000)
                expected.forEachIndexed { index, delay ->
                    connector.fail(java.io.IOException("offline"))
                    runCurrent()
                    advanceTimeBy(delay - 1)
                    runCurrent()
                    assertEquals("attempt ${index + 1}", index + 1, connector.connectCount)
                    advanceTimeBy(1)
                    runCurrent()
                    assertEquals("attempt ${index + 1}", index + 2, connector.connectCount)
                }
                // 第 9 次建连成功（旧实现第 5 次后固定 5 s，iOS 旧实现 5 次后放弃）。
                connector.open()
                connector.message("""{"type":"authed","conn_id":"c"}""")
                assertEquals(WebSocketConnectionStatus.Authenticated, client.status.value)
                connector.fail(java.io.IOException("offline again"))
                runCurrent()
                advanceTimeBy(1_000)
                runCurrent()
                assertEquals(10, connector.connectCount)
                val scheduled = sink.records.filter { it.tag == "realtime" && it.message.startsWith("reconnect scheduled") }.map { it.message }
                assertEquals(9, scheduled.size)
                assertTrue(scheduled.first(), scheduled.first().startsWith("reconnect scheduled attempt=1 delay_ms=1000 immediate=false reason=socket-error-IOException"))
                assertTrue(scheduled[7], scheduled[7].startsWith("reconnect scheduled attempt=8 delay_ms=30000 immediate=false"))
                assertTrue(scheduled.last(), scheduled.last().startsWith("reconnect scheduled attempt=1 delay_ms=1000"))
                client.disconnect()
            } finally {
                AppLog.install(null)
            }
        }

    // ---------- 服务端关闭码 ----------

    @Test
    fun serverRestartCloseCodes_reconnectImmediatelyDespiteLongBackoff() =
        runTest {
            listOf(1001, 1012, 1013).forEach { code ->
                val connector = FakeWebSocketConnector()
                val client = client(connector, reconnectDelaysMillis = listOf(60_000))
                client.connect("token")
                connector.open()
                connector.message("""{"type":"authed","conn_id":"c"}""")
                connector.closing(code = code)
                assertEquals(WebSocketConnectionStatus.Disconnected, client.status.value)
                assertEquals("close $code echoes once", 1, connector.socketAt(0).closeCount)
                runCurrent()
                assertEquals("close $code", 2, connector.connectCount)
                // 旧连接迟到的 onClosed 不再触发第二次重连。
                connector.close(index = 0, code = code)
                advanceTimeBy(120_000)
                runCurrent()
                assertEquals("close $code", 2, connector.connectCount)
                client.disconnect()
            }
        }

    @Test
    fun repeatedRestartCloseBeforeAuthed_fallsBackToBackoff() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector, reconnectDelaysMillis = listOf(500))
            client.connect("token")
            connector.open()
            connector.message("""{"type":"authed","conn_id":"c"}""")
            connector.closing(code = 1012)
            runCurrent()
            assertEquals(2, connector.connectCount)
            connector.open()
            connector.closing(code = 1012) // 重连到仍在重启的节点，未 authed 又被关
            runCurrent()
            assertEquals(2, connector.connectCount)
            advanceTimeBy(500)
            runCurrent()
            assertEquals(3, connector.connectCount)
            client.disconnect()
        }

    @Test
    fun normalCloseWaitsForBackoff() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector, reconnectDelaysMillis = listOf(500))
            client.connect("token")
            connector.open()
            connector.message("""{"type":"authed","conn_id":"c"}""")
            connector.close(code = 1006)
            runCurrent()
            assertEquals(1, connector.connectCount)
            advanceTimeBy(500)
            runCurrent()
            assertEquals(2, connector.connectCount)
            client.disconnect()
        }

    // ---------- 立即重连触发源 ----------

    @Test
    fun networkRestored_cancelsBackoffAndReconnectsOnce() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector, reconnectDelaysMillis = listOf(60_000))
            client.connect("token")
            connector.fail(java.io.IOException("offline"))
            runCurrent()
            assertEquals(1, connector.connectCount)
            client.reconnectNow(WebSocketReconnectTrigger.NetworkRestored)
            client.reconnectNow(WebSocketReconnectTrigger.NetworkChanged)
            client.reconnectNow(WebSocketReconnectTrigger.Foreground)
            assertEquals(2, connector.connectCount)
            advanceTimeBy(120_000)
            runCurrent()
            assertEquals(2, connector.connectCount) // 原排期已取消
            connector.open()
            client.reconnectNow(WebSocketReconnectTrigger.NetworkRestored) // 已连接：无效果
            assertEquals(2, connector.connectCount)
            client.disconnect()
        }

    @Test
    fun foregroundAfterBackground_reconnectsWhenDisconnectedOnly() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector, reconnectDelaysMillis = listOf(60_000))
            client.connect("token")
            connector.open()
            connector.message("""{"type":"authed","conn_id":"c"}""")
            client.setAppForeground(false)
            client.setAppForeground(true) // 连接正常：只上报 presence，不重连
            assertEquals(1, connector.connectCount)
            client.setAppForeground(false)
            connector.fail(java.io.IOException("doze"))
            runCurrent()
            assertEquals(1, connector.connectCount)
            client.setAppForeground(true)
            assertEquals(2, connector.connectCount)
            client.setAppForeground(true) // 同一状态重复：忽略
            assertEquals(2, connector.connectCount)
            client.disconnect()
        }

    @Test
    fun triggersAreIgnoredAfterManualDisconnectOrBeforeConnect() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector)
            client.reconnectNow(WebSocketReconnectTrigger.NetworkRestored)
            assertEquals(0, connector.connectCount)
            client.connect("token")
            connector.fail(java.io.IOException("offline"))
            client.disconnect()
            client.reconnectNow(WebSocketReconnectTrigger.NetworkRestored)
            client.setAppForeground(false)
            client.setAppForeground(true)
            advanceTimeBy(10_000)
            runCurrent()
            assertEquals(1, connector.connectCount)
        }

    @Test
    fun reconnectAfterTriggerJoinsRoomsOnceAndIgnoresStaleFrames() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector, reconnectDelaysMillis = listOf(60_000))
            val received = mutableListOf<WebSocketServerEvent>()
            val job = launch { client.eventFlow.collect { received += it } }
            client.ensureRoomsSubscribed(listOf("room-a"))
            client.connect("token")
            connector.open(0)
            connector.message("""{"type":"authed","conn_id":"c1"}""", 0)
            connector.message("""{"type":"joined","room_id":"room-a"}""", 0)
            connector.fail(java.io.IOException("lost"), 0)
            client.reconnectNow(WebSocketReconnectTrigger.NetworkRestored)
            connector.open(1)
            connector.message("""{"type":"message","message_id":"stale"}""", 0)
            connector.message("""{"type":"authed","conn_id":"c2"}""", 1)
            client.ensureRoomsSubscribed(listOf("room-a"))
            runCurrent()
            assertEquals(1, connector.socketAt(1).sent.count { it == """{"type":"join","room_id":"room-a"}""" })
            assertTrue(received.none { it.payload["message_id"]?.toString()?.contains("stale") == true })
            job.cancel()
            client.disconnect()
        }

    // ---------- 鉴权失败 ----------

    @Test
    fun unauthorized_refreshesOnceAndReconnectsWithNewTokenWithoutDispatchingError() =
        runTest {
            val connector = FakeWebSocketConnector()
            val refresher = FakeRefresher(AccessTokenRefreshResult.Refreshed("new-token"))
            val halted = mutableListOf<String>()
            val client = client(connector, refresher = refresher, halted = halted)
            val received = mutableListOf<WebSocketServerEvent>()
            val job = launch { client.eventFlow.collect { received += it } }
            client.connect("old-token")
            connector.open()
            connector.message("""{"type":"error","message":"unauthorized"}""")
            assertEquals(1, connector.socketAt(0).closeCount)
            runCurrent()
            assertEquals(listOf("old-token"), refresher.calls)
            assertEquals(2, connector.connectCount)
            connector.open()
            assertEquals("""{"type":"auth","token":"new-token"}""", connector.socket.sent.first())
            // 上层随后用刷新得到的令牌 connect（会话更新驱动）：不重复建连。
            client.connect("new-token")
            assertEquals(2, connector.connectCount)
            runCurrent()
            assertTrue(received.none { it.type == "error" })
            assertTrue(halted.isEmpty())
            job.cancel()
            client.disconnect()
        }

    /** 011 T044：服务端 1008 关闭（设备撤销 / 封禁）不再按普通断线退避，立即刷新令牌；被拒则停止并结束会话。 */
    @Test
    fun policyClose1008_refreshesImmediatelyAndHaltsWhenRejected() =
        runTest {
            for (viaClosing in listOf(true, false)) {
                val connector = FakeWebSocketConnector()
                val refresher = FakeRefresher(AccessTokenRefreshResult.Rejected)
                val halted = mutableListOf<String>()
                val client = client(connector, reconnectDelaysMillis = listOf(30_000), refresher = refresher, halted = halted)
                client.connect("token")
                connector.open()
                connector.message("""{"type":"authed","conn_id":"c"}""")
                if (viaClosing) connector.closing(code = 1008) else connector.close(code = 1008)
                runCurrent()
                assertEquals(listOf("token"), refresher.calls)
                assertEquals(listOf("token"), halted)
                assertTrue(client.reconnectHalted)
                advanceTimeBy(60_000)
                runCurrent()
                assertEquals(1, connector.connectCount)
                client.disconnect()
            }
        }

    @Test
    fun refreshRejected_haltsAndEndsSessionUntilConnectAgain() =
        runTest {
            val connector = FakeWebSocketConnector()
            val refresher = FakeRefresher(AccessTokenRefreshResult.Rejected)
            val halted = mutableListOf<String>()
            val client = client(connector, refresher = refresher, halted = halted)
            client.connect("token")
            connector.open()
            connector.message("""{"type":"error","message":"设备已被撤销，连接即将关闭"}""")
            runCurrent()
            assertEquals(listOf("token"), halted)
            assertTrue(client.reconnectHalted)
            assertEquals(WebSocketConnectionStatus.Error, client.status.value)
            client.reconnectNow(WebSocketReconnectTrigger.NetworkRestored)
            client.setAppForeground(false)
            client.setAppForeground(true)
            advanceTimeBy(120_000)
            runCurrent()
            assertEquals(1, connector.connectCount)
            client.connect("token") // 重新登录后上层再次 connect：恢复
            assertFalse(client.reconnectHalted)
            assertEquals(2, connector.connectCount)
            client.disconnect()
        }

    @Test
    fun stillRejectedAfterRefresh_haltsWithSingleRefresh() =
        runTest {
            val connector = FakeWebSocketConnector()
            val refresher = FakeRefresher(AccessTokenRefreshResult.Refreshed("new-token"))
            val halted = mutableListOf<String>()
            val client = client(connector, refresher = refresher, halted = halted)
            client.connect("old-token")
            connector.open()
            connector.message("""{"type":"error","message":"unauthorized"}""")
            runCurrent()
            // 会话更新驱动上层 connect(new-token)，不应重置“本轮已刷新”标记。
            client.connect("new-token")
            connector.open()
            connector.message("""{"type":"error","message":"unauthorized"}""")
            runCurrent()
            advanceTimeBy(120_000)
            runCurrent()
            assertEquals(1, refresher.calls.size)
            assertEquals(listOf("new-token"), halted)
            assertEquals(2, connector.connectCount)
            assertTrue(client.reconnectHalted)
            client.disconnect()
        }

    @Test
    fun refreshFailedTransiently_backsOffWithOldTokenAndMayRefreshAgain() =
        runTest {
            val connector = FakeWebSocketConnector()
            val refresher = FakeRefresher(AccessTokenRefreshResult.Failed)
            val client = client(connector, reconnectDelaysMillis = listOf(500), refresher = refresher)
            client.connect("token")
            connector.open()
            connector.message("""{"type":"error","message":"unauthorized"}""")
            runCurrent()
            assertEquals(1, connector.connectCount)
            advanceTimeBy(500)
            runCurrent()
            assertEquals(2, connector.connectCount)
            connector.open()
            assertEquals("""{"type":"auth","token":"token"}""", connector.socket.sent.first())
            refresher.result = AccessTokenRefreshResult.Refreshed("fresh")
            connector.message("""{"type":"error","message":"unauthorized"}""")
            runCurrent()
            assertEquals(2, refresher.calls.size)
            assertEquals(3, connector.connectCount)
            connector.open()
            assertEquals("""{"type":"auth","token":"fresh"}""", connector.socket.sent.first())
            client.disconnect()
        }

    @Test
    fun refresherThrowing_isTreatedAsTransientFailure() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client =
                client(connector, reconnectDelaysMillis = listOf(500), refresher = FakeRefresher(AccessTokenRefreshResult.Failed, throws = true))
            client.connect("token")
            connector.open()
            connector.message("""{"type":"error","message":"unauthorized"}""")
            runCurrent()
            assertFalse(client.reconnectHalted)
            advanceTimeBy(500)
            runCurrent()
            assertEquals(2, connector.connectCount)
            client.disconnect()
        }

    @Test
    fun handshake401_goesThroughRefresh() =
        runTest {
            val connector = FakeWebSocketConnector()
            val refresher = FakeRefresher(AccessTokenRefreshResult.Refreshed("new-token"))
            val client = client(connector, reconnectDelaysMillis = listOf(60_000), refresher = refresher)
            client.connect("token")
            connector.fail(WebSocketHandshakeException(401, "HTTP 401"))
            runCurrent()
            assertEquals(listOf("token"), refresher.calls)
            assertEquals(2, connector.connectCount)
            client.disconnect()
        }

    @Test
    fun noRefresher_haltsImmediately() =
        runTest {
            val connector = FakeWebSocketConnector()
            val halted = mutableListOf<String>()
            val client = client(connector, halted = halted)
            client.connect("token")
            connector.fail(WebSocketHandshakeException(403, "HTTP 403"))
            advanceTimeBy(60_000)
            runCurrent()
            assertEquals(listOf("token"), halted)
            assertEquals(1, connector.connectCount)
            assertTrue(client.reconnectHalted)
            client.disconnect()
        }

    @Test
    fun upgradeRequired_stopsWithoutScheduling() =
        runTest {
            val sink = MemoryLogSink(java.time.ZoneOffset.UTC)
            AppLog.install(sink)
            try {
                val connector = FakeWebSocketConnector()
                val halted = mutableListOf<String>()
                val client = client(connector, refresher = FakeRefresher(AccessTokenRefreshResult.Refreshed("x")), halted = halted)
                client.connect("token")
                connector.fail(ClientUpgradeRequiredException(message = "upgrade"))
                client.reconnectNow(WebSocketReconnectTrigger.NetworkRestored)
                advanceTimeBy(60_000)
                runCurrent()
                assertEquals(1, connector.connectCount)
                assertTrue(client.reconnectHalted)
                assertTrue(halted.isEmpty()) // 426 不登出
                val lines = sink.records.filter { it.tag == "realtime" }.map { it.message }
                assertTrue(lines.toString(), lines.contains("reconnect stopped reason=upgrade-required"))
                assertTrue(lines.none { it.startsWith("reconnect scheduled") })
                client.disconnect()
            } finally {
                AppLog.install(null)
            }
        }

    @Test
    fun disconnectDuringRefresh_dropsResult() =
        runTest {
            val connector = FakeWebSocketConnector()
            val gate = CompletableDeferred<AccessTokenRefreshResult>()
            val calls = mutableListOf<String>()
            val client =
                client(connector, refresher = { token ->
                    calls += token
                    gate.await()
                })
            client.connect("token")
            connector.open()
            connector.message("""{"type":"error","message":"unauthorized"}""")
            runCurrent()
            assertEquals(listOf("token"), calls)
            client.reconnectNow(WebSocketReconnectTrigger.NetworkRestored) // 刷新中：忽略
            assertEquals(1, connector.connectCount)
            client.disconnect()
            gate.complete(AccessTokenRefreshResult.Refreshed("new"))
            advanceTimeBy(60_000)
            runCurrent()
            assertEquals(1, connector.connectCount)
            assertEquals(WebSocketConnectionStatus.Disconnected, client.status.value)
        }

    @Test
    fun upperLayerConnectWithNewTokenDuringRefresh_supersedesResultWithoutDuplicateOrLoop() =
        runTest {
            val connector = FakeWebSocketConnector()
            val gate = CompletableDeferred<AccessTokenRefreshResult>()
            var calls = 0
            val halted = mutableListOf<String>()
            val client =
                client(connector, halted = halted, refresher = { _ ->
                    calls += 1
                    gate.await()
                })
            client.connect("old")
            connector.open()
            connector.message("""{"type":"error","message":"unauthorized"}""")
            runCurrent()
            // HTTP 层或会话更新先一步换了令牌：上层 connect(new) 立即建连。
            client.connect("new")
            assertEquals(2, connector.connectCount)
            gate.complete(AccessTokenRefreshResult.Refreshed("new"))
            runCurrent()
            assertEquals(2, connector.connectCount) // 迟到的刷新结果被作废
            connector.open()
            connector.message("""{"type":"error","message":"unauthorized"}""")
            runCurrent()
            assertEquals(1, calls) // 本轮已刷新过：直接停止，不再刷新
            assertEquals(listOf("new"), halted)
            client.disconnect()
        }

    @Test
    fun authBranchLogsRefreshOutcome() =
        runTest {
            val sink = MemoryLogSink(java.time.ZoneOffset.UTC)
            AppLog.install(sink)
            try {
                val connector = FakeWebSocketConnector()
                val client = client(connector, refresher = FakeRefresher(AccessTokenRefreshResult.Rejected))
                client.connect("secret-token")
                connector.open()
                connector.message("""{"type":"error","message":"unauthorized"}""")
                runCurrent()
                val lines = sink.records.filter { it.tag == "realtime" }.map { it.message }
                assertTrue(lines.toString(), lines.contains("auth rejected reason=server-error; refreshing token"))
                assertTrue(lines.toString(), lines.contains("token refresh rejected"))
                assertTrue(lines.toString(), lines.contains("reconnect stopped reason=token-refresh-rejected"))
                assertTrue(lines.none { it.contains("secret-token") })
                client.disconnect()
            } finally {
                AppLog.install(null)
            }
        }

    // ---------- 网络恢复检测 ----------

    @Test
    fun networkRestoreDetector_triggersOnlyOnRestoreOrSwitch() {
        val online = NetworkRestoreDetector().apply { seed("100") }
        assertEquals(null, online.onAvailable("100")) // 注册后的初始回调
        assertEquals(null, online.onAvailable("100"))
        assertEquals(WebSocketReconnectTrigger.NetworkChanged, online.onAvailable("101")) // Wi-Fi → 蜂窝
        online.onLost("100") // 旧网络迟到的 onLost 不影响当前
        assertEquals(null, online.onAvailable("101"))
        online.onLost("101")
        assertEquals(WebSocketReconnectTrigger.NetworkRestored, online.onAvailable("102"))

        val offline = NetworkRestoreDetector().apply { seed(null) }
        assertEquals(WebSocketReconnectTrigger.NetworkRestored, offline.onAvailable("7"))

        val unseeded = NetworkRestoreDetector()
        assertEquals(null, unseeded.onAvailable("1"))
        unseeded.seed(null) // 已有状态时播种无效
        assertEquals(null, unseeded.onAvailable("1"))
    }

    private fun TestScope.client(
        connector: FakeWebSocketConnector,
        reconnectDelaysMillis: List<Long>? = listOf(1_000),
        refresher: (suspend (String) -> AccessTokenRefreshResult)? = null,
        halted: MutableList<String> = mutableListOf(),
    ): RedCodeWebSocketClient =
        RedCodeWebSocketClient(
            environment = RedCodeEnvironment.localEmulator(),
            connector = connector,
            scope = this,
            reconnectDelaysMillis = reconnectDelaysMillis,
            random = { 0.5 },
            pushFormat = WebSocketPushFormatPreference(),
            logger = {},
            nowMillis = { testScheduler.currentTime },
            tokenRefresher = refresher,
            onAuthenticationHalted = { halted += it },
        )

    private class FakeRefresher(
        var result: AccessTokenRefreshResult,
        private val throws: Boolean = false,
    ) : suspend (String) -> AccessTokenRefreshResult {
        val calls = mutableListOf<String>()

        override suspend fun invoke(token: String): AccessTokenRefreshResult {
            calls += token
            if (throws) throw java.io.IOException("offline")
            return result
        }
    }
}
