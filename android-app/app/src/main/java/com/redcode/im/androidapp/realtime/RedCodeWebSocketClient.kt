package com.redcode.im.androidapp.realtime

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.logging.AppLog
import com.redcode.im.androidapp.core.logging.logId
import java.net.URI
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.receiveAsFlow
import kotlinx.coroutines.launch
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.jsonPrimitive
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

enum class WebSocketConnectionStatus {
    Connecting,
    Connected,
    Authenticated,
    Disconnected,
    Error,
}

/** WebSocket 下行推送格式；上行始终是文本 JSON。 */
enum class WebSocketPushFormat(val queryValue: String) {
    Protobuf("proto2"),
    Json("json"),
}

/**
 * 推送格式偏好：默认 Protobuf，解码持续失败时在本进程内降级为 JSON（仅内存，不持久化）。
 * 进程内共享 [process]；测试可注入独立实例。
 */
class WebSocketPushFormatPreference {
    @Volatile
    var current: WebSocketPushFormat = WebSocketPushFormat.Protobuf
        private set

    fun fallbackToJson() {
        current = WebSocketPushFormat.Json
    }

    companion object {
        val process = WebSocketPushFormatPreference()
    }
}

data class WebSocketServerEvent(
    val type: String,
    val payload: JsonObject,
)

