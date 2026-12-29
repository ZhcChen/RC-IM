import Foundation
import os
import RedCodeCore

private let webSocketLogger = Logger(subsystem: "com.redcode.im", category: "WebSocket")

public struct WebSocketClientSnapshot: Equatable, Sendable {
    public let status: WebSocketConnectionStatus
    public let connectionID: String?
    public let lastError: String
    public let desiredRooms: Set<String>
    public let subscribedRooms: Set<String>
    public let pendingRooms: Set<String>
    public let reconnectAttempts: Int
    /// 自动重连已停止（鉴权失败且刷新失败、客户端版本过低），需上层重新 `connect()`。
    public let reconnectHalted: Bool

    public init(
        status: WebSocketConnectionStatus,
        connectionID: String? = nil,
        lastError: String = "",
        desiredRooms: Set<String> = [],
        subscribedRooms: Set<String> = [],
        pendingRooms: Set<String> = [],
        reconnectAttempts: Int = 0,
        reconnectHalted: Bool = false
    ) {
        self.status = status
        self.connectionID = connectionID
        self.lastError = lastError
        self.desiredRooms = desiredRooms
        self.subscribedRooms = subscribedRooms
        self.pendingRooms = pendingRooms
        self.reconnectAttempts = reconnectAttempts
        self.reconnectHalted = reconnectHalted
    }
}

/// 上行 `presence` 帧的前后台状态（App 前台 = `scenePhase` 为 active/inactive）。
public enum WebSocketPresenceState: String, Equatable, Sendable {
    case foreground
    case background
}

