package com.redcode.im.androidapp.realtime

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.logging.AppLog
import com.redcode.im.androidapp.core.logging.MemoryLogSink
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

@OptIn(ExperimentalCoroutinesApi::class)
class RedCodeWebSocketClientTest {
    @Test
    fun buildWebSocketUrl_forcesRequestedFormatAndWebSocketScheme() {
        assertEquals(
            "ws://127.0.0.1:8010/ws?foo=bar&format=proto2",
            RedCodeWebSocketClient.buildWebSocketUrl("http://127.0.0.1:8010/ws?foo=bar&format=json"),
        )
        assertEquals(
            "wss://example.test/ws?format=proto2",
            RedCodeWebSocketClient.buildWebSocketUrl("https://example.test/ws"),
        )
        assertEquals(
            "ws://127.0.0.1:8010/ws?foo=bar&format=json",
            RedCodeWebSocketClient.buildWebSocketUrl("http://127.0.0.1:8010/ws?foo=bar&format=proto", WebSocketPushFormat.Json),
        )
    }

    @Test
    fun connect_sendsAuthAndPingFrames() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector, pingIntervalMillis = 100)

            client.connect(" access-token ")
            connector.open()
            advanceTimeBy(100)
            runCurrent()

            assertEquals("ws://10.0.2.2:8010/ws?format=proto2", connector.lastUrl)
            assertEquals(WebSocketConnectionStatus.Connected, client.status.value)
            assertEquals("""{"type":"auth","token":"access-token"}""", connector.socket.sent[0])
            assertEquals("""{"type":"ping"}""", connector.socket.sent[1])
            client.disconnect()
        }

    @Test
    fun authJoinLeaveTypingAndEvents_updateConnectionState() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector)

            client.connect("token")
            connector.open()
            client.ensureRoomsSubscribed(listOf("room-a", "room-b"))
            connector.message("""{"type":"authed","user_id":"user-1","conn_id":"conn-1"}""")
            connector.message("""{"type":"joined","room_id":"room-a"}""")
            assertTrue(client.setTyping("room-a", true))
            assertFalse(client.setTyping("room-not-joined", true))
            client.ensureRoomsSubscribed(listOf("room-b"), pruneMissing = true)
            connector.message("""{"type":"left","room_id":"room-a"}""")

            val roomAJoins = connector.socket.sent.count { it == """{"type":"join","room_id":"room-a"}""" }
            assertEquals(WebSocketConnectionStatus.Authenticated, client.status.value)
            assertEquals("conn-1", client.connectionId)
            assertEquals(setOf("room-b"), client.desiredRoomsSnapshot())
            assertEquals(emptySet<String>(), client.subscribedRoomsSnapshot())
            assertEquals(1, roomAJoins)
            assertTrue(connector.socket.sent.contains("""{"type":"join","room_id":"room-a"}"""))
            assertTrue(connector.socket.sent.contains("""{"type":"join","room_id":"room-b"}"""))
            assertTrue(connector.socket.sent.contains("""{"type":"typing","room_id":"room-a","is_typing":true}"""))
            assertTrue(connector.socket.sent.contains("""{"type":"leave","room_id":"room-a"}"""))
            assertEquals("left", client.events.value?.type)
            client.disconnect()
        }

    @Test
    fun eventFlow_buffersRapidFramesWithoutDropping() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector)
            val received = mutableListOf<WebSocketServerEvent>()
            val job = launch { client.eventFlow.collect { received += it } }

            client.connect("token")
            connector.open()
            repeat(100) { index ->
                connector.message("""{"type":"message","payload":{"n":$index}}""")
            }
            runCurrent()

            assertEquals(100, received.size)
            assertEquals("message", received.last().type)
            job.cancel()
            client.disconnect()
        }

    @Test
    fun badTextFramesAreDroppedAndLoggedWithoutContentWhileLaterEventsFlow() =
        runTest {
            val connector = FakeWebSocketConnector()
            val logs = mutableListOf<String>()
            val client = client(connector, logs = logs)
            val received = mutableListOf<WebSocketServerEvent>()
            val job = launch { client.eventFlow.collect { received += it } }

            client.connect("token")
            connector.open()
            connector.message("{\"type\":\"message\",\"content\":\"secret") // 截断帧
            connector.message("[1,2,3]") // 合法 JSON 但不是对象
            connector.message("""{"type":"future_event_v9","x":1}""") // 未知事件照常下发，由处理器忽略
            connector.message("""{"type":"message","message_id":"m","room_id":"r","sender_id":"u","content":"ok"}""")
            runCurrent()

            assertEquals(listOf("future_event_v9", "message"), received.map { it.type })
            assertEquals(2, logs.count { it.startsWith("WebSocket text frame dropped") })
            assertTrue(logs.none { it.contains("secret") })
            assertEquals(WebSocketConnectionStatus.Connected, client.status.value)
            job.cancel()
            client.disconnect()
        }

    @Test
    fun serverErrorAndBlankToken_setErrorState() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector)

            client.connect(" ")
            assertEquals(WebSocketConnectionStatus.Error, client.status.value)
            assertEquals("用户未登录", client.lastError)

            client.connect("token")
            connector.open()
            connector.message("""{"type":"error","message":"bad auth"}""")

            assertEquals(WebSocketConnectionStatus.Error, client.status.value)
            assertEquals("bad auth", client.lastError)
            client.disconnect()
        }

    @Test
    fun activeConnectClosingInvalidFramesAndTypingGuardsAreHandled() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector)

            assertFalse(client.setTyping(" ", true))
            client.connect("token")
            client.connect(" token ")
            connector.open()
            connector.closing()
            connector.message("not-json")

            assertEquals(1, connector.connectCount)
            assertEquals(1, connector.socket.closeCount)
            assertEquals(null, client.events.value)
            client.disconnect()
        }

    @Test
    fun disconnectCancelsSocketWhenGracefulCloseFails() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector)

            client.connect("token")
            connector.open()
            connector.socket.closeResult = false
            client.disconnect()

            assertEquals(1, connector.socket.cancelCount)
            assertEquals(WebSocketConnectionStatus.Disconnected, client.status.value)
        }

    @Test
    fun heartbeatTimeout_withoutDownlink_reconnectsAndLogsReason() =
        runTest {
            val sink = MemoryLogSink(java.time.ZoneOffset.UTC)
            AppLog.install(sink, clock = { testScheduler.currentTime })
            try {
                val connector = FakeWebSocketConnector()
                val client = client(connector, pingIntervalMillis = 100, reconnectDelaysMillis = listOf(50), heartbeatTimeoutMillis = 30)
                client.connect("token")
                connector.open()
                connector.message("""{"type":"authed","user_id":"user-1","conn_id":"conn-1"}""")
                // 第一次 ping 后有 pong：不判超时。
                advanceTimeBy(101)
                runCurrent()
                connector.message("""{"type":"pong"}""")
                advanceTimeBy(40)
                runCurrent()
                assertEquals(1, connector.connectCount)
                // 第二次 ping 后 30ms 没有任何下行帧：放弃旧 socket，退避 50ms 后重连。
                advanceTimeBy(100)
                runCurrent()
                assertEquals(1, connector.socketAt(0).cancelCount)
                assertEquals(WebSocketConnectionStatus.Disconnected, client.status.value)
                advanceTimeBy(60)
                runCurrent()
                assertEquals(2, connector.connectCount)
                val lines = sink.records.filter { it.tag == "realtime" }.map { it.message }
                assertTrue(lines.toString(), lines.any { it.startsWith("heartbeat timeout timeout_ms=30 idle_ms=") })
                assertTrue(lines.toString(), lines.any { it.startsWith("connection ended after_ready_ms=") && it.contains("reason=heartbeat timeout") })
                assertTrue(
                    lines.toString(),
                    lines.contains("reconnect scheduled attempt=1 delay_ms=50 immediate=false reason=heartbeat-timeout failures=1"),
                )
                assertTrue(lines.toString(), lines.any { it.startsWith("connect attempt=2 format=proto2 host=10.0.2.2") })
                client.disconnect()
            } finally {
                AppLog.install(null)
            }
        }

    @Test
    fun messageEvent_logsIdsOnly() =
        runTest {
            val sink = MemoryLogSink(java.time.ZoneOffset.UTC)
            AppLog.install(sink)
            try {
                val connector = FakeWebSocketConnector()
                val client = client(connector)
                client.connect("token")
                connector.open()
                connector.message("""{"type":"authed","user_id":"user-1","conn_id":"conn-1"}""")
                connector.message(
                    """{"type":"message","room_id":"room-9","message_id":"msg-7","message_type":"text","sender_id":"user-2","content":"hola secreto","timestamp":"2026-11-23T02:00:00Z"}""",
                )
                connector.message("""{"type":"typing","room_id":"room-9","user_id":"user-2"}""")
                val lines = sink.records.filter { it.tag == "realtime" }.map { it.message }
                assertTrue(lines.toString(), lines.contains("event message room=room-9 msg=msg-7 type=text sender=user-2 server_ts=2026-11-23T02:00:00Z"))
                assertTrue(lines.toString(), lines.contains("state Connecting -> Connected"))
                assertTrue(lines.toString(), lines.contains("state Connected -> Authenticated"))
                assertTrue(lines.none { it.contains("secreto") || it.contains("token") || it.contains("typing") })
                client.disconnect()
                assertTrue(sink.records.last().message, sink.records.any { it.message.startsWith("connection ended after_ready_ms=") && it.message.endsWith("reason=client disconnect") })
            } finally {
                AppLog.install(null)
            }
        }

    @Test
    fun failureSchedulesReconnectUnlessManuallyDisconnected() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector, reconnectDelaysMillis = listOf(100))

            client.connect("token")
            connector.open()
            connector.fail(IllegalStateException("network down"))
            connector.close(0)
            advanceTimeBy(100)
            runCurrent()

            assertEquals(2, connector.connectCount)
            assertEquals("network down", client.lastError)

            connector.open()
            client.disconnect()
            connector.close()
            advanceTimeBy(200)

            assertEquals(2, connector.connectCount)
            assertEquals(WebSocketConnectionStatus.Disconnected, client.status.value)
        }

    @Test
    fun staleCallbacksAfterReconnectAreIgnored() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector, reconnectDelaysMillis = listOf(100, 100))

            client.connect("old-token")
            connector.open(0)
            client.disconnect()
            client.connect("new-token")
            connector.open(1)
            connector.close(0)
            connector.fail(IllegalStateException("stale failure"), index = 0)
            advanceTimeBy(200)
            runCurrent()

            assertEquals(2, connector.connectCount)
            assertEquals(WebSocketConnectionStatus.Connected, client.status.value)
            assertEquals("""{"type":"auth","token":"new-token"}""", connector.socket.sent[0])
            client.disconnect()
        }

    @Test
    fun longOutageContinuesAtCappedIntervalAndRestoresSubscriptions() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector, reconnectDelaysMillis = listOf(100, 200))
            client.ensureRoomsSubscribed(listOf("room-a"))
            client.connect("token")
            repeat(8) { attempt ->
                connector.fail(IllegalStateException("offline"))
                runCurrent()
                val interval = if (attempt == 0) 100L else 200L
                advanceTimeBy(interval - 1)
                runCurrent()
                assertEquals(attempt + 1, connector.connectCount)
                advanceTimeBy(1)
                runCurrent()
                assertEquals(attempt + 2, connector.connectCount)
            }
            connector.open()
            connector.message("""{"type":"authed","conn_id":"recovered"}""")
            assertTrue(connector.socket.sent.contains("""{"type":"join","room_id":"room-a"}"""))
            connector.message("""{"type":"joined","room_id":"room-a"}""")
            assertEquals(setOf("room-a"), client.subscribedRoomsSnapshot())
            connector.fail(IllegalStateException("offline again"))
            runCurrent()
            advanceTimeBy(100)
            runCurrent()
            assertEquals(10, connector.connectCount)
            client.disconnect()
        }

    @Test
    fun disconnectCancelsDelayedReconnectAndIgnoresLateOpen() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector, reconnectDelaysMillis = listOf(100))
            client.connect("token")
            connector.fail(IllegalStateException("offline"))
            runCurrent()
            advanceTimeBy(99)
            client.disconnect()
            connector.open(0)
            connector.message("""{"type":"authed","conn_id":"stale"}""", 0)
            advanceTimeBy(1_000)
            runCurrent()
            assertEquals(1, connector.connectCount)
            assertEquals(WebSocketConnectionStatus.Disconnected, client.status.value)
            assertEquals(null, client.connectionId)
            assertTrue(connector.socket.sent.isEmpty())
        }

    @Test
    fun tokenChangeReplacesConnectionAndIgnoresEveryOldCallback() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector)
            client.connect("old-token")
            connector.open(0)
            connector.message("""{"type":"authed","conn_id":"old"}""", 0)
            client.ensureRoomsSubscribed(listOf("room-a"))
            connector.message("""{"type":"joined","room_id":"room-a"}""", 0)
            val oldSocket = connector.socket
            client.connect("new-token")
            assertEquals(1, oldSocket.closeCount)
            assertEquals(null, client.connectionId)
            assertEquals(emptySet<String>(), client.subscribedRoomsSnapshot())
            connector.open(1)
            connector.open(0)
            connector.message("""{"type":"authed","conn_id":"stale"}""", 0)
            connector.closing(0)
            connector.close(0)
            connector.fail(IllegalStateException("stale failure"), 0)
            advanceTimeBy(2_000)
            runCurrent()
            assertEquals(2, connector.connectCount)
            assertEquals(WebSocketConnectionStatus.Connected, client.status.value)
            assertEquals(null, client.connectionId)
            assertEquals(null, client.lastError)
            assertEquals(listOf("""{"type":"auth","token":"new-token"}"""), connector.socket.sent)
            connector.message("""{"type":"authed","conn_id":"new"}""", 1)
            assertTrue(connector.socket.sent.contains("""{"type":"join","room_id":"room-a"}"""))
            client.disconnect()
        }

    @Test
    fun tokenChangeWhileRetryIsPendingCancelsOldTokenRetry() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector, reconnectDelaysMillis = listOf(100))
            client.connect("old-token")
            connector.fail(IllegalStateException("offline"))
            connector.message("""{"type":"authed","conn_id":"stale"}""", 0)
            assertEquals(WebSocketConnectionStatus.Disconnected, client.status.value)
            runCurrent()
            advanceTimeBy(99)
            client.connect("new-token")
            connector.open()
            advanceTimeBy(1_000)
            runCurrent()
            assertEquals(2, connector.connectCount)
            assertEquals("""{"type":"auth","token":"new-token"}""", connector.socket.sent.first())
            client.disconnect()
        }

    @Test
    fun emptyRetryScheduleDisablesAutomaticReconnect() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector, reconnectDelaysMillis = emptyList())
            client.connect("token")
            connector.fail(IllegalStateException("offline"))
            advanceTimeBy(60_000)
            runCurrent()
            assertEquals(1, connector.connectCount)
            client.connect("token")
            assertEquals(2, connector.connectCount)
            client.disconnect()
        }

    @Test
    fun zeroRetryIntervalStillYieldsBeforeNextConnection() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector, reconnectDelaysMillis = listOf(0))
            client.connect("token")
            connector.fail(IllegalStateException("offline"))
            runCurrent()
            assertEquals(1, connector.connectCount)
            advanceTimeBy(1)
            runCurrent()
            assertEquals(2, connector.connectCount)
            client.disconnect()
        }

    @Test
    fun binaryFrames_areDecodedAndHandledLikeTextFrames() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector)
            val received = mutableListOf<WebSocketServerEvent>()
            val job = launch { client.eventFlow.collect { received += it } }

            client.ensureRoomsSubscribed(listOf("room-a"))
            client.connect("token")
            connector.open()
            connector.binary(event(1, str(1, "user-1") + str(2, "conn-proto")))
            connector.binary(event(2, str(1, "room-a")))
            connector.binary(event(99, str(1, "future-event")))
            connector.message("""{"type":"pong"}""")
            runCurrent()

            assertEquals(WebSocketConnectionStatus.Authenticated, client.status.value)
            assertEquals("conn-proto", client.connectionId)
            assertEquals(setOf("room-a"), client.subscribedRoomsSnapshot())
            assertTrue(connector.socket.sent.contains("""{"type":"join","room_id":"room-a"}"""))
            assertEquals(listOf("authed", "joined", "pong"), received.map { it.type })
            assertEquals(1, connector.connectCount)
            job.cancel()
            client.disconnect()
        }

    /** 未部署 proto2 的旧服务端把未知 format 当 json：proto2 连接上只收到文本帧，也必须正常工作且不触发降级。 */
    @Test
    fun oldServerAnsweringProto2WithTextFrames_worksWithoutFallback() =
        runTest {
            val connector = FakeWebSocketConnector()
            val preference = WebSocketPushFormatPreference()
            val client = client(connector, preference = preference)
            val received = mutableListOf<WebSocketServerEvent>()
            val job = launch { client.eventFlow.collect { received += it } }

            client.ensureRoomsSubscribed(listOf("room-a"))
            client.connect("token")
            assertEquals("ws://10.0.2.2:8010/ws?format=proto2", connector.lastUrl)
            connector.open()
            connector.message("""{"type":"authed","user_id":"user-1","conn_id":"conn-text"}""")
            connector.message("""{"type":"joined","room_id":"room-a"}""")
            connector.message("""{"type":"message","id":"m1","message_id":"m1","room_id":"room-a","sender_id":"user-2","content":"hi","message_type":"text","timestamp":"2026-11-17T00:00:00+00:00","parts":[]}""")
            runCurrent()

            assertEquals(WebSocketConnectionStatus.Authenticated, client.status.value)
            assertEquals("conn-text", client.connectionId)
            assertEquals(setOf("room-a"), client.subscribedRoomsSnapshot())
            assertEquals(listOf("authed", "joined", "message"), received.map { it.type })
            assertEquals(WebSocketPushFormat.Protobuf, preference.current)
            assertEquals(1, connector.connectCount)
            job.cancel()
            client.disconnect()
        }

    @Test
    fun threeConsecutiveBinaryFailuresAfterAuth_fallBackToJsonForProcess() =
        runTest {
            val connector = FakeWebSocketConnector()
            val preference = WebSocketPushFormatPreference()
            val logs = mutableListOf<String>()
            val client = client(connector, preference = preference, logs = logs)

            client.ensureRoomsSubscribed(listOf("room-a"))
            client.connect("token")
            connector.open()
            connector.binary(event(1, str(2, "conn-1")))
            repeat(2) { connector.binary(TRUNCATED) }
            connector.binary(event(9, ByteArray(0)))
            repeat(2) { connector.binary(TRUNCATED) }
            assertEquals(1, connector.connectCount)
            assertEquals(WebSocketConnectionStatus.Authenticated, client.status.value)

            connector.binary(TRUNCATED)

            assertEquals(2, connector.connectCount)
            assertEquals("ws://10.0.2.2:8010/ws?format=json", connector.lastUrl)
            assertEquals(WebSocketPushFormat.Json, preference.current)
            assertEquals(WebSocketConnectionStatus.Connecting, client.status.value)
            assertEquals(5, logs.count { it.startsWith("WebSocket protobuf frame dropped") })
            connector.open()
            connector.message("""{"type":"authed","conn_id":"conn-json"}""")
            assertEquals("conn-json", client.connectionId)
            assertTrue(connector.socket.sent.contains("""{"type":"join","room_id":"room-a"}"""))

            client.disconnect()
            client.connect("token")
            assertEquals("ws://10.0.2.2:8010/ws?format=json", connector.lastUrl)
            client.disconnect()
        }

    @Test
    fun undecodableBinaryFrameBeforeAuth_fallsBackImmediately() =
        runTest {
            val connector = FakeWebSocketConnector()
            val preference = WebSocketPushFormatPreference()
            val client = client(connector, preference = preference)

            client.connect("token")
            connector.open()
            connector.binary(TRUNCATED)

            assertEquals(2, connector.connectCount)
            assertEquals("ws://10.0.2.2:8010/ws?format=json", connector.lastUrl)
            assertEquals(1, connector.socketAt(0).closeCount)
            connector.message("""{"type":"authed","conn_id":"stale"}""", 0)
            assertEquals(null, client.connectionId)

            // 已降级的连接上再收到坏二进制帧只丢弃，不再反复重连。
            connector.open()
            connector.binary(TRUNCATED)
            repeat(3) { connector.binary(TRUNCATED) }
            assertEquals(2, connector.connectCount)
            client.disconnect()
        }

    @Test
    fun presence_sentAfterAuthedAndOnForegroundChanges() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector)
            client.setAppForeground(false)

            client.connect("token")
            connector.open()
            // 鉴权前不上报
            client.setAppForeground(true)
            assertEquals(0, connector.socket.sent.count { it.contains("presence") })

            connector.message("""{"type":"authed","conn_id":"conn-1"}""")
            client.setAppForeground(true) // 未变化不重复发送
            client.setAppForeground(false)
            client.setAppForeground(true)

            assertEquals(
                listOf(
                    """{"type":"presence","state":"foreground"}""",
                    """{"type":"presence","state":"background"}""",
                    """{"type":"presence","state":"foreground"}""",
                ),
                connector.socket.sent.filter { it.contains("presence") },
            )
            client.disconnect()
        }

    @Test
    fun presence_backgroundStateSentOnAuthedAndAgainAfterReconnect() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector, reconnectDelaysMillis = listOf(100))
            client.setAppForeground(false)

            client.connect("token")
            connector.open()
            connector.message("""{"type":"authed","conn_id":"conn-1"}""")
            assertEquals("""{"type":"presence","state":"background"}""", connector.socket.sent.last())

            connector.close()
            advanceTimeBy(100)
            runCurrent()
            assertEquals(2, connector.connectCount)
            connector.open()
            connector.message("""{"type":"authed","conn_id":"conn-2"}""")
            assertEquals("""{"type":"presence","state":"background"}""", connector.socket.sent.last())
            client.disconnect()
        }

    @Test
    fun presenceErrorFromOldServer_isIgnoredWithoutDisconnecting() =
        runTest {
            val connector = FakeWebSocketConnector()
            val client = client(connector)
            val received = mutableListOf<WebSocketServerEvent>()
            val job = launch { client.eventFlow.collect { received += it } }

            client.connect("token")
            connector.open()
            client.ensureRoomsSubscribed(listOf("room-a"))
            connector.message("""{"type":"authed","conn_id":"conn-1"}""")
            connector.message(
                """{"type":"error","message":"Parse error: unknown variant `presence`, expected one of `auth`, `join`"}""",
            )
            runCurrent()

            assertEquals(WebSocketConnectionStatus.Authenticated, client.status.value)
            assertEquals(null, client.lastError)
            assertEquals(1, connector.connectCount)
            assertEquals(0, connector.socket.closeCount)
            assertEquals(listOf("authed"), received.map { it.type })
            // 本连接内不再上报，其它上行照常
            client.setAppForeground(false)
            assertEquals(1, connector.socket.sent.count { it.contains("presence") })
            connector.message("""{"type":"joined","room_id":"room-a"}""")
            client.setTyping("room-a", true)
            assertTrue(connector.socket.sent.contains("""{"type":"typing","room_id":"room-a","is_typing":true}"""))
            job.cancel()
            client.disconnect()
        }

    private fun TestScope.client(
        connector: FakeWebSocketConnector,
        pingIntervalMillis: Long = 30_000,
        reconnectDelaysMillis: List<Long> = listOf(1_000),
        preference: WebSocketPushFormatPreference = WebSocketPushFormatPreference(),
        logs: MutableList<String> = mutableListOf(),
        heartbeatTimeoutMillis: Long = 0,
    ): RedCodeWebSocketClient =
        RedCodeWebSocketClient(
            environment = RedCodeEnvironment.localEmulator(),
            connector = connector,
            scope = this,
            pingIntervalMillis = pingIntervalMillis,
            reconnectDelaysMillis = reconnectDelaysMillis,
            pushFormat = preference,
            logger = { logs += it },
            heartbeatTimeoutMillis = heartbeatTimeoutMillis,
            nowMillis = { testScheduler.currentTime },
        )

    private companion object {
        /** ServerEvent.authed 声明长度 10，但只有 1 字节内容。 */
        val TRUNCATED = byteArrayOf(0x0A, 0x0A, 0x0A)

        fun lengthDelimited(field: Int, bytes: ByteArray): ByteArray = byteArrayOf(((field shl 3) or 2).toByte(), bytes.size.toByte()) + bytes

        fun str(field: Int, value: String): ByteArray = lengthDelimited(field, value.toByteArray())

        fun event(field: Int, body: ByteArray): ByteArray =
            if (field < 16) lengthDelimited(field, body) else byteArrayOf((((field shl 3) or 2) or 0x80).toByte(), (field ushr 4).toByte(), body.size.toByte()) + body
    }
}