class RedCodeWebSocketClient(
    private val environment: RedCodeEnvironment,
    private val connector: WebSocketConnector = OkHttpWebSocketConnector(),
    private val scope: CoroutineScope = CoroutineScope(SupervisorJob() + Dispatchers.IO),
    private val json: Json =
        Json {
            ignoreUnknownKeys = true
        },
    private val pingIntervalMillis: Long = 30_000,
    /**
     * 测试用固定退避序列（最后一项重复，空表关闭自动重连）。null（生产默认）时按 [reconnectPolicy]
     * 指数退避 + 抖动，不设最大次数（016 FR-040）。
     */
    private val reconnectDelaysMillis: List<Long>? = null,
    private val reconnectPolicy: WebSocketReconnectPolicy = WebSocketReconnectPolicy.Default,
    /** 抖动随机源，取 `[0, 1)`；测试可固定。 */
    private val random: () -> Double = { kotlin.random.Random.nextDouble() },
    private val pushFormat: WebSocketPushFormatPreference = WebSocketPushFormatPreference.process,
    private val logger: (String) -> Unit = ::logRealtimeWarning,
    /**
     * 心跳超时：发出 ping 后这么久没有任何下行帧（pong 或其它事件）就判定连接已静默失效，断开并按退避重连。
     * 0 关闭（单测默认）；生产由 AppContainer 传入 [DEFAULT_HEARTBEAT_TIMEOUT_MILLIS]（与桌面端一样在 ping 后等待固定时长）。
     */
    private val heartbeatTimeoutMillis: Long = 0,
    private val nowMillis: () -> Long = System::currentTimeMillis,
    /**
     * 实时连接鉴权失败（`unauthorized`、设备撤销、握手 401/403）时调用一次，用失效令牌换新令牌。
     * null 时鉴权失败直接停止重连。
     */
    private val tokenRefresher: (suspend (staleToken: String) -> AccessTokenRefreshResult)? = null,
    /**
     * 鉴权失败且无法恢复（刷新被拒、刷新后仍被拒、无刷新器）时通知上层回到登录；参数为被拒的令牌。
     * 只结束会话，不清本机数据（与手动退出区分，对齐 iOS）。
     */
    private val onAuthenticationHalted: (rejectedToken: String) -> Unit = {},
) {
    private val statusState = MutableStateFlow(WebSocketConnectionStatus.Disconnected)
    private val eventState = MutableStateFlow<WebSocketServerEvent?>(null)
    private val eventChannel = Channel<WebSocketServerEvent>(Channel.UNLIMITED)
    private val desiredRooms = linkedSetOf<String>()
    private val subscribedRooms = linkedSetOf<String>()
    private val pendingRooms = linkedSetOf<String>()
    private var socket: RedCodeWebSocket? = null
    private var pingJob: Job? = null
    private var reconnectJob: Job? = null
    private var manualClose = false
    private var authToken: String? = null
    /** 上次 authed 之后已排期的重连次数；下一次重连的序号为 +1。 */
    private var reconnectAttempts = 0
    /** 非 null 表示已停止自动重连（鉴权无法恢复、426）；只有上层再次 connect 才恢复。 */
    private var haltReason: String? = null
    private var refreshJob: Job? = null
    /** 本轮（上次 authed 之后）是否已刷新过令牌：每轮最多刷新一次，防死循环。 */
    private var refreshUsedThisRound = false
    /** 本客户端刷新得到的令牌：上层随后用它 connect 时不重置本轮刷新标记。 */
    private var refreshedToken: String? = null
    private var connectionGeneration = 0
    private var connectionFormat = WebSocketPushFormat.Protobuf
    private var consecutiveBinaryFailures = 0
    private var appForeground = true
    private var presenceUnsupported = false

    // ---- 诊断日志（T040）----
    private var connectAttempt = 0
    private var readyAtMillis: Long? = null
    private var endReason: String? = null
    private var downlinkFrames = 0L
    private var lastDownlinkAtMillis = 0L
    private var heartbeatDeadlineJob: Job? = null

    val status: StateFlow<WebSocketConnectionStatus> = statusState.asStateFlow()

    /** 是否已停止自动重连（鉴权无法恢复或需要升级）。 */
    val reconnectHalted: Boolean
        @Synchronized get() = haltReason != null
    val events: StateFlow<WebSocketServerEvent?> = eventState.asStateFlow()
    val eventFlow: Flow<WebSocketServerEvent> = eventChannel.receiveAsFlow()
    var connectionId: String? = null
        private set
    var lastError: String? = null
        private set

    @Synchronized
    fun connect(token: String) {
        connectInternal(token, force = false, external = true)
    }

    /**
     * 立即重连（网络恢复、回到前台）：未连接时取消退避等待并立即建连，退避从头计数。
     * 已连接/握手中、手动断开、已停止或正在刷新令牌时什么都不做。
     */
    @Synchronized
    fun reconnectNow(trigger: WebSocketReconnectTrigger) {
        val token = authToken ?: return
        if (manualClose || haltReason != null || refreshJob != null) return
        if (socket != null || statusState.value in ACTIVE_STATUSES) return
        AppLog.i("realtime", "reconnect now reason=${trigger.reason} pending_attempt=$reconnectAttempts")
        reconnectJob?.cancel()
        reconnectJob = null
        reconnectAttempts = 0
        connectInternal(token, force = true)
    }

    @Synchronized
    private fun connectInternal(token: String, force: Boolean, external: Boolean = false) {
        val normalized = token.trim()
        if (normalized.isBlank()) {
            lastError = AppText.string(R.string.g4_ws_not_logged_in)
            setStatus(WebSocketConnectionStatus.Error)
            return
        }
        if (!force && authToken == normalized && statusState.value in ACTIVE_STATUSES) {
            return
        }

        val tokenChanged = authToken != normalized
        authToken = normalized
        manualClose = false
        haltReason = null
        if (external && tokenChanged) {
            // 上层换了令牌：在途刷新作废（结果回来时因令牌不符被忽略）。
            // 刷新期间或本客户端刚刷新得到的令牌不重置本轮刷新标记，避免“刷新成功但实时仍被拒”无限循环。
            val refreshing = refreshJob != null
            refreshJob = null
            if (!refreshing && normalized != refreshedToken) refreshUsedThisRound = false
        }
        reconnectJob?.cancel()
        reconnectJob = null
        stopPing()
        val generation = nextGeneration()
        val previousSocket = socket
        socket = null
        if (readyAtMillis != null) {
            endReason = "connection replaced"
            logConnectionEnded()
        }
        endReason = null
        if (previousSocket?.close(1000, "connection replaced") != true) {
            previousSocket?.cancel()
        }
        subscribedRooms.clear()
        pendingRooms.clear()
        connectionId = null
        if (tokenChanged) {
            reconnectAttempts = 0
            connectAttempt = 0
        }
        connectionFormat = pushFormat.current
        consecutiveBinaryFailures = 0
        presenceUnsupported = false
        connectAttempt += 1
        AppLog.i(
            "realtime",
            "connect attempt=$connectAttempt format=${connectionFormat.queryValue} host=${hostForLog(environment.wsUrl)}" +
                if (force) " forced=true" else "",
        )
        setStatus(WebSocketConnectionStatus.Connecting)
        val connectedSocket =
            connector.connect(
                buildWebSocketUrl(environment.wsUrl, connectionFormat),
                object : RedCodeWebSocketListener {
                    override fun onOpen(webSocket: RedCodeWebSocket) {
                        handleOpen(generation, webSocket, normalized)
                    }

                    override fun onMessage(text: String) {
                        handleTextFrame(generation, text)
                    }

                    override fun onMessage(bytes: ByteArray) {
                        handleBinaryFrame(generation, bytes)
                    }

                    override fun onClosing(code: Int, reason: String) {
                        handleClosing(generation, code, reason)
                    }

                    override fun onClosed(code: Int, reason: String) {
                        handleClosed(generation, code)
                    }

                    override fun onFailure(error: Throwable) {
                        handleFailure(generation, error)
                    }
                },
            )
        if (isCurrentGeneration(generation)) {
            socket = connectedSocket
        } else if (!connectedSocket.close(1000, "stale connection")) {
            connectedSocket.cancel()
        }
    }

    @Synchronized
    fun disconnect() {
        if (socket != null || statusState.value != WebSocketConnectionStatus.Disconnected) {
            endReason = "client disconnect"
            logConnectionEnded()
            AppLog.i("realtime", "disconnect requested")
        }
        endReason = null
        connectAttempt = 0
        manualClose = true
        authToken = null
        reconnectAttempts = 0
        haltReason = null
        refreshJob?.cancel()
        refreshJob = null
        refreshUsedThisRound = false
        refreshedToken = null
        reconnectJob?.cancel()
        reconnectJob = null
        stopPing()
        nextGeneration()
        desiredRooms.clear()
        subscribedRooms.clear()
        pendingRooms.clear()
        connectionId = null
        val currentSocket = socket
        if (currentSocket?.close(1000, "client disconnect") != true) {
            currentSocket?.cancel()
        }
        socket = null
        setStatus(WebSocketConnectionStatus.Disconnected)
    }

    @Synchronized
    fun ensureRoomsSubscribed(roomIds: Iterable<String>, pruneMissing: Boolean = false) {
        val targets = roomIds.map { it.trim() }.filter { it.isNotBlank() }.toSet()
        if (pruneMissing) {
            val removed = desiredRooms.filterNot { it in targets }
            removed.forEach { roomId ->
                desiredRooms.remove(roomId)
                subscribedRooms.remove(roomId)
                pendingRooms.remove(roomId)
                sendLeave(roomId)
            }
        }
        targets.forEach { roomId ->
            desiredRooms.add(roomId)
            if (statusState.value == WebSocketConnectionStatus.Authenticated &&
                roomId !in subscribedRooms &&
                roomId !in pendingRooms
            ) {
                pendingRooms.add(roomId)
                sendJoin(roomId)
            }
        }
    }

    @Synchronized
    fun setTyping(roomId: String, isTyping: Boolean): Boolean {
        val normalized = roomId.trim()
        if (normalized.isBlank() || statusState.value != WebSocketConnectionStatus.Authenticated || normalized !in subscribedRooms) {
            return false
        }
        return sendPayload(
            mapOf(
                "type" to JsonPrimitive("typing"),
                "room_id" to JsonPrimitive(normalized),
                "is_typing" to JsonPrimitive(isTyping),
            ),
        )
    }

    /**
     * App 前后台变化（在线状态上报）。WebSocket 在后台仍保持连接，所以必须显式告诉服务端；
     * 鉴权成功后会先补发一次当前状态，这里只在状态真正变化且已鉴权时发送。
     */
    @Synchronized
    fun setAppForeground(foreground: Boolean) {
        if (appForeground == foreground) return
        appForeground = foreground
        AppLog.i("realtime", "presence foreground=$foreground state=${statusState.value}")
        if (statusState.value == WebSocketConnectionStatus.Authenticated) sendPresence()
        // 后台 → 前台：连接已断开（退避等待中）时立即重连。
        if (foreground) reconnectNow(WebSocketReconnectTrigger.Foreground)
    }

    @Synchronized
    fun subscribedRoomsSnapshot(): Set<String> = subscribedRooms.toSet()

    @Synchronized
    fun desiredRoomsSnapshot(): Set<String> = desiredRooms.toSet()

    @Synchronized
    private fun handleOpen(generation: Int, webSocket: RedCodeWebSocket, token: String) {
        if (!isCurrentGeneration(generation)) {
            webSocket.close(1000, "stale connection")
            return
        }
        socket = webSocket
        setStatus(WebSocketConnectionStatus.Connected)
        sendPayload(mapOf("type" to JsonPrimitive("auth"), "token" to JsonPrimitive(token)))
        startPing(generation)
    }

    @Synchronized
    private fun handleClosing(generation: Int, code: Int, reason: String) {
        if (!isCurrentGeneration(generation)) return
        val text = "closed by peer closeCode=$code closeReason=${reason.ifBlank { "-" }}"
        endReason = text
        AppLog.w("realtime", text)
        val closing = socket
        // 对端已发关闭帧：立即拆除并回关闭帧（固定 1000，1005 等保留码不能回发），不等 onClosed。
        tearDownConnection()
        closing?.close(1000, null)
        val kind = WebSocketDisconnectClassifier.classifyClose(code)
        if (kind == WebSocketDisconnectKind.AuthenticationRejected) {
            handleAuthenticationRejected("server-close-$code")
            return
        }
        scheduleReconnect(reason = "server-close-$code", immediate = kind is WebSocketDisconnectKind.ServerRestart)
    }

    @Synchronized
    private fun handleFailure(generation: Int, error: Throwable) {
        if (!isCurrentGeneration(generation)) return
        if (endReason == null) endReason = "socket error ${error.javaClass.simpleName}: ${error.message ?: "-"}"
        AppLog.w("realtime", "socket failure ready=${readyAtMillis != null} attempt=$connectAttempt", error)
        lastError = error.message ?: AppText.string(R.string.g4_ws_connection_error)
        setStatus(WebSocketConnectionStatus.Error)
        when (WebSocketDisconnectClassifier.classifyFailure(error)) {
            WebSocketDisconnectKind.UpgradeRequired -> {
                tearDownConnection()
                haltReconnect("upgrade-required")
            }
            WebSocketDisconnectKind.AuthenticationRejected ->
                handleAuthenticationRejected("handshake-http-${(error as? WebSocketHandshakeException)?.statusCode ?: "-"}")
            else -> {
                tearDownConnection()
                scheduleReconnect(reason = "socket-error-${error.javaClass.simpleName}")
            }
        }
    }

    @Synchronized
    private fun handleTextFrame(generation: Int, text: String) {
        if (!isCurrentGeneration(generation)) return
        markDownlink()
        val payload =
            runCatching { json.parseToJsonElement(text) as? JsonObject }
                .getOrNull()
                ?: run {
                    // 坏帧只丢弃这一帧并记日志（只记长度，不含内容），连接与后续事件不受影响。
                    logger("WebSocket text frame dropped (${text.length} chars): not a JSON object")
                    return
                }
        handleEventPayload(payload)
    }

    /** proto 连接的二进制推送：还原为 JSON 同形对象后走与文本帧相同的处理。 */
    @Synchronized
    private fun handleBinaryFrame(generation: Int, bytes: ByteArray) {
        if (!isCurrentGeneration(generation)) return
        markDownlink()
        when (val result = ProtobufServerEventDecoder.decode(bytes)) {
            is ProtobufDecodeResult.Event -> {
                consecutiveBinaryFailures = 0
                handleEventPayload(result.payload)
            }
            ProtobufDecodeResult.Ignored -> consecutiveBinaryFailures = 0
            is ProtobufDecodeResult.Failure -> handleBinaryDecodeFailure(result.reason, bytes.size)
        }
    }

    private fun handleBinaryDecodeFailure(reason: String, size: Int) {
        consecutiveBinaryFailures += 1
        logger("WebSocket protobuf frame dropped (${size}B): $reason")
        AppLog.w("realtime", "protobuf frame dropped consecutive=$consecutiveBinaryFailures bytes=$size")
        if (connectionFormat != WebSocketPushFormat.Protobuf) return
        // 鉴权前的帧无法解析意味着 authed 可能丢失，立即降级；鉴权后连续失败达到阈值才降级。
        val authMissing = statusState.value != WebSocketConnectionStatus.Authenticated
        if (!authMissing && consecutiveBinaryFailures < MAX_CONSECUTIVE_BINARY_FAILURES) return
        val token = authToken ?: return
        if (manualClose) return
        logger("WebSocket protobuf push disabled for this process; reconnecting with format=json")
        AppLog.w("realtime", "protobuf disabled, fallback format=json")
        endReason = "protobuf decode failed"
        logConnectionEnded()
        endReason = null
        pushFormat.fallbackToJson()
        connectInternal(token, force = true)
    }

    private fun handleEventPayload(payload: JsonObject) {
        val type = payload["type"]?.jsonPrimitive?.contentOrNull ?: return
        val event = WebSocketServerEvent(type = type, payload = payload)
        when (type) {
            "authed" -> {
                connectionId = payload["conn_id"]?.jsonPrimitive?.contentOrNull
                reconnectAttempts = 0
                refreshUsedThisRound = false
                refreshedToken = null
                readyAtMillis = nowMillis()
                endReason = null
                AppLog.i(
                    "realtime",
                    "authenticated attempt=$connectAttempt conn=${logId(connectionId)} rooms=${desiredRooms.size} foreground=$appForeground",
                )
                connectAttempt = 0
                setStatus(WebSocketConnectionStatus.Authenticated)
                ensureRoomsSubscribed(desiredRooms)
                sendPresence()
            }
            "joined" -> {
                val roomId = payload["room_id"]?.jsonPrimitive?.contentOrNull
                if (!roomId.isNullOrBlank()) {
                    pendingRooms.remove(roomId)
                    subscribedRooms.add(roomId)
                }
            }
            "left" -> {
                val roomId = payload["room_id"]?.jsonPrimitive?.contentOrNull
                if (!roomId.isNullOrBlank()) {
                    pendingRooms.remove(roomId)
                    subscribedRooms.remove(roomId)
                }
            }
            "error" -> {
                // 旧服务端不认识 presence 上行，会回 Parse error（含 `presence`）。连接仍然可用：
                // 不改连接状态、不对外分发，本连接内不再上报。
                if (isPresenceError(payload)) {
                    presenceUnsupported = true
                    logger("WebSocket presence uplink rejected by server; disabled for this connection")
                    AppLog.w("realtime", "presence uplink rejected by server; disabled for this connection")
                    return
                }
                val message = payload["message"]?.jsonPrimitive?.contentOrNull
                if (WebSocketDisconnectClassifier.isAuthenticationError(message)) {
                    // 鉴权失败（auth 被拒/设备撤销）：不对外分发，拆除连接走刷新令牌流程。
                    AppLog.w("realtime", "server auth error ready=${readyAtMillis != null} message=${message ?: "-"}")
                    lastError = message ?: AppText.string(R.string.g4_ws_server_error)
                    endReason = "server auth error"
                    handleAuthenticationRejected("server-error")
                    return
                }
                AppLog.w(
                    "realtime",
                    "server error event ready=${readyAtMillis != null} message=${payload["message"]?.jsonPrimitive?.contentOrNull ?: "-"}",
                )
                lastError = payload["message"]?.jsonPrimitive?.contentOrNull ?: AppText.string(R.string.g4_ws_server_error)
                setStatus(WebSocketConnectionStatus.Error)
            }
        }
        logEvent(type, payload)
        eventState.value = event
        eventChannel.trySend(event)
    }

    /** 业务事件只记类型与 ID；`message` 记 room/msg/类型/发送者/服务端时间，不记正文。输入中、在线状态等高频事件不记。 */
    private fun logEvent(type: String, payload: JsonObject) {
        if (type in UNLOGGED_EVENT_TYPES) return
        fun field(key: String) = (payload[key] as? JsonPrimitive)?.contentOrNull
        if (type == "message") {
            AppLog.i(
                "realtime",
                "event message room=${logId(field("room_id"))} msg=${logId(field("message_id") ?: field("id"))} " +
                    "type=${logId(field("message_type"))} sender=${logId(field("sender_id"))} " +
                    "server_ts=${logId(field("timestamp") ?: field("created_at"))}",
            )
        } else {
            AppLog.i("realtime", "event $type room=${logId(field("room_id"))} msg=${logId(field("message_id"))}")
        }
    }

    private fun setStatus(value: WebSocketConnectionStatus) {
        val previous = statusState.value
        statusState.value = value
        if (previous != value) AppLog.i("realtime", "state $previous -> $value")
    }

    private fun markDownlink() {
        downlinkFrames += 1
        lastDownlinkAtMillis = nowMillis()
        heartbeatDeadlineJob?.cancel()
        heartbeatDeadlineJob = null
    }

    /** 已鉴权的连接结束：记持续时长与原因（只记一次）。 */
    private fun logConnectionEnded() {
        val readyAt = readyAtMillis ?: return
        readyAtMillis = null
        // 与桌面端一致：已就绪的连接断开算一次失败，下一次建连记为第 2 次。
        connectAttempt = 1
        AppLog.i("realtime", "connection ended after_ready_ms=${nowMillis() - readyAt} reason=${endReason ?: "unknown"}")
    }

    @Synchronized
    private fun handleClosed(generation: Int, code: Int) {
        if (!isCurrentGeneration(generation)) return
        if (endReason == null) endReason = "closed closeCode=$code"
        tearDownConnection()
        val kind = WebSocketDisconnectClassifier.classifyClose(code)
        if (kind == WebSocketDisconnectKind.AuthenticationRejected) {
            handleAuthenticationRejected("close-$code")
            return
        }
        scheduleReconnect(reason = "close-$code", immediate = kind is WebSocketDisconnectKind.ServerRestart)
    }

    /** 拆除当前连接（作废本代回调、停心跳、清订阅），状态置为 Disconnected；不排期重连。 */
    private fun tearDownConnection() {
        if (endReason == null) endReason = "closed"
        logConnectionEnded()
        endReason = null
        nextGeneration()
        stopPing()
        socket = null
        subscribedRooms.clear()
        pendingRooms.clear()
        connectionId = null
        setStatus(WebSocketConnectionStatus.Disconnected)
    }

    /**
     * 排期一次重连，同一时刻最多一个排期。[immediate]（服务端 1001/1012/1013）只在本轮第一次断开时
     * 不等待；连续被重启关闭则回到退避，避免对仍在重启的节点空转。
     */
    private fun scheduleReconnect(reason: String, immediate: Boolean = false) {
        val token = authToken ?: return
        if (manualClose || haltReason != null || refreshJob != null) return
        val attempt = (reconnectAttempts + 1).coerceAtMost(MAX_TRACKED_ATTEMPTS)
        val useImmediate = immediate && reconnectAttempts == 0
        val delayMillis = if (useImmediate) 0L else backoffDelayMillis(attempt) ?: return
        reconnectAttempts = attempt
        AppLog.i(
            "realtime",
            "reconnect scheduled attempt=$attempt delay_ms=$delayMillis immediate=$useImmediate reason=$reason failures=$connectAttempt",
        )
        val generation = connectionGeneration
        reconnectJob?.cancel()
        reconnectJob =
            scope.launch {
                if (delayMillis > 0) delay(delayMillis)
                synchronized(this@RedCodeWebSocketClient) {
                    if (!manualClose && haltReason == null && isCurrentGeneration(generation) && authToken == token) {
                        reconnectJob = null
                        connectInternal(token, force = true)
                    }
                }
            }
    }

    /** 第 [attempt] 次重连的等待时长；测试序列为空表时返回 null（关闭自动重连）。 */
    private fun backoffDelayMillis(attempt: Int): Long? {
        val fixed = reconnectDelaysMillis
        val value =
            if (fixed != null) {
                if (fixed.isEmpty()) return null
                fixed[(attempt - 1).coerceIn(0, fixed.lastIndex)]
            } else {
                reconnectPolicy.delayMillis(attempt, random())
            }
        return value.coerceAtLeast(1)
    }

    /** 停止自动重连：只有上层再次 connect 才恢复。 */
    private fun haltReconnect(reason: String) {
        haltReason = reason
        reconnectJob?.cancel()
        reconnectJob = null
        setStatus(WebSocketConnectionStatus.Error)
        AppLog.w("realtime", "reconnect stopped reason=$reason")
    }

    /**
     * 实时连接鉴权失败：拆除连接后用失效令牌刷新一次。刷新成功用新令牌立即重连；
     * 被拒、本轮已刷新过或没有刷新器则停止并通知上层回登录；暂时失败按退避用旧令牌重试，下次被拒可再刷新。
     */
    private fun handleAuthenticationRejected(reason: String) {
        val token = authToken ?: return
        val rejected = socket
        tearDownConnection()
        if (rejected?.close(1000, "auth rejected") == false) rejected.cancel()
        reconnectJob?.cancel()
        reconnectJob = null
        val refresher = tokenRefresher
        if (refresher == null || refreshUsedThisRound) {
            AppLog.w("realtime", "auth rejected reason=$reason; refresh unavailable")
            haltReconnect(if (refresher == null) "auth-rejected-no-refresher" else "auth-rejected-after-refresh")
            onAuthenticationHalted(token)
            return
        }
        refreshUsedThisRound = true
        AppLog.w("realtime", "auth rejected reason=$reason; refreshing token")
        val job =
            scope.launch(start = CoroutineStart.LAZY) {
                val result =
                    try {
                        refresher(token)
                    } catch (cancelled: CancellationException) {
                        throw cancelled
                    } catch (error: Exception) {
                        AppLog.w("realtime", "token refresh threw ${error.javaClass.simpleName}")
                        AccessTokenRefreshResult.Failed
                    }
                val self = coroutineContext[Job]
                synchronized(this@RedCodeWebSocketClient) {
                    if (refreshJob !== self) return@launch
                    refreshJob = null
                    if (manualClose || authToken != token || haltReason != null) return@launch
                    onTokenRefreshResult(token, result)
                }
            }
        refreshJob = job
        job.start()
    }

    private fun onTokenRefreshResult(staleToken: String, result: AccessTokenRefreshResult) {
        when (result) {
            is AccessTokenRefreshResult.Refreshed -> {
                val fresh = result.accessToken.trim()
                if (fresh.isBlank()) {
                    onTokenRefreshResult(staleToken, AccessTokenRefreshResult.Rejected)
                    return
                }
                AppLog.i("realtime", "token refreshed; reconnect now")
                refreshedToken = fresh
                reconnectAttempts = 0
                connectInternal(fresh, force = true)
            }
            AccessTokenRefreshResult.Rejected -> {
                AppLog.w("realtime", "token refresh rejected")
                haltReconnect("token-refresh-rejected")
                onAuthenticationHalted(staleToken)
            }
            AccessTokenRefreshResult.Failed -> {
                AppLog.w("realtime", "token refresh failed; retry with backoff")
                refreshUsedThisRound = false
                scheduleReconnect(reason = "token-refresh-failed")
            }
        }
    }

    @Synchronized
    private fun startPing(generation: Int) {
        stopPing()
        pingJob =
            scope.launch {
                while (true) {
                    delay(pingIntervalMillis)
                    synchronized(this@RedCodeWebSocketClient) {
                        if (!isCurrentGeneration(generation)) return@launch
                        val sent = sendPayload(mapOf("type" to JsonPrimitive("ping")))
                        if (!sent) AppLog.w("realtime", "ping send failed state=${statusState.value}")
                        armHeartbeatDeadline(generation)
                    }
                }
            }
    }

    /** ping 发出后武装超时；已有在等的超时不顺延（避免持续 ping 把失效判定一直往后推）。 */
    private fun armHeartbeatDeadline(generation: Int) {
        if (heartbeatTimeoutMillis <= 0 || heartbeatDeadlineJob != null) return
        val framesAtPing = downlinkFrames
        heartbeatDeadlineJob =
            scope.launch {
                delay(heartbeatTimeoutMillis)
                synchronized(this@RedCodeWebSocketClient) {
                    if (!isCurrentGeneration(generation) || manualClose || downlinkFrames != framesAtPing) return@launch
                    heartbeatDeadlineJob = null
                    val idle = if (lastDownlinkAtMillis > 0) "${nowMillis() - lastDownlinkAtMillis}" else "-"
                    val text = "heartbeat timeout timeout_ms=$heartbeatTimeoutMillis idle_ms=$idle"
                    endReason = text
                    AppLog.w("realtime", text)
                    // 静默失效的连接：放弃旧 socket，走与断线相同的重连路径。
                    val stale = socket
                    socket = null
                    stale?.cancel()
                    lastError = AppText.string(R.string.g4_ws_connection_error)
                    setStatus(WebSocketConnectionStatus.Error)
                    tearDownConnection()
                    scheduleReconnect(reason = "heartbeat-timeout")
                }
            }
    }

    @Synchronized
    private fun stopPing() {
        pingJob?.cancel()
        pingJob = null
        heartbeatDeadlineJob?.cancel()
        heartbeatDeadlineJob = null
    }

    private fun sendPresence() {
        if (presenceUnsupported) return
        sendPayload(
            mapOf(
                "type" to JsonPrimitive("presence"),
                "state" to JsonPrimitive(if (appForeground) "foreground" else "background"),
            ),
        )
    }

    private fun isPresenceError(payload: JsonObject): Boolean =
        payload["message"]?.jsonPrimitive?.contentOrNull?.contains("presence", ignoreCase = true) == true

    private fun sendJoin(roomId: String) {
        sendPayload(mapOf("type" to JsonPrimitive("join"), "room_id" to JsonPrimitive(roomId)))
    }

    private fun sendLeave(roomId: String) {
        sendPayload(mapOf("type" to JsonPrimitive("leave"), "room_id" to JsonPrimitive(roomId)))
    }

    @Synchronized
    private fun sendPayload(payload: Map<String, JsonElement>): Boolean =
        socket?.send(JsonObject(payload).toString()) ?: false

    private fun nextGeneration(): Int {
        connectionGeneration += 1
        return connectionGeneration
    }

    private fun isCurrentGeneration(generation: Int): Boolean = generation == connectionGeneration

    companion object {
        private const val MAX_CONSECUTIVE_BINARY_FAILURES = 3
        private const val MAX_TRACKED_ATTEMPTS = 1_000_000

        private val ACTIVE_STATUSES =
            setOf(WebSocketConnectionStatus.Connecting, WebSocketConnectionStatus.Connected, WebSocketConnectionStatus.Authenticated)

        /** 生产心跳超时：ping 后 10 秒内没有任何下行帧即判定失效（ping 间隔 30 秒）。 */
        const val DEFAULT_HEARTBEAT_TIMEOUT_MILLIS = 10_000L

        /** 高频或无诊断价值的事件不写日志（鉴权、错误、加入/离开另有专门记录或无需记录）。 */
        private val UNLOGGED_EVENT_TYPES =
            setOf(
                "pong", "typing", "typing_start", "typing_stop", "presence", "presence_update",
                "user_presence", "online_status", "joined", "left", "authed", "error",
            )

        private fun hostForLog(url: String): String = runCatching { URI(url).host }.getOrNull() ?: "-"

        fun buildWebSocketUrl(
            rawUrl: String,
            format: WebSocketPushFormat = WebSocketPushFormat.Protobuf,
        ): String {
            val uri = URI(rawUrl)
            val scheme =
                when (uri.scheme?.lowercase()) {
                    "http" -> "ws"
                    "https" -> "wss"
                    else -> uri.scheme ?: "ws"
                }
            val query =
                uri.rawQuery
                    ?.split("&")
                    ?.filter { it.isNotBlank() && !it.startsWith("format=") }
                    .orEmpty() + "format=${format.queryValue}"
            return URI(
                scheme,
                uri.userInfo,
                uri.host,
                uri.port,
                uri.path?.ifBlank { "/ws" } ?: "/ws",
                query.joinToString("&"),
                uri.fragment,
            ).toString()
        }
    }
}

private fun logRealtimeWarning(message: String) {
    if (!com.redcode.im.androidapp.BuildConfig.DEBUG) return
    runCatching { android.util.Log.w("RedCodeWebSocket", message) }
}

private val JsonPrimitive.contentOrNull: String?
    get() = runCatching { content }.getOrNull()