/// 实时连接客户端。
///
/// 重连策略（016 FR-040）：不设最大次数，按 `WebSocketReconnectPolicy` 指数退避 + 抖动（默认 1 s 起、上限 30 s）；
/// 服务端优雅停机关闭码（1001/1012/1013）立即重连；网络恢复、回到前台由上层调用 `reconnectNow` 立即重连；
/// 鉴权被拒（`unauthorized`、设备撤销、握手 401/403）先刷新令牌，刷新被拒或刷新后仍被拒即停止，交给上层回到登录。
public actor WebSocketClient {
    public typealias TransportFactory = @Sendable () -> any WebSocketTransport
    /// 第 n 次（从 1 开始）重连前的等待（纳秒）；默认按 `WebSocketReconnectPolicy` 指数退避 + 抖动。
    public typealias ReconnectDelayProvider = @Sendable (_ attempt: Int) -> UInt64
    /// 鉴权被拒时刷新访问令牌（由上层注入，通常经 AuthController）。
    public typealias TokenRefresher = @Sendable () async -> AccessTokenRefreshResult

    private let configuration: WebSocketConfiguration
    private let transportFactory: TransportFactory
    private let encoder = JSONEncoder()
    private let decoder = JSONDecoder()
    private let reconnectDelayProvider: ReconnectDelayProvider
    private var tokenRefresher: TokenRefresher?

    private var transport: (any WebSocketTransport)?
    private var listenTask: Task<Void, Never>?
    private var eventContinuations: [UUID: AsyncStream<WebSocketServerEvent>.Continuation] = [:]
    private var deduplicator = WebSocketEventDeduplicator()

    private var desiredRooms: Set<String> = []
    private var subscribedRooms: Set<String> = []
    private var pendingRooms: Set<String> = []
    private var authToken: String?
    private var manualClose = false
    private var reconnectAttempts = 0
    /// 已排期的重连（退避等待中）或进行中的令牌刷新；同一时刻至多一个，频繁触发不会叠加出多条连接。
    private var reconnectTask: Task<Void, Never>?
    /// 每次排期/取消重连递增，过期的排期任务醒来后据此放弃。
    private var reconnectGeneration = 0
    /// 每次建立/拆除连接递增，旧连接的接收循环据此退出，不会处理新连接的帧或误拆新连接。
    private var connectionGeneration = 0
    /// 正在刷新令牌：期间不响应立即重连触发，也不另行排期。
    private var authRecoveryInProgress = false
    /// 本轮（上次 `authed` 之后）已刷新过令牌；刷新后仍被拒即停止，防止死循环。
    private var refreshAttemptedSinceAuth = false
    /// 非 nil 表示自动重连已停止（原因写入诊断日志），直到上层再次 `connect()`。
    private var reconnectHaltReason: String?
    /// 当前要上报的前后台状态；每次鉴权成功后补发，变化时即时发送。
    private var presenceState: WebSocketPresenceState = .foreground
    /// 服务端对 `presence` 回了 error（旧版本不认识该事件）时，本连接内不再上报；新连接重置。
    private var presenceRejectedOnConnection = false

    private let heartbeat: WebSocketHeartbeatPolicy
    /// 定时发 ping 的循环；同一时刻至多一个（启动前先停旧的）。
    private var heartbeatTask: Task<Void, Never>?
    /// ping 发出后等待下行帧的超时；已在等时不顺延（持续 ping 不会把失效判定一直往后推）。
    private var heartbeatDeadlineTask: Task<Void, Never>?
    /// 当前连接收到的下行帧数（任何帧都算活着，不只 pong）。
    private var inboundFrameCount: UInt64 = 0
    /// 正在运行的心跳循环数（测试断言不叠加）。
    private var activeHeartbeatLoops = 0
    /// 已收到 `authed` 的连接代次。心跳按它判断“本连接已鉴权”，而不是 `status`：
    /// 普通 `error` 事件（加入不存在的房间、typing 失败等）会把 `status` 置为 `.error`，但连接仍可用、仍需保活。
    private var authenticatedGeneration: Int?
    /// 每次启动心跳循环递增；循环结束时只清理属于自己的 `heartbeatTask`。
    private var heartbeatLoopToken = 0
    /// 每次武装超时递增；超时回调据此确认自己仍是当前的超时任务。
    private var heartbeatDeadlineToken = 0
    private var heartbeatTimeouts = 0

    public private(set) var status: WebSocketConnectionStatus = .disconnected {
        didSet {
            if oldValue != status { AppLog.info("realtime", "state \(oldValue.rawValue) -> \(status.rawValue)") }
        }
    }
    /// 本连接鉴权成功的时刻（诊断日志记录连接持续时长）。
    private var authenticatedAt: Date?
    /// 本次连接开始建立的时间（握手 / 鉴权未完成期间有值）；用于判断握手是否卡死。
    private var connectionStartedAt: Date?
    /// 握手 / 鉴权卡住多久后，网络恢复 / 回前台触发的 `reconnectNow` 才拆掉旧连接重连。
    private var stalledConnectThreshold: TimeInterval = 8
    private var connectCount = 0
    public private(set) var connectionID: String?
    public private(set) var lastError = ""
    /// 当前握手使用的下行格式；Protobuf 连续解码失败后本进程内降级为 JSON（仅内存，不持久化）。
    public private(set) var activeFormat: String
    private var consecutiveBinaryDecodeFailures = 0

    /// 同一连接连续这么多帧 Protobuf 解码失败即降级为 `format=json` 并重连。
    static let protobufFallbackThreshold = 3

    public init(
        configuration: WebSocketConfiguration,
        transportFactory: @escaping TransportFactory = { URLSessionWebSocketTransport() },
        reconnectPolicy: WebSocketReconnectPolicy = .default,
        reconnectDelayProvider: ReconnectDelayProvider? = nil,
        tokenRefresher: TokenRefresher? = nil,
        heartbeat: WebSocketHeartbeatPolicy = .disabled
    ) {
        self.configuration = configuration
        self.heartbeat = heartbeat
        self.transportFactory = transportFactory
        self.reconnectDelayProvider = reconnectDelayProvider ?? { attempt in
            reconnectPolicy.delayNanoseconds(attempt: attempt, random: Double.random(in: 0..<1))
        }
        self.tokenRefresher = tokenRefresher
        self.activeFormat = configuration.format
    }

    deinit {
        listenTask?.cancel()
        reconnectTask?.cancel()
        heartbeatTask?.cancel()
        heartbeatDeadlineTask?.cancel()
    }

    /// 注入鉴权失败时的令牌刷新（nil 表示不刷新，鉴权失败直接停止重连）。
    public func setTokenRefresher(_ refresher: TokenRefresher?) {
        tokenRefresher = refresher
    }

    public func connect(accessToken explicitToken: String? = nil) async throws {
        if status == .connecting || status == .connected || status == .authenticated || transport != nil {
            return
        }

        let token = explicitToken ?? configuration.accessToken
        guard let token, !token.isEmpty else {
            lastError = "用户未登录"
            status = .error
            throw RedCodeError.authentication(lastError)
        }

        authToken = token
        manualClose = false
        reconnectHaltReason = nil
        refreshAttemptedSinceAuth = false
        authRecoveryInProgress = false
        cancelScheduledReconnect()
        do {
            try await openConnection(token: token)
        } catch {
            // 首次连接失败（如启动时离线）同样进入退避重连，再把错误交给调用方展示。
            await handleDisconnect(error, phase: "connect")
            throw error
        }
    }

    /// 网络恢复、回到前台等触发源：未连接时取消退避等待并立即重连（退避从头计数）。
    /// 已连接/握手中、已手动断开、重连已停止或正在刷新令牌时不做任何事。
    public func reconnectNow(reason trigger: WebSocketReconnectTrigger) async {
        if transport != nil {
            // 已有连接对象：正常握手 / 已鉴权时不动；握手或鉴权回包卡住超过阈值（弱网、WiFi 切蜂窝后常见）
            // 才拆掉重来，否则网络恢复和回前台这两个触发源都会被“已有连接”挡住，只能等系统约 60 秒的请求超时。
            guard status != .authenticated,
                  canReconnectAutomatically, !authRecoveryInProgress,
                  let started = connectionStartedAt,
                  Date().timeIntervalSince(started) >= stalledConnectThreshold
            else {
                return
            }
            AppLog.warn(
                "realtime",
                "reconnect now: drop stalled connection reason=\(trigger.rawValue) status=\(status) "
                    + "stalled_ms=\(Int(Date().timeIntervalSince(started) * 1000))"
            )
            await teardownConnection()
            status = .disconnected
        }
        guard canReconnectAutomatically, !authRecoveryInProgress else {
            if !manualClose, authToken != nil {
                AppLog.info(
                    "realtime",
                    "reconnect now skipped reason=\(trigger.rawValue) halted=\(reconnectHaltReason ?? "-") "
                        + "auth_recovery=\(authRecoveryInProgress)"
                )
            }
            return
        }
        let pendingAttempts = reconnectAttempts
        cancelScheduledReconnect()
        reconnectAttempts = 0
        AppLog.info("realtime", "reconnect now reason=\(trigger.rawValue) pending_attempts=\(pendingAttempts)")
        await reconnect()
    }

    public func disconnect() async {
        if status != .disconnected { AppLog.info("realtime", "disconnect manual") }
        manualClose = true
        cancelScheduledReconnect()
        authRecoveryInProgress = false
        refreshAttemptedSinceAuth = false
        reconnectHaltReason = nil
        listenTask?.cancel()
        listenTask = nil
        desiredRooms.removeAll()
        reconnectAttempts = 0
        deduplicator.reset()
        await teardownConnection()
        status = .disconnected
    }

    public func ensureRoomsSubscribed(
        _ roomIDs: some Sequence<String>,
        pruneMissing: Bool = false
    ) async {
        let targets = Set(roomIDs.map(normalizedRoomID).filter { !$0.isEmpty })

        if pruneMissing {
            for roomID in desiredRooms where !targets.contains(roomID) {
                desiredRooms.remove(roomID)
                subscribedRooms.remove(roomID)
                pendingRooms.remove(roomID)
                try? await send(LeaveCommand(roomID: roomID))
            }
        }

        for roomID in targets {
            desiredRooms.insert(roomID)
            guard status == .authenticated else {
                continue
            }
            guard !subscribedRooms.contains(roomID), !pendingRooms.contains(roomID) else {
                continue
            }
            pendingRooms.insert(roomID)
            try? await send(JoinCommand(roomID: roomID))
        }
    }

    public func setTyping(roomID: String, isTyping: Bool) async {
        let roomID = normalizedRoomID(roomID)
        guard !roomID.isEmpty else {
            return
        }
        guard status == .authenticated, subscribedRooms.contains(roomID) else {
            return
        }
        try? await send(TypingCommand(roomID: roomID, isTyping: isTyping))
    }

    /// 更新前后台状态：已鉴权时立即上报（发送失败忽略），否则等鉴权成功后补发。
    public func setPresenceState(_ state: WebSocketPresenceState) async {
        let changed = presenceState != state
        presenceState = state
        guard changed else {
            return
        }
        // 后台停心跳（iOS 挂起后计时不可靠，回前台由上层 reconnectNow 兜底）；回前台且已鉴权时重新开始。
        if state == .background {
            stopHeartbeat()
        } else {
            // 回前台立即探活：挂起期间连接可能已失效，不等下一个 30 s 周期。
            startHeartbeat(probeImmediately: true)
        }
        await sendPresenceIfPossible()
    }

    public func currentPresenceState() -> WebSocketPresenceState {
        presenceState
    }

    public func events() -> AsyncStream<WebSocketServerEvent> {
        let id = UUID()
        return AsyncStream { continuation in
            eventContinuations[id] = continuation
            continuation.onTermination = { [weak self] _ in
                Task {
                    await self?.removeEventContinuation(id)
                }
            }
        }
    }

    public func snapshot() -> WebSocketClientSnapshot {
        WebSocketClientSnapshot(
            status: status,
            connectionID: connectionID,
            lastError: lastError,
            desiredRooms: desiredRooms,
            subscribedRooms: subscribedRooms,
            pendingRooms: pendingRooms,
            reconnectAttempts: reconnectAttempts,
            reconnectHalted: reconnectHaltReason != nil
        )
    }

    func processFrameForTests(_ text: String) async throws {
        try await processFrame(text)
    }

    /// 测试入口：按 receiveLoop 的二进制分支处理一帧；返回 true 表示已触发 JSON 降级重连。
    @discardableResult
    func processBinaryFrameForTests(_ data: Data) async -> Bool {
        await processBinaryFrame(data)
    }

    /// 测试入口：调整“握手卡住”阈值，避免测试真等 8 秒。
    func setStalledConnectThresholdForTests(_ seconds: TimeInterval) {
        stalledConnectThreshold = seconds
    }

    /// 测试入口：当前是否有排期中的重连或令牌刷新。
    func hasPendingReconnectForTests() -> Bool {
        reconnectTask != nil
    }

    /// 测试入口：心跳计时器状态（是否在跑、正在运行的循环数、是否在等超时、累计超时次数）。
    func heartbeatStateForTests() -> (running: Bool, activeLoops: Int, awaitingPong: Bool, timeouts: Int) {
        (heartbeatTask != nil, activeHeartbeatLoops, heartbeatDeadlineTask != nil, heartbeatTimeouts)
    }

    /// 测试入口：模拟超时任务醒来后进入回调（`stale` 为真时用过期 token，模拟已被新超时取代的旧任务）。
    func fireHeartbeatDeadlineForTests(stale: Bool) async {
        let token = stale ? heartbeatDeadlineToken - 1 : heartbeatDeadlineToken
        await heartbeatDeadlineElapsed(generation: connectionGeneration, framesAtPing: inboundFrameCount, token: token)
    }

    /// 测试入口：只改前后台状态、不触发启停（模拟超时回调与进后台交错）。
    func overridePresenceStateForTests(_ state: WebSocketPresenceState) {
        presenceState = state
    }

    // MARK: - 连接

    private func openConnection(token: String) async throws {
        lastError = ""
        status = .connecting

        let transport = transportFactory()
        self.transport = transport
        connectionStartedAt = Date()
        connectionGeneration += 1
        let generation = connectionGeneration
        subscribedRooms.removeAll()
        pendingRooms.removeAll()
        consecutiveBinaryDecodeFailures = 0
        presenceRejectedOnConnection = false
        connectCount += 1
        let handshakeURL = configuration.handshakeURL(format: activeFormat)
        AppLog.info(
            "realtime",
            "connect n=\(connectCount) reconnect_attempt=\(reconnectAttempts) format=\(activeFormat) "
                + "host=\(handshakeURL.host ?? "-")\(handshakeURL.port.map { ":\($0)" } ?? "")"
        )
        try await transport.connect(url: handshakeURL)
        guard generation == connectionGeneration else {
            throw CancellationError()
        }
        status = .connected
        try await send(AuthCommand(token: token))
        guard generation == connectionGeneration else {
            throw CancellationError()
        }

        listenTask?.cancel()
        listenTask = Task { [weak self] in
            guard let self else {
                return
            }
            await self.receiveLoop(generation: generation)
        }
    }

    /// 只处理 `generation` 对应连接的帧；连接被拆除或替换后立即退出，旧连接的迟到帧/错误不影响新连接。
    private func receiveLoop(generation: Int) async {
        while !Task.isCancelled {
            guard generation == connectionGeneration, let transport else {
                return
            }
            do {
                let frame = try await transport.receiveFrame()
                guard generation == connectionGeneration else {
                    return
                }
                markInboundFrame()
                switch frame {
                case .text(let text):
                    try await processFrame(text)
                case .binary(let data):
                    if await processBinaryFrame(data) {
                        // 已降级为 JSON，由新连接接管接收循环。
                        return
                    }
                }
            } catch is CancellationError {
                return
            } catch {
                guard generation == connectionGeneration else {
                    return
                }
                await handleDisconnect(error, phase: "receive")
                return
            }
        }
    }

    private func processFrame(_ text: String) async throws {
        guard let data = text.data(using: .utf8) else {
            throw RedCodeError.network("WebSocket frame 不是 UTF-8 文本")
        }

        let event: WebSocketServerEvent
        do {
            event = try decoder.decode(WebSocketServerEvent.self, from: data)
        } catch {
            lastError = "WebSocket 消息解析失败"
            status = .error
            throw RedCodeError.network(lastError)
        }

        await handle(event)
    }

    /// Protobuf 二进制帧：还原成与服务端 JSON 同形的数据后走与文本帧相同的处理。
    /// 解码失败只记录日志并丢弃该帧；同一连接连续失败达到阈值时降级为 JSON 并重连，返回 true。
    private func processBinaryFrame(_ data: Data) async -> Bool {
        let event: WebSocketServerEvent
        do {
            guard let jsonData = try WebSocketProtobufEventDecoder.jsonData(fromServerEvent: data) else {
                // 未知 oneof（更新版本服务端事件）：向前兼容，忽略该帧。
                consecutiveBinaryDecodeFailures = 0
                return false
            }
            event = try decoder.decode(WebSocketServerEvent.self, from: jsonData)
        } catch {
            consecutiveBinaryDecodeFailures += 1
            let failures = consecutiveBinaryDecodeFailures
            let byteCount = data.count
            let reason = String(describing: error)
            webSocketLogger.error(
                "WebSocket Protobuf 帧解码失败，已丢弃（连续 \(failures, privacy: .public) 次，\(byteCount, privacy: .public) 字节）：\(reason, privacy: .public)"
            )
            guard consecutiveBinaryDecodeFailures >= Self.protobufFallbackThreshold,
                  activeFormat != WebSocketConfiguration.jsonFormat
            else {
                return false
            }
            await fallbackToJSONAndReconnect()
            return true
        }

        consecutiveBinaryDecodeFailures = 0
        await handle(event)
        return false
    }

    private func fallbackToJSONAndReconnect() async {
        webSocketLogger.error("WebSocket Protobuf 连续解码失败，本进程内降级为 format=json 并重连")
        AppLog.warn("realtime", "protobuf fallback to json after \(consecutiveBinaryDecodeFailures) decode failures")
        activeFormat = WebSocketConfiguration.jsonFormat
        consecutiveBinaryDecodeFailures = 0
        await teardownConnection()
        status = .disconnected
        scheduleReconnect(reason: "protobuf-fallback", immediate: true)
    }

    private func handle(_ event: WebSocketServerEvent) async {
        switch event.type {
        case "authed":
            connectionID = event.stringValue(for: "conn_id")
            AppLog.info("realtime", "authed conn=\(LogFormat.id(connectionID)) after_reconnect_attempts=\(reconnectAttempts) rooms=\(desiredRooms.count)")
            reconnectAttempts = 0
            refreshAttemptedSinceAuth = false
            connectionStartedAt = nil
            authenticatedAt = Date()
            status = .authenticated
            authenticatedGeneration = connectionGeneration
            startHeartbeat()
            await sendPresenceIfPossible()
            await ensureRoomsSubscribed(desiredRooms)
        case "joined":
            if let roomID = event.stringValue(for: "room_id") {
                pendingRooms.remove(roomID)
                subscribedRooms.insert(roomID)
            }
        case "left":
            if let roomID = event.stringValue(for: "room_id") {
                pendingRooms.remove(roomID)
                subscribedRooms.remove(roomID)
            }
        case "error" where Self.isPresenceRejection(event):
            // 旧服务端不认识 presence：静默忽略，不改连接状态、不分发给上层，也不触发重连。
            presenceRejectedOnConnection = true
            webSocketLogger.info("服务端不支持 presence 上报，本连接内停止上报")
            AppLog.info("realtime", "presence rejected by server; stop reporting on this connection")
            return
        case "error" where WebSocketDisconnectClassifier.isAuthenticationError(message: event.stringValue(for: "message")):
            // `auth` 被拒（令牌过期/无效）或设备被撤销：不分发给上层，走刷新令牌流程。
            AppLog.warn("realtime", "server auth error message=\(event.stringValue(for: "message") ?? "-")")
            await handleAuthenticationRejected(reason: "server-error")
            return
        case "error":
            lastError = event.stringValue(for: "message") ?? "WebSocket 服务端错误"
            AppLog.warn("realtime", "server error event message=\(lastError)")
            status = .error
        default:
            break
        }

        guard deduplicator.shouldAccept(event) else {
            return
        }
        dispatch(event)
    }

    private func sendPresenceIfPossible() async {
        guard status == .authenticated, !presenceRejectedOnConnection else {
            return
        }
        try? await send(PresenceCommand(state: presenceState.rawValue))
    }

    /// 服务端 error 文案是否针对 presence（如 `Parse error: unknown variant `presence``）。
    static func isPresenceRejection(_ event: WebSocketServerEvent) -> Bool {
        guard let message = event.stringValue(for: "message") else {
            return false
        }
        return message.lowercased().contains("presence")
    }

    // MARK: - 应用层心跳

    /// 本代连接已鉴权、传输仍在且处于前台时才跑心跳。
    private func heartbeatEligible(generation: Int) -> Bool {
        heartbeat.isEnabled && transport != nil && generation == connectionGeneration
            && authenticatedGeneration == generation && presenceState == .foreground
    }

    /// 已鉴权且前台时（重新）开始心跳；先停旧计时器，重复调用不会叠加。
    /// `probeImmediately` 为真时先立即发一次 ping 并武装超时（回前台探活）。
    private func startHeartbeat(probeImmediately: Bool = false) {
        stopHeartbeat()
        let generation = connectionGeneration
        guard heartbeatEligible(generation: generation) else {
            return
        }
        heartbeatLoopToken += 1
        let token = heartbeatLoopToken
        let interval = heartbeat.intervalNanoseconds
        heartbeatTask = Task { [weak self] in
            await self?.heartbeatLoopDidChange(1)
            var sendNow = probeImmediately
            while !Task.isCancelled {
                if !sendNow {
                    try? await Task.sleep(nanoseconds: interval)
                }
                sendNow = false
                guard !Task.isCancelled, let self else { break }
                guard await self.sendHeartbeatPing(generation: generation) else { break }
            }
            await self?.heartbeatLoopEnded(token: token)
        }
    }

    private func stopHeartbeat() {
        heartbeatTask?.cancel()
        heartbeatTask = nil
        heartbeatDeadlineTask?.cancel()
        heartbeatDeadlineTask = nil
    }

    private func heartbeatLoopDidChange(_ delta: Int) {
        activeHeartbeatLoops += delta
    }

    /// 循环自行退出（换代、进后台）或被取消：计数减一；仍是当前循环时清掉引用，状态不再误报“运行中”。
    private func heartbeatLoopEnded(token: Int) {
        activeHeartbeatLoops -= 1
        if token == heartbeatLoopToken {
            heartbeatTask = nil
        }
    }

    /// 先武装超时再发 ping（发送耗时也计入超时）；连接已换代、未鉴权或已进后台时返回 false 结束循环。
    private func sendHeartbeatPing(generation: Int) async -> Bool {
        guard heartbeatEligible(generation: generation) else {
            return false
        }
        armHeartbeatDeadline(generation: generation)
        do {
            try await send(PingCommand())
        } catch {
            // 发送失败通常紧跟接收失败走断线重连；超时已武装兜底。
            AppLog.warn("realtime", "ping send failed message=\(error.localizedDescription)")
        }
        return generation == connectionGeneration
    }

    private func armHeartbeatDeadline(generation: Int) {
        guard heartbeat.timeout > 0, heartbeatDeadlineTask == nil else {
            return
        }
        heartbeatDeadlineToken += 1
        let token = heartbeatDeadlineToken
        let framesAtPing = inboundFrameCount
        let timeout = heartbeat.timeoutNanoseconds
        heartbeatDeadlineTask = Task { [weak self] in
            try? await Task.sleep(nanoseconds: timeout)
            guard !Task.isCancelled else { return }
            await self?.heartbeatDeadlineElapsed(generation: generation, framesAtPing: framesAtPing, token: token)
        }
    }

    private func markInboundFrame() {
        inboundFrameCount &+= 1
        heartbeatDeadlineTask?.cancel()
        heartbeatDeadlineTask = nil
    }

    /// ping 后超时仍无任何下行帧：连接已静默失效，拆除后按普通断开退避重连。
    /// 只处理当前这次武装的超时；已进后台、手动断开时放弃；重连已停止（鉴权失败/版本过低）时
    /// `scheduleReconnect` 不会排期。
    private func heartbeatDeadlineElapsed(generation: Int, framesAtPing: UInt64, token: Int) async {
        guard token == heartbeatDeadlineToken, heartbeatDeadlineTask != nil,
              generation == connectionGeneration, transport != nil, !manualClose,
              presenceState == .foreground, inboundFrameCount == framesAtPing
        else {
            return
        }
        heartbeatDeadlineTask = nil
        heartbeatTimeouts += 1
        let timeoutMs = Int(heartbeat.timeout * 1000)
        AppLog.warn("realtime", "heartbeat timeout timeout_ms=\(timeoutMs); reconnect")
        webSocketLogger.error("WebSocket 心跳超时（\(timeoutMs, privacy: .public) ms 无下行帧），按断线重连")
        await teardownConnection()
        lastError = "实时连接心跳超时"
        status = .disconnected
        scheduleReconnect(reason: "heartbeat-timeout")
    }

    // MARK: - 断开与重连

    /// 拆除当前连接（不改变 `status`）：先作废连接代次与引用，再关闭底层传输。
    private func teardownConnection() async {
        connectionStartedAt = nil
        stopHeartbeat()
        authenticatedGeneration = nil
        connectionGeneration += 1
        let closing = transport
        transport = nil
        subscribedRooms.removeAll()
        pendingRooms.removeAll()
        connectionID = nil
        authenticatedAt = nil
        await closing?.close()
    }

    /// 连接失败或断开：按断开分类决定立即重连、退避重连、刷新令牌或停止。
    private func handleDisconnect(_ error: Error, phase: String) async {
        if error is CancellationError {
            // 连接已被更新的连接取代或被手动断开。
            return
        }
        let duration = authenticatedAt.map { Int(Date().timeIntervalSince($0) * 1000) }
        await teardownConnection()

        if manualClose {
            status = .disconnected
            return
        }

        lastError = (error as? LocalizedError)?.errorDescription ?? error.localizedDescription
        let kind = WebSocketDisconnectClassifier.classify(error)
        AppLog.warn(
            "realtime",
            "closed phase=\(phase) reason=\(Self.closeReason(error)) kind=\(Self.kindName(kind)) "
                + "ready_ms=\(duration.map(String.init) ?? "-") message=\(lastError)"
        )
        status = .disconnected
        guard !authRecoveryInProgress else {
            // 令牌刷新完成后会自行排期重连。
            return
        }

        switch kind {
        case .serverRestart(let code):
            // 服务端重启 / 过载（1001/1012/1013）：第一次立即重连；已经在连续失败（未收到 authed 就又被关）时
            // 走正常退避，避免服务端过载时被零延迟重连打成请求风暴。
            scheduleReconnect(reason: "server-close-\(code)", immediate: reconnectAttempts == 0)
        case .authenticationRejected:
            await handleAuthenticationRejected(reason: "handshake-\(Self.closeReason(error))")
        case .upgradeRequired:
            haltReconnect(reason: "upgrade-required", message: "客户端版本过低，请升级后重试")
        case .other:
            scheduleReconnect(reason: Self.closeReason(error))
        }
    }

    private var canReconnectAutomatically: Bool {
        guard configuration.reconnectsAutomatically, !manualClose, reconnectHaltReason == nil else {
            return false
        }
        guard let authToken, !authToken.isEmpty else {
            return false
        }
        return true
    }

    /// 排期一次重连。已有排期（或令牌刷新进行中）时不重复排期，频繁断开不会叠加出多条连接。
    private func scheduleReconnect(reason: String, immediate: Bool = false) {
        guard canReconnectAutomatically else {
            return
        }
        guard reconnectTask == nil else {
            AppLog.info("realtime", "reconnect already scheduled; skip reason=\(reason)")
            return
        }
        reconnectAttempts += 1
        let attempt = reconnectAttempts
        let delay = immediate ? 0 : reconnectDelayProvider(attempt)
        AppLog.info(
            "realtime",
            "reconnect scheduled attempt=\(attempt) delay_ms=\(delay / 1_000_000) immediate=\(immediate) reason=\(reason)"
        )
        reconnectGeneration += 1
        let generation = reconnectGeneration
        reconnectTask = Task { [weak self] in
            if delay > 0 {
                try? await Task.sleep(nanoseconds: delay)
            }
            guard !Task.isCancelled else {
                return
            }
            await self?.performScheduledReconnect(generation: generation)
        }
    }

    private func cancelScheduledReconnect() {
        reconnectTask?.cancel()
        reconnectTask = nil
        reconnectGeneration += 1
    }

    private func performScheduledReconnect(generation: Int) async {
        guard generation == reconnectGeneration else {
            return
        }
        reconnectTask = nil
        await reconnect()
    }

    private func reconnect() async {
        guard canReconnectAutomatically, let token = authToken, transport == nil else {
            return
        }
        do {
            try await openConnection(token: token)
        } catch {
            await handleDisconnect(error, phase: "reconnect")
        }
    }

    /// 鉴权被拒：拆除连接后刷新令牌；刷新成功立即重连，被拒（或刷新后仍被拒）停止重连，暂时失败按退避重试。
    private func handleAuthenticationRejected(reason: String) async {
        guard !manualClose, !authRecoveryInProgress else {
            return
        }
        await teardownConnection()
        status = .disconnected
        cancelScheduledReconnect()
        guard configuration.reconnectsAutomatically, let tokenRefresher else {
            haltReconnect(reason: "auth-rejected-no-refresher", message: "登录已失效，请重新登录")
            return
        }
        guard !refreshAttemptedSinceAuth else {
            haltReconnect(reason: "auth-rejected-after-refresh", message: "登录已失效，请重新登录")
            return
        }
        refreshAttemptedSinceAuth = true
        authRecoveryInProgress = true
        AppLog.warn("realtime", "auth rejected reason=\(reason); refreshing token")
        reconnectGeneration += 1
        let generation = reconnectGeneration
        reconnectTask = Task { [weak self] in
            let result = await tokenRefresher()
            await self?.finishAuthRecovery(result, generation: generation)
        }
    }

    private func finishAuthRecovery(_ result: AccessTokenRefreshResult, generation: Int) async {
        guard generation == reconnectGeneration else {
            // 期间已手动断开或重新 connect()。
            return
        }
        reconnectTask = nil
        authRecoveryInProgress = false
        guard !manualClose else {
            return
        }
        switch result {
        case .refreshed(let token) where !token.isEmpty:
            authToken = token
            AppLog.info("realtime", "token refreshed; reconnect")
            scheduleReconnect(reason: "token-refreshed", immediate: true)
        case .refreshed, .rejected:
            haltReconnect(reason: "token-refresh-rejected", message: "登录已失效，请重新登录")
        case .failed:
            // 暂时失败（离线/超时）：允许下次鉴权失败时再刷新，按退避重试。
            refreshAttemptedSinceAuth = false
            AppLog.warn("realtime", "token refresh failed (transient); backoff")
            scheduleReconnect(reason: "token-refresh-failed")
        }
    }

    private func haltReconnect(reason: String, message: String) {
        cancelScheduledReconnect()
        reconnectHaltReason = reason
        lastError = message
        status = .error
        AppLog.warn("realtime", "reconnect stopped reason=\(reason) attempts=\(reconnectAttempts)")
    }

    static func kindName(_ kind: WebSocketDisconnectKind) -> String {
        switch kind {
        case .serverRestart(let code): "server-restart-\(code)"
        case .authenticationRejected: "auth-rejected"
        case .upgradeRequired: "upgrade-required"
        case .other: "other"
        }
    }

    /// 断开原因分类：关闭码/握手状态、版本过低（426）、网络错误码、其它。
    static func closeReason(_ error: Error) -> String {
        if let closed = error as? WebSocketClosedError {
            if let code = closed.closeCode { return "close-\(code)" }
            return "http-\(closed.httpStatus.map(String.init) ?? "-")"
        }
        if let failure = error as? NetworkFailure {
            return failure.kind == .upgradeRequired ? "upgrade-required" : "network-\(failure.kind.rawValue)"
        }
        let ns = error as NSError
        if ns.domain == NSURLErrorDomain { return "url-error-\(ns.code)" }
        if ns.domain == NSPOSIXErrorDomain { return "posix-\(ns.code)" }
        return "\(ns.domain)-\(ns.code)"
    }

    private func send<Payload: Encodable & Sendable>(_ payload: Payload) async throws {
        guard let transport else {
            throw RedCodeError.network("WebSocket 尚未连接")
        }
        let data = try encoder.encode(payload)
        guard let text = String(data: data, encoding: .utf8) else {
            throw RedCodeError.network("WebSocket payload 编码失败")
        }
        try await transport.sendText(text)
    }

    private func dispatch(_ event: WebSocketServerEvent) {
        for continuation in eventContinuations.values {
            continuation.yield(event)
        }
    }

    private func removeEventContinuation(_ id: UUID) {
        eventContinuations[id] = nil
    }

    private func normalizedRoomID(_ roomID: String) -> String {
        roomID.trimmingCharacters(in: .whitespacesAndNewlines)
    }
}

private struct AuthCommand: Encodable, Sendable {
    let type = "auth"
    let token: String
}

private struct JoinCommand: Encodable, Sendable {
    let type = "join"
    let roomID: String

    enum CodingKeys: String, CodingKey {
        case type
        case roomID = "room_id"
    }
}

private struct LeaveCommand: Encodable, Sendable {
    let type = "leave"
    let roomID: String

    enum CodingKeys: String, CodingKey {
        case type
        case roomID = "room_id"
    }
}

private struct PingCommand: Encodable, Sendable {
    let type = "ping"
}

private struct PresenceCommand: Encodable, Sendable {
    let type = "presence"
    let state: String
}

private struct TypingCommand: Encodable, Sendable {
    let type = "typing"
    let roomID: String
    let isTyping: Bool

    enum CodingKeys: String, CodingKey {
        case type
        case roomID = "room_id"
        case isTyping = "is_typing"
    }
}