internal class FakeWebSocketConnector : WebSocketConnector {
    val socket: FakeWebSocket
        get() = sockets.last()
    private val sockets = mutableListOf<FakeWebSocket>()
    private val listeners = mutableListOf<RedCodeWebSocketListener>()
    var lastUrl = ""
    var connectCount = 0

    override fun connect(url: String, listener: RedCodeWebSocketListener): RedCodeWebSocket {
        val socket = FakeWebSocket()
        sockets += socket
        listeners += listener
        lastUrl = url
        connectCount += 1
        return socket
    }

    fun open(index: Int = listeners.lastIndex) {
        listeners.getOrNull(index)?.onOpen(sockets[index])
    }

    fun message(text: String, index: Int = listeners.lastIndex) {
        listeners.getOrNull(index)?.onMessage(text)
    }

    fun binary(bytes: ByteArray, index: Int = listeners.lastIndex) {
        listeners.getOrNull(index)?.onMessage(bytes)
    }

    fun socketAt(index: Int): FakeWebSocket = sockets[index]

    fun fail(error: Throwable, index: Int = listeners.lastIndex) {
        listeners.getOrNull(index)?.onFailure(error)
    }

    fun closing(index: Int = listeners.lastIndex, code: Int = 1000) {
        listeners.getOrNull(index)?.onClosing(code, "closing")
    }

    fun close(index: Int = listeners.lastIndex, code: Int = 1000) {
        listeners.getOrNull(index)?.onClosed(code, "closed")
    }
}

internal class FakeWebSocket : RedCodeWebSocket {
    val sent = mutableListOf<String>()
    var closeCount = 0
    var cancelCount = 0
    var closeResult = true

    override fun send(text: String): Boolean {
        sent += text
        return true
    }

    override fun close(code: Int, reason: String?): Boolean {
        closeCount += 1
        return closeResult
    }

    override fun cancel() {
        cancelCount += 1
    }
}
