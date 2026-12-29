import Combine
import Foundation
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

public protocol ChatWebSocketService: Sendable {
    func connect(accessToken: String?) async throws
    func disconnect() async
    func ensureRoomsSubscribed(_ roomIDs: [String], pruneMissing: Bool) async
    func eventStream() async -> AsyncStream<WebSocketServerEvent>
    func snapshot() async -> WebSocketClientSnapshot
    /// 上报前后台状态（`presence` 上行帧）；旧实现/测试替身可不实现。
    func setPresenceState(_ state: WebSocketPresenceState) async
    /// 网络恢复、回到前台时立即重连（未连接才生效）；旧实现/测试替身可不实现。
    func reconnectNow(reason: WebSocketReconnectTrigger) async
    /// 鉴权被拒时用于刷新访问令牌；旧实现/测试替身可不实现。
    func setTokenRefresher(_ refresher: WebSocketClient.TokenRefresher?) async
    /// 上报本人“正在输入”（`typing` 上行帧）；旧实现/测试替身可不实现。
    func setTyping(roomID: String, isTyping: Bool) async
}

public extension ChatWebSocketService {
    func setPresenceState(_ state: WebSocketPresenceState) async {}
    func reconnectNow(reason: WebSocketReconnectTrigger) async {}
    func setTokenRefresher(_ refresher: WebSocketClient.TokenRefresher?) async {}
    func setTyping(roomID: String, isTyping: Bool) async {}
}

@MainActor
public protocol GroupMemberRefreshing: AnyObject {
    func refreshMembers(roomID: String, token: String, currentUserID: String?) async throws
    /// 群资料 / 群设置 / 公告变更后重读（011 T045）；旧实现可不实现。
    func refreshGroupInfo(roomID: String, token: String, includesAnnouncement: Bool) async throws
}

public extension GroupMemberRefreshing {
    func refreshGroupInfo(roomID: String, token: String, includesAnnouncement: Bool) async throws {}
}

/// 本人已读到某水位（015 FR-024）。
public struct OwnReadProgress: Equatable, Sendable {
    public let roomID: String
    public let watermark: ChatViewportReadWatermark
}

/// 打开中的会话页关心的群事件（011 T045）：权限入口（置顶、投票、@所有人）、成员数与群资料随之重读。
public struct GroupRoomChange: Equatable, Sendable {
    public let roomID: String
    public let type: String

    public init(roomID: String, type: String) {
        self.roomID = roomID
        self.type = type
    }

    /// 会触发会话页重读群权限的事件。
    public static let eventTypes: Set<String> = [
        "room_updated", "group_member_changed", "group_owner_transferred",
        "group_settings_updated", "group_announcement_updated",
    ]

    /// 群主转让 / 成员角色变化：除权限外还要重读“清空聊天记录”等只看群主的入口。
    public var affectsOwnership: Bool { type == "group_owner_transferred" || type == "group_member_changed" }
}

extension GroupManagementController: GroupMemberRefreshing {}

extension WebSocketClient: ChatWebSocketService {
    public func eventStream() async -> AsyncStream<WebSocketServerEvent> {
        events()
    }
}

@MainActor
public final class ChatRealtimeController {
    public private(set) var connectionStatus: WebSocketConnectionStatus = .disconnected
    public private(set) var errorMessage: String?
    /// 群事件（`GroupRoomChange.eventTypes`）广播：打开中的会话页订阅后按房间过滤、合并重读权限（011 T045）。
    public let groupRoomChanges = PassthroughSubject<GroupRoomChange, Never>()
    /// 本人已读进度（015 FR-024）：本人他端 / 本机的 `message_read` 带水位时广播，打开中的会话页据此不再重复上报更早的消息。
    public let ownReadProgress = PassthroughSubject<OwnReadProgress, Never>()
    /// 会话列表标题 / 会话页副标题的“等待网络 / 连接中”（011 T046）：iOS 会话列表 / 会话页出现时 `activate()`，
    /// `stop`（退出登录）时停止；macOS 外壳有自己的横幅轮询，不激活它。
    public private(set) lazy var connectionIndicator = RealtimeConnectionIndicator { [weak self] in
        await self?.pollConnectionStatus() ?? .disconnected
    }

    /// 对方输入状态（011 D14）：会话页副标题订阅；本人不显示，断线重连 / 退出登录时清空。
    public let typing = ChatTypingTracker()
    /// 本人输入上报：隐私开关“输入状态”关闭时不发；会话页文本变化 / 发送 / 离开时调用。
    public private(set) lazy var typingOutput = ChatTypingOutput(
        isEnabled: { [weak self] in self?.typingEnabledProvider() ?? false },
        send: { [weak self] roomID, isTyping in await self?.webSocket.setTyping(roomID: roomID, isTyping: isTyping) }
    )
    /// 隐私开关“输入状态”（设置 → 隐私）；默认读与设置页同一份 UserDefaults 偏好。
    public var typingEnabledProvider: @MainActor () -> Bool = {
        UserDefaultsMinePreferencesStore().loadPrivacy().typingStatus
    }

    private let webSocket: any ChatWebSocketService
    private let listController: ChatListController
    private let messageCacheStore: any MessageCacheStore
    private let localNotificationService: (any ChatLocalNotificationService)?
    private let incomingResolver: any IncomingChatMessageResolving
    private let roomEventHandler: any E2eeRoomEventHandling
    /// 017：每房间序号同步状态（连续已同步序号、已知 `latest_seq`、缺口边界）。打开的会话页与本控制器共用同一份。
    public let seqBook: RoomSeqBook

    /// 收到 `group_invitation` 实时事件时的回调（由应用层注入，避免本类依赖联系人/群控制器）。
    public var groupInvitationHandler: (@MainActor (WebSocketServerEvent) async -> Void)?
    /// 收到 `friendship_deleted`（对方删除了好友）时的回调：应用层重读好友列表，群聊里的备注随之消失（V23-30）。
    public var friendshipDeletedHandler: (@MainActor () async -> Void)?
    /// `friend_request_update`（收到新申请、对方接受 / 拒绝我的申请）：组合根刷新申请角标、申请列表与好友列表
    /// （011 T043，对齐 Android `refreshFriendRequests` 与 macOS `SocialRealtimeMonitor`；macOS 自己订阅，不设此回调）。
    public var friendRequestUpdateHandler: (@MainActor () async -> Void)?
    /// 每次 WebSocket 鉴权成功（含断线重连）时的回调，由应用层注入（如刷新全局设置）；
    /// 同步调用，耗时工作由调用方自行放入 Task，避免阻塞事件循环。
    public var authenticatedHandler: (@MainActor () -> Void)?
    /// 用户级服务端设置（011 FR-024～026）：`user_settings_update` 交给设置控制器按 `updated_at` 合并；
    /// 重新认证（断线重连）时传 nil，由设置控制器重新读取（WS 事件只投递在线连接）。
    public var userSettingsHandler: (@MainActor (UserSettingsUpdateEvent?) async -> Void)?
    /// WebSocket 鉴权被拒（令牌过期、设备撤销）时刷新访问令牌，由应用层注入（AuthController）；
    /// 返回 `.rejected` 时应用层负责回到登录页。未注入时鉴权被拒直接停止重连。
    public var tokenRefresher: (@MainActor () async -> AccessTokenRefreshResult)?
    /// 019：已删除消息的原文可见规则（由权益决定）；未注入时按未开通处理。
    public var retentionPolicyProvider: (@MainActor () -> MessageRetentionPolicy)?
    /// 014：`entitlements_update`（权益变更）交给权益控制器。
    public var entitlementsHandler: (@MainActor (EntitlementsUpdateEvent) -> Void)?
    /// 019 FR-023：`user_qr_token_update`（本人二维码已重置）。
    public var qrTokenHandler: (@MainActor (UserQRToken) -> Void)?
    /// 管理后台下发诊断日志上报请求。
    public var diagnosticLogRequestHandler: (@MainActor () async -> Void)?

    private var retentionPolicy: MessageRetentionPolicy { retentionPolicyProvider?() ?? .hidden }

    /// 本地消息缓存（删除聊天时一并清理该会话缓存）。
    public var messageCache: any MessageCacheStore { messageCacheStore }

    private var eventTask: Task<Void, Never>?
    /// 事件触发的耗时重读（好友申请、打开中的群资料）在事件循环外执行，按 key 合并（审查 M5）。
    let backgroundRefreshes = RealtimeRefreshQueue<String>()
    private let networkMonitor: (any RealtimeNetworkMonitoring)?
    /// 最近一次上报的前后台状态：后台 → 前台时立即重连。
    private var isAppForeground = true
    /// 本次 `start` 之后收到的 `authed` 次数：第 2 次起是断线重连，需要补拉会话列表。
    private var authedCount = 0
    /// 最近一次从 `webSocket.snapshot()` 读到的连接 ID，用于识别同一连接上“前台补拉”与迟到 `authed` 重连补拉的重复触发。
    private var currentConnectionID: String?
    /// 会话列表补拉进行中 / 进行中又来了新的重连（结束后再补一次，频繁重连只合并成一次在途请求）。
    private var isResyncingChats = false
    private var resyncChatsPending = false
    private var activeResyncIsRoutine = false
    private var activeResyncConnID: String?
    private var absorbedReconnectDuringRoutine = false
    private var lastRoutineResyncConnID: String?
    private var lastRoutineResyncAt: Date?
    private var lastSocialResyncConnID: String?
    private var lastSocialResyncAt: Date?
    /// 同一连接上前台与迟到 `authed` 事件去重窗口（秒）；连接 ID 变化或离线期间仍会补拉。
    var routineResyncDedupeWindow: TimeInterval = 10
    var resyncClock: () -> Date = { Date() }
    /// 重连批量 `joined` 日志合并计数，避免 267 群账号逐条刷屏与阻塞主线程。
    private var joinedBatchCount = 0
    private var joinedBatchLogTask: Task<Void, Never>?
    /// 会话列表加载后在后台低并发预热顶部未缓存会话的首屏消息（只读，不影响已读与序号状态）。
    private var prewarmTask: Task<Void, Never>?
    private var attemptedPrewarmRoomIDs: Set<String> = []
    var prewarmLimit = 12
    var prewarmPageSize = 30
    var prewarmConcurrency = 2
    var prewarmDelay: TimeInterval = 0.8
    private var token: String?
    private var currentUserID: String?
    private weak var activeDetailController: ChatDetailController?
    private weak var activeGroupController: (any GroupMemberRefreshing)?
    private var activeRoomID = ""
    private var activeGroupRoomID = ""

    public init(
        webSocket: any ChatWebSocketService,
        listController: ChatListController,
        messageCacheStore: any MessageCacheStore,
        localNotificationService: (any ChatLocalNotificationService)? = nil,
        incomingResolver: (any IncomingChatMessageResolving)? = nil,
        roomEventHandler: (any E2eeRoomEventHandling)? = nil,
        networkMonitor: (any RealtimeNetworkMonitoring)? = nil
    ) {
        self.webSocket = webSocket
        self.networkMonitor = networkMonitor
        self.listController = listController
        self.messageCacheStore = messageCacheStore
        self.seqBook = RoomSeqBook.shared(for: messageCacheStore)
        self.localNotificationService = localNotificationService
        self.incomingResolver = incomingResolver ?? PlaintextIncomingMessageResolver()
        self.roomEventHandler = roomEventHandler ?? PlaintextE2eeRoomEventHandler.shared
        // 019 T044 离线对账：`/chats` 的可见起点截断本地缓存，打开中的会话页同步截断。
        if listController.messageCacheStore == nil { listController.messageCacheStore = messageCacheStore }
        listController.onHistoryCutoff = { [weak self] roomID, cutoff in
            guard let self, self.activeRoomID == roomID, let detail = self.activeDetailController else { return }
            try? detail.applyHistoryCutoff(cutoff)
        }
    }

    /// 权益收窄（撤销、到期，或服务端确认未开通时的幂等擦除，019 T044 S1）：擦除本机缓存与打开中的会话里
    /// 不应再显示的原文，会话列表末条预览命中被擦除的消息时换成占位，并重新读取会话列表（预览以服务端为准）。
    @discardableResult
    public func handleRetentionRevoked(_ policy: MessageRetentionPolicy) -> Int {
        try? activeDetailController?.purgeRetainedContent()
        let purged = RetainedContentPurger.purgeReturningIDs(messageCacheStore: messageCacheStore, policy: policy)
        try? listController.applyRetainedContentPurged(purged)
        if token != nil { Task { [weak self] in await self?.refreshChatsFromServer() } }
        return purged.values.reduce(0) { $0 + $1.count }
    }

    deinit {
        eventTask?.cancel()
        joinedBatchLogTask?.cancel()
        prewarmTask?.cancel()
        networkMonitor?.stop()
    }

    public func start(token: String, currentUserID: String) async {
        self.token = token
        self.currentUserID = currentUserID
        typing.currentUserID = currentUserID
        beginEventLoopIfNeeded()
        await webSocket.setTokenRefresher { [weak self] in
            await self?.refreshTokenForRealtime() ?? .rejected
        }
        networkMonitor?.start { [weak self] in
            Task { @MainActor in await self?.handleNetworkRestored() }
        }
        do {
            try await webSocket.connect(accessToken: token)
            await syncRooms(listController.chats.map(\.roomID), pruneMissing: true)
            await refreshSnapshot()
            if !listController.chats.isEmpty {
                scheduleMessageCachePrewarm()
            }
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            connectionStatus = .error
        }
    }

    public func stop() async {
        eventTask?.cancel()
        eventTask = nil
        joinedBatchLogTask?.cancel()
        joinedBatchLogTask = nil
        joinedBatchCount = 0
        prewarmTask?.cancel()
        prewarmTask = nil
        attemptedPrewarmRoomIDs.removeAll()
        backgroundRefreshes.cancelAll()
        typingOutput.stop()
        typing.clear()
        token = nil
        currentUserID = nil
        currentConnectionID = nil
        activeDetailController = nil
        activeGroupController = nil
        activeRoomID = ""
        activeGroupRoomID = ""
        authedCount = 0
        resyncChatsPending = false
        activeResyncIsRoutine = false
        activeResyncConnID = nil
        absorbedReconnectDuringRoutine = false
        lastRoutineResyncConnID = nil
        lastRoutineResyncAt = nil
        lastSocialResyncConnID = nil
        lastSocialResyncAt = nil
        networkMonitor?.stop()
        connectionIndicator.deactivate()
        await webSocket.setTokenRefresher(nil)
        await webSocket.disconnect()
        connectionStatus = .disconnected
        errorMessage = nil
    }

    /// App 前后台切换时调用：`scenePhase` 为 active/inactive 视为前台，background 为后台。
    /// 未连接时只记录状态，鉴权成功后由 WebSocket 客户端补发；后台 → 前台时若已断开则立即重连。
    public func updatePresence(foreground: Bool) async {
        let returningToForeground = foreground && !isAppForeground
        isAppForeground = foreground
        await webSocket.setPresenceState(foreground ? .foreground : .background)
        if returningToForeground, token != nil {
            await webSocket.reconnectNow(reason: .foreground)
            await refreshSnapshot()
            let authedConnID = connectionStatus == .authenticated ? currentConnectionID : nil
            // 017：回前台按序号追平当前房间，并重读会话列表（`latest_seq`）标记其它落后的房间。
            await catchUpActiveRoomBySeq(reason: "foreground")
            scheduleChatListResync(reason: "foreground", connID: authedConnID)
            scheduleSocialResync(reason: "foreground", connID: authedConnID)
        }
    }

    /// 推送唤醒（收到远程推送 / 点开通知，017 D4 步骤 3）：重读会话列表取 `latest_seq`；推送所指的房间正是当前打开的房间时立即追平。
    public func handlePushWake(roomID: String?) async {
        guard token != nil else { return }
        scheduleChatListResync(reason: "push")
        let room = roomID?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        if room.isEmpty || room == activeRoomID { await catchUpActiveRoomBySeq(reason: "push") }
    }

    /// 当前打开的房间按序号追平（没有打开的房间、旧服务端、没有序号时什么也不做）。
    @discardableResult
    private func catchUpActiveRoomBySeq(reason: String) async -> RoomSeqSyncResult {
        guard let token, let detail = activeDetailController, !activeRoomID.isEmpty else { return .unavailable }
        return await detail.syncBySeq(token: token, reason: reason)
    }

    /// 网络从不可用恢复为可用：已断开则立即重连（不等退避）。
    public func handleNetworkRestored() async {
        guard token != nil else {
            return
        }
        await webSocket.reconnectNow(reason: .networkRestored)
        await refreshSnapshot()
    }

    /// WebSocket 鉴权被拒时调用：刷新成功后更新本控制器持有的令牌（补拉接口使用）。
    private func refreshTokenForRealtime() async -> AccessTokenRefreshResult {
        guard token != nil, let tokenRefresher else {
            return .rejected
        }
        let result = await tokenRefresher()
        if case .refreshed(let newToken) = result, token != nil {
            token = newToken
        }
        AppLog.info("realtime", "token refresh result=\(Self.refreshResultName(result))")
        return result
    }

    nonisolated static func refreshResultName(_ result: AccessTokenRefreshResult) -> String {
        switch result {
        case .refreshed: "refreshed"
        case .rejected: "rejected"
        case .failed: "failed"
        }
    }

    private static func isRoutineResyncReason(_ reason: String) -> Bool {
        reason == "foreground" || reason == "reconnect"
    }

    private func shouldSkipDuplicateRoutineResync(
        reason: String,
        connID: String?,
        lastConnID: String?,
        lastAt: Date?
    ) -> Bool {
        guard Self.isRoutineResyncReason(reason),
              let connID, !connID.isEmpty,
              connID == lastConnID,
              let lastAt,
              resyncClock().timeIntervalSince(lastAt) < routineResyncDedupeWindow
        else {
            return false
        }
        return true
    }

    /// 补拉会话列表（预览/未读），并按最新列表重新同步订阅；在途时合并为结束后再补一次。
    /// 用于断线重连，以及末条消息被撤回 / 删除 / 隐藏后按服务端口径重取末条（批量撤回只合并成少量请求）。
    /// 同一连接 ID 上前台与迟到 `authed` 重连只补拉一次，避免 267 群账号回前台连续刷两遍 `/chats`。
    private func resyncChats(reason: String, connID: String? = nil) async {
        let routine = Self.isRoutineResyncReason(reason)
        if shouldSkipDuplicateRoutineResync(
            reason: reason,
            connID: connID,
            lastConnID: lastRoutineResyncConnID,
            lastAt: lastRoutineResyncAt
        ) {
            AppLog.info("realtime", "resync chats skipped reason=\(reason) conn=\(LogFormat.id(connID))")
            return
        }
        guard !isResyncingChats else {
            if routine, activeResyncIsRoutine, let connID, !connID.isEmpty {
                if connID == activeResyncConnID {
                    return
                }
                if activeResyncConnID == nil {
                    // 回前台在 `authed` 到达前已发起常规 `/chats` 拉取且仍在途：把新连接 ID 绑定到本次在途拉取，
                    // 避免完成后立刻再刷第二遍 `/chats`；若本次在途拉取失败，结束后会自动补拉。
                    activeResyncConnID = connID
                    absorbedReconnectDuringRoutine = true
                    lastRoutineResyncConnID = connID
                    lastRoutineResyncAt = resyncClock()
                    AppLog.info("realtime", "resync chats coalesced reason=\(reason) conn=\(LogFormat.id(connID))")
                    return
                }
            }
            resyncChatsPending = true
            return
        }
        isResyncingChats = true
        activeResyncIsRoutine = routine
        activeResyncConnID = routine ? connID : nil
        absorbedReconnectDuringRoutine = false
        defer {
            isResyncingChats = false
            activeResyncIsRoutine = false
            activeResyncConnID = nil
            absorbedReconnectDuringRoutine = false
        }
        repeat {
            resyncChatsPending = false
            let effectiveConnID = activeResyncConnID ?? connID
            if routine, let effectiveConnID, !effectiveConnID.isEmpty {
                lastRoutineResyncConnID = effectiveConnID
                lastRoutineResyncAt = resyncClock()
            }
            AppLog.info("realtime", "resync chats after \(reason)")
            let succeeded = await refreshChatsFromServer()
            let finalConnID = activeResyncConnID ?? connID
            if !succeeded {
                if routine, lastRoutineResyncConnID == finalConnID {
                    lastRoutineResyncConnID = nil
                    lastRoutineResyncAt = nil
                }
                if absorbedReconnectDuringRoutine {
                    absorbedReconnectDuringRoutine = false
                    resyncChatsPending = true
                }
            } else {
                absorbedReconnectDuringRoutine = false
            }
        } while resyncChatsPending && token != nil
    }

    /// 放到独立任务里补拉会话列表，不阻塞后续实时事件；未登录（没有令牌）时不做。
    private func scheduleChatListResync(reason: String, connID: String? = nil) {
        guard token != nil else { return }
        if shouldSkipDuplicateRoutineResync(
            reason: reason,
            connID: connID,
            lastConnID: lastRoutineResyncConnID,
            lastAt: lastRoutineResyncAt
        ) {
            AppLog.info("realtime", "resync chats skipped reason=\(reason) conn=\(LogFormat.id(connID))")
            return
        }
        Task { [weak self] in await self?.resyncChats(reason: reason, connID: connID) }
    }

    /// 重读好友申请角标、申请列表与好友列表（组合根依次请求），放到事件循环外执行，在途时合并成结束后的一次补读。
    /// 除了 `friend_request_update` 事件，断线重连与回前台也走这里：好友类事件只投递在线连接，
    /// 离线期间的变化（对方通过申请、新申请、改资料）靠这次重读补齐，界面上不再提供下拉刷新。
    private func scheduleSocialResync(reason: String = "event", connID: String? = nil) {
        guard token != nil, friendRequestUpdateHandler != nil else { return }
        if shouldSkipDuplicateRoutineResync(
            reason: reason,
            connID: connID,
            lastConnID: lastSocialResyncConnID,
            lastAt: lastSocialResyncAt
        ) {
            return
        }
        if Self.isRoutineResyncReason(reason), let connID, !connID.isEmpty {
            lastSocialResyncConnID = connID
            lastSocialResyncAt = resyncClock()
        }
        backgroundRefreshes.submit("friend_requests") { [weak self] _, _ in
            await self?.friendRequestUpdateHandler?()
        }
    }

    public func syncRooms(_ roomIDs: [String], pruneMissing: Bool = true) async {
        await webSocket.ensureRoomsSubscribed(roomIDs, pruneMissing: pruneMissing)
        await refreshSnapshot()
    }

    public func attachDetailController(_ controller: ChatDetailController, roomID: String) async {
        activeDetailController = controller
        activeRoomID = roomID.trimmingCharacters(in: .whitespacesAndNewlines)
        if !activeRoomID.isEmpty {
            await webSocket.ensureRoomsSubscribed([activeRoomID], pruneMissing: false)
        }
        await refreshSnapshot()
    }

    public func detachDetailController(_ controller: ChatDetailController) {
        if activeDetailController === controller {
            activeDetailController = nil
            activeRoomID = ""
        }
    }

    public func attachGroupController(_ controller: any GroupMemberRefreshing, roomID: String) {
        activeGroupController = controller
        activeGroupRoomID = roomID.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    public func detachGroupController(_ controller: any GroupMemberRefreshing) {
        if activeGroupController === controller {
            activeGroupController = nil
            activeGroupRoomID = ""
        }
    }

    private func beginEventLoopIfNeeded() {
        guard eventTask == nil else {
            return
        }
        eventTask = Task { [weak self] in
            guard let self else {
                return
            }
            let stream = await webSocket.eventStream()
            for await event in stream {
                await self.handle(event)
            }
        }
    }

    /// 不进诊断日志的高频事件（输入中、在线状态，以及批量订阅回执 `joined`/`left`）。
    nonisolated static let unloggedEventTypes: Set<String> = [
        "typing", "typing_update", "presence", "presence_update", "user_status", "pong", "joined", "left",
    ]

    /// 事件日志：`message` 由 `handleMessageEvent` 单独记录（ID 与类型）；其它事件只记类型与 ID，不记内容。
    nonisolated static func eventLogLine(_ event: WebSocketServerEvent) -> String? {
        guard event.type != "message", !unloggedEventTypes.contains(event.type) else { return nil }
        var line = "event \(event.type)"
        for key in ["room_id", "message_id", "conn_id"] {
            if let value = event.stringValue(for: key), !value.isEmpty { line += " \(key.replacingOccurrences(of: "_id", with: ""))=\(value)" }
        }
        return line
    }

    /// `message` 事件只记会话/消息 ID、类型、发送者 ID 与是否加密，不记正文。
    nonisolated static func messageLogLine(_ message: ChatMessage) -> String {
        "event message room=\(LogFormat.id(message.roomID)) msg=\(LogFormat.id(message.id)) "
            + "type=\(message.messageType.rawValue) sender=\(LogFormat.id(message.senderID)) "
            + "encrypted=\(message.encryptionMetadata != nil)"
    }

    private func recordJoinedBatch() {
        joinedBatchCount += 1
        guard joinedBatchLogTask == nil else { return }
        joinedBatchLogTask = Task { [weak self] in
            try? await Task.sleep(nanoseconds: 500_000_000)
            guard !Task.isCancelled, let self else { return }
            let count = self.joinedBatchCount
            self.joinedBatchCount = 0
            self.joinedBatchLogTask = nil
            if count > 0 {
                AppLog.info("realtime", "event joined batch=\(count)")
            }
        }
    }

    func handle(_ event: WebSocketServerEvent) async {
        // 大号重连会连续下发上百条 `joined`；非当前打开会话无需跨 actor 拉 snapshot 或逐条写日志。
        if event.type == "joined" {
            let roomID = event.stringValue(for: "room_id")
            if activeRoomID.isEmpty || roomID != activeRoomID {
                recordJoinedBatch()
                return
            }
            AppLog.info("realtime", "event joined room=\(LogFormat.id(roomID)) active=true")
            if let token { await activeDetailController?.refreshPollHistory(token: token) }
            await activeDetailController?.polls?.refreshVisible()
            return
        }
        if event.type == "left" {
            return
        }
        if event.type == "typing_update" {
            handleTypingUpdateEvent(event)
            return
        }
        await refreshSnapshot()
        if let line = Self.eventLogLine(event) { AppLog.info("realtime", line) }
        if GroupRoomChange.eventTypes.contains(event.type),
           let roomID = event.stringValue(for: "room_id")?.trimmingCharacters(in: .whitespacesAndNewlines), !roomID.isEmpty {
            groupRoomChanges.send(GroupRoomChange(roomID: roomID, type: event.type))
        }
        switch event.type {
        case "poll_update":
            if event.stringValue(for: "room_id") == activeRoomID,
               let id = event.stringValue(for: "poll_id") {
                await activeDetailController?.polls?.load(id)
            }
        case "authed":
            let connID = event.stringValue(for: "conn_id") ?? currentConnectionID
            if let connID, !connID.isEmpty { currentConnectionID = connID }
            // 输入状态不补拉：断线期间的旧状态作废，本人上报也重新开始。
            typing.clear()
            typingOutput.stop()
            authedCount += 1
            authenticatedHandler?()
            // 断线期间的分组与设置变更放到事件循环外补齐，不阻塞后续实时消息上屏。
            backgroundRefreshes.submit("authed_metadata") { [weak self] _, _ in
                guard let self, let token = self.token else { return }
                await self.listController.refreshFolders(token: token)
                await self.userSettingsHandler?(nil)
            }
            // 断线重连（非本次 start 的首次鉴权）：补拉会话列表，断线期间其它会话的新消息/未读随之更新。
            // 同一连接 ID 若已在回前台时补拉过，不再重复请求。
            if authedCount > 1 {
                scheduleChatListResync(reason: "reconnect", connID: connID)
                scheduleSocialResync(reason: "reconnect", connID: connID)
            }
            // 开启缺口补拉的详情页（桌面端，018 T026）：先从断线前最新一条按 since_id 补齐，再刷新最新一页的状态。
            // 017：服务端带房间序号时按序号追平；旧服务端 / 没有序号才回退 since_id。
            activeDetailController?.resetSeqSyncSupport()
            let seqResult = await catchUpActiveRoomBySeq(reason: "authed")
            let seqHandled = seqResult != .unavailable
            if !seqHandled, let token, let detail = activeDetailController, detail.fillsHistoryGaps {
                await detail.catchUpMissedMessages(token: token)
            }
            if let token { await activeDetailController?.refreshPollHistory(token: token) }
            await activeDetailController?.polls?.refreshVisible()
        case "typing_update":
            handleTypingUpdateEvent(event)
        case "message":
            await handleMessageEvent(event)
        case "message_read":
            await handleMessageReadEvent(event)
        case "message_update":
            handleMessageUpdateEvent(event)
        case "pin_update":
            await handlePinUpdateEvent(event)
        case "reaction_update":
            await handleReactionUpdateEvent(event)
        case "room_created":
            await refreshChatsFromServer()
        case "room_updated":
            handleRoomUpdatedEvent(event)
            await refreshActiveGroupInfo(event, includesAnnouncement: false)
        case "group_member_changed":
            await handleGroupMemberChangedEvent(event)
        case "group_owner_transferred":
            await handleGroupOwnerTransferredEvent(event)
        case "group_settings_updated":
            await refreshActiveGroupInfo(event, includesAnnouncement: false)
        case "group_announcement_updated":
            await refreshActiveGroupInfo(event, includesAnnouncement: true)
        case "room_history_cleared":
            handleHistoryClearedEvent(event)
        case "group_dissolved":
            handleRoomRemovedEvent(event)
        case "group_invitation":
            await groupInvitationHandler?(event)
        case "friendship_deleted":
            await friendshipDeletedHandler?()
            // 对方删好友：私聊的好友态、备注名等以服务端列表为准（Flutter `_refreshEventTypes` 同口径）。
            scheduleChatListResync(reason: "friendship deleted")
        case "friend_request_update":
            // 组合根会依次请求申请列表与好友列表：放到事件循环外，不阻塞后续消息上屏。
            scheduleSocialResync()
        case "friend_profile_updated":
            handleFriendProfileUpdatedEvent(event)
        case "user_settings_update":
            if let update = UserSettingsUpdateEvent(event: event) { await userSettingsHandler?(update) }
        case "chat_folders_update":
            listController.applyFoldersUpdate(Self.chatFolders(from: event))
        case "room_marked_unread_update":
            handleMarkedUnreadUpdateEvent(event)
        case "messages_hidden", "chat_deleted":
            await handleMessagingGapsEvent(event)
        case "entitlements_update":
            if let update = EntitlementsUpdateEvent(event: event) { entitlementsHandler?(update) }
        case "user_qr_token_update":
            if let token = UserQRToken(event: event) { qrTokenHandler?(token) }
        case "diagnostic_log_request":
            backgroundRefreshes.submit("diagnostic_log_request") { [weak self] _, _ in
                await self?.diagnosticLogRequestHandler?()
            }
        case "error":
            errorMessage = RedCodeUserText.sanitize(event.stringValue(for: "message") ?? "")
        default:
            break
        }
    }

    /// `typing_update {room_id, user_id, is_typing, expires_in_ms}`：记录 / 移除，到期自动消失。
    private func handleTypingUpdateEvent(_ event: WebSocketServerEvent) {
        guard let roomID = event.stringValue(for: "room_id"), let userID = event.stringValue(for: "user_id") else { return }
        var expires: Int?
        if case .number(let value)? = event["expires_in_ms"] { expires = Int(value) }
        typing.apply(roomID: roomID, userID: userID, isTyping: event.boolValue(for: "is_typing") ?? false, expiresInMs: expires)
    }

    /// `chat_folders_update` 的 `folders`：逐个解码，坏条目跳过。
    static func chatFolders(from event: WebSocketServerEvent) -> [ChatFolder] {
        guard case .array(let items)? = event["folders"] else { return [] }
        let encoder = JSONEncoder()
        let decoder = JSONDecoder()
        return items.compactMap { item in
            guard let data = try? encoder.encode(item) else { return nil }
            return try? decoder.decode(ChatFolder.self, from: data)
        }
    }

    private func handleMarkedUnreadUpdateEvent(_ event: WebSocketServerEvent) {
        var roomIDs: [String] = []
        if case .array(let items)? = event["room_ids"] {
            roomIDs = items.compactMap(\.stringValue)
        }
        do {
            try listController.applyMarkedUnreadUpdate(
                roomIDs: roomIDs,
                marked: event.boolValue(for: "marked_unread") ?? false,
                readAll: event.boolValue(for: "read_all") ?? false
            )
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    private func handleMessageEvent(_ event: WebSocketServerEvent) async {
        do {
            let envelope = try ChatMessage(webSocketEvent: event, currentUserID: currentUserID)
            AppLog.info("realtime", Self.messageLogLine(envelope))
            let cachedMessage = try messageCacheStore.loadMessages(roomID: envelope.roomID)
                .first(where: { $0.id == envelope.id })
                .map(ChatMessage.init(cacheDraft:))
            let message = try await incomingResolver.resolve(
                envelope,
                source: .webSocket,
                accountID: currentUserID ?? "",
                token: token ?? "",
                cachedMessage: cachedMessage
            )
            try persistMessage(message)
            // 017：实时帧按房间序号检测空洞；当前房间出现跳号时等乱序窗口后补拉，其它房间只抬高 `latest_seq`（打开时追平）。
            if seqBook.observeLive(roomID: message.roomID, seq: message.roomSeq ?? envelope.roomSeq) == .gap,
               message.roomID == activeRoomID, let token {
                activeDetailController?.noteSequenceGap(token: token)
            }
            try listController.applyIncomingMessage(message, currentUserID: currentUserID)
            let chat = listController.chats.first { $0.roomID == message.roomID }
            await localNotificationService?.maybeShowChatMessage(message, chat: chat)

            if activeRoomID == message.roomID, let activeDetailController {
                try activeDetailController.applyIncomingMessage(message)
                try await markActiveRoomReadIfNeeded(message.roomID)
            }
        } catch {
            AppLog.warn(
                "realtime",
                "message handling failed room=\(LogFormat.id(event.stringValue(for: "room_id"))) msg=\(LogFormat.id(event.stringValue(for: "message_id") ?? event.stringValue(for: "id")))",
                error: error
            )
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    private func handleMessageReadEvent(_ event: WebSocketServerEvent) async {
        let roomID = event.stringValue(for: "room_id") ?? ""
        let messageID = event.stringValue(for: "message_id") ?? ""
        let readerID = event.stringValue(for: "reader_id") ?? ""
        // 水位时间（新服务端）；缺失时按点名消息的时间推断。
        let readUntil = parseDate(event["read_until_at"])
        do {
            if let currentUserID, !currentUserID.isEmpty, readerID == currentUserID {
                await applyOwnRead(roomID: roomID, messageID: messageID, readUntil: readUntil, unreadCount: Self.unreadCount(event))
            } else {
                try listController.applyMessageRead(roomID: roomID, readerID: readerID, currentUserID: currentUserID)
            }
            if activeRoomID == roomID, let activeDetailController {
                try activeDetailController.applyMessageRead(
                    messageID: messageID,
                    readerID: readerID,
                    currentUserID: currentUserID,
                    readUntil: readUntil
                )
            }
            try updateCachedMessages(roomID: roomID) { messages in
                guard readerID != currentUserID,
                      let watermark = readUntil ?? messages.first(where: { $0.id == messageID })?.timestamp else {
                    return messages
                }
                return ChatDetailController.applyingReadWatermark(
                    messages,
                    watermark: watermark,
                    namedMessageID: messageID,
                    currentUserID: currentUserID
                )
            }
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    /// `message_read` 的 `unread_count`（只投递给读者本人；JSON 数字，protobuf 显式 0 解成 null 时按缺省处理）。
    nonisolated static func unreadCount(_ event: WebSocketServerEvent) -> Int? {
        guard case .number(let value)? = event["unread_count"], value.isFinite else { return nil }
        return max(Int(value), 0)
    }

    /// 本人已读（015 FR-024）：带 `unread_count` 时覆盖本地未读（缺省时沿用旧逻辑清零），撤回已读部分的系统通知，
    /// 并广播水位给打开中的会话页。列表末条晚于水位时再拉一次会话列表（R8：计数后又到的新消息可能被覆盖少计）。
    private func applyOwnRead(roomID: String, messageID: String, readUntil: Date?, unreadCount: Int?) async {
        let cached = (try? messageCacheStore.loadMessages(roomID: roomID)) ?? []
        let namedMessage = cached.first(where: { $0.id == messageID })
        let watermark = readUntil ?? namedMessage?.timestamp
        // 若缓存表明 WS 事件携带的 messageID 早于 readUntil，不再把旧 ID 当成新水位的 lastReadMessageID。
        let safeMessageID: String?
        if let readUntil, let namedMessage, namedMessage.timestamp < readUntil {
            safeMessageID = nil
        } else {
            safeMessageID = messageID
        }
        do {
            if let unreadCount {
                let needsResync = try listController.applyOwnReadCount(
                    roomID: roomID, unreadCount: unreadCount, readUntil: watermark, messageID: safeMessageID
                )
                if needsResync { scheduleChatListResync(reason: "own read count") }
            } else {
                try listController.applyMessageRead(roomID: roomID, readerID: currentUserID ?? "", currentUserID: currentUserID)
            }
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
        if let watermark {
            ownReadProgress.send(OwnReadProgress(roomID: roomID, watermark: ChatViewportReadWatermark(readUntil: watermark)))
        }
        var times: [String: Date] = [:]
        for message in cached { times[message.id] = message.timestamp }
        await localNotificationService?.retractReadNotifications(
            roomID: roomID, readUntil: watermark, unreadCount: unreadCount ?? 0, messageTimes: times
        )
    }

    /// 本机视口已读上报成功（015 FR-021）：本地估计会话未读（只降不升）并撤回已读部分的通知；
    /// 真实未读随后由本人 `message_read` 的 `unread_count` 覆盖。
    public func applyLocalReadReport(
        roomID: String,
        readMessage: ChatMessage,
        remaining: Int?,
        remainingMentions: (count: Int, firstID: String?)? = nil
    ) async {
        do {
            try listController.applyLocalReadEstimate(
                roomID: roomID, readMessage: readMessage, remaining: remaining, remainingMentions: remainingMentions
            )
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
        let cached = (try? messageCacheStore.loadMessages(roomID: roomID)) ?? []
        var times: [String: Date] = [:]
        for message in cached { times[message.id] = message.timestamp }
        // 本机路径始终按水位撤回（独立复核 #5）：本地估计未读为 0 不代表服务端没有更新的未读——
        // WS 断开期间 APNs 已弹出的新消息通知不在本地计数里，按“未读为 0 撤回全部”会把它们误撤。
        await localNotificationService?.retractReadNotifications(
            roomID: roomID, readUntil: readMessage.timestamp, unreadCount: nil, messageTimes: times
        )
    }

    /// `friend_profile_updated`：好友改了昵称 / 头像时重读 `/chats`，私聊名称与头像以服务端为准（018 FR-024）。
    /// 019 FR-015：删号时服务端把用户名改成 `deleted_<id>` 占位推给好友，对应私聊先立即切到“对方已注销”禁用态
    /// （会话页读列表里的 `peerDeleted`），再随列表重读。
    public func handleFriendProfileUpdatedEvent(_ event: WebSocketServerEvent) {
        guard let userID = event.stringValue(for: "user_id"), !userID.isEmpty else { return }
        let username = event.stringValue(for: "username") ?? ""
        let deleted = event.boolValue(for: "account_deleted") == true || Self.isDeletedAccountPlaceholder(username)
        if deleted { listController.markPeerAccountDeleted(userID: userID) }
        scheduleChatListResync(reason: "friend profile updated")
    }

    /// `room_updated`（群名、头像、简介变更）：列表里的群名立即换成新名（会话标题随列表变化），
    /// 再重读 `/chats` 取头像等其余字段（018 FR-024，与 Flutter `_refreshEventTypes` 一致）。
    func handleRoomUpdatedEvent(_ event: WebSocketServerEvent) {
        let roomID = event.stringValue(for: "room_id")?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        guard !roomID.isEmpty else { return }
        let name = event.stringValue(for: "room_name")?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        if !name.isEmpty, let chat = listController.chats.first(where: { $0.roomID == roomID }),
           chat.roomType == .group, chat.displayName != name {
            try? listController.updateLocalChat(roomID: roomID, displayName: name)
        }
        scheduleChatListResync(reason: "room updated")
    }

    /// `group_member_changed` 是本人被移出（`kicked`）或退出（`left`）。
    nonisolated static func isSelfRemoval(_ event: WebSocketServerEvent, currentUserID: String?) -> Bool {
        guard let currentUserID, !currentUserID.isEmpty,
              event.stringValue(for: "member_id") == currentUserID else { return false }
        let change = event.stringValue(for: "change_type") ?? ""
        return change == "kicked" || change == "left"
    }

    /// 删号后的占位用户名（`deleted_<id>`，见 019 contracts 第 7 节）。
    public static func isDeletedAccountPlaceholder(_ username: String) -> Bool {
        username.hasPrefix("deleted_") && username.count > "deleted_".count
    }

    /// `message_update`：`update_type` 为 `edited` 时回写新正文与已编辑标记，`deleted`（或旧版 `is_deleted`）时标记删除。
    func handleMessageUpdateEvent(_ event: WebSocketServerEvent) {
        let roomID = event.stringValue(for: "room_id") ?? ""
        let messageID = event.stringValue(for: "message_id") ?? ""
        let isDeleted = event.boolValue(for: "is_deleted") ?? false
        let updateType = event.stringValue(for: "update_type") ?? (isDeleted ? "deleted" : "")
        do {
            switch updateType {
            case "edited":
                let content = event.stringValue(for: "content") ?? ""
                guard !roomID.isEmpty, !messageID.isEmpty,
                      !content.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
                    return
                }
                let editedAt = parseDate(event["edited_at"])
                if activeRoomID == roomID, let activeDetailController {
                    try activeDetailController.applyMessageEdit(messageID: messageID, content: content, editedAt: editedAt)
                }
                try updateCachedMessages(roomID: roomID) { messages in
                    messages.map { message in
                        message.id == messageID
                            ? message.replacingEdited(content: content, editedAt: editedAt)
                            : message
                    }
                }
                try listController.applyMessageEdited(roomID: roomID, messageID: messageID, content: content)
            case "deleted":
                // 群主/管理员撤回他人消息时带 recalled_by_admin=true；019 起另带 deleted_reason / deleted_by。
                guard let info = MessageRecallInfo(event: event) else { return }
                if activeRoomID == roomID, let activeDetailController {
                    try activeDetailController.applyRecall(info)
                }
                let reason = info.deletedReason ?? (info.isAdminRecall ? .recalledByAdmin : .recalled)
                let retain = !info.isAdminRecall && retentionPolicy.retains(reason)
                try updateCachedMessages(roomID: roomID) { messages in
                    messages.map { message in
                        message.id == messageID
                            ? message.replacingDeleted(
                                recalledByAdmin: info.isAdminRecall, reason: reason, deletedBy: info.deletedBy, retainOriginal: retain
                            )
                            : message.replacingQuoteDeleted(ids: [messageID])
                    }
                }
                // 命中会话末条：列表预览立即换成占位（不按权益保留原文，服务端末条口径同样排除），再按服务端重取末条。
                if try listController.applyLastMessageDeleted(
                    roomID: roomID, messageID: messageID, recalledByAdmin: info.isAdminRecall
                ) {
                    scheduleChatListResync(reason: "last message deleted")
                }
            default:
                break
            }
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    private func handlePinUpdateEvent(_ event: WebSocketServerEvent) async {
        let roomID = event.stringValue(for: "room_id") ?? ""
        let messageID = event.stringValue(for: "message_id") ?? ""
        let isPinned = event.boolValue(for: "is_pinned") ?? false
        let pinnedAt = parseDate(event["pinned_at"])
        let pinnedBy = event.stringValue(for: "pinned_by")
        do {
            if activeRoomID == roomID, let activeDetailController {
                try activeDetailController.applyPinUpdate(
                    messageID: messageID,
                    isPinned: isPinned,
                    pinnedAt: pinnedAt,
                    pinnedBy: pinnedBy
                )
            }
            try updateCachedMessages(roomID: roomID) { messages in
                messages.map { message in
                    message.id == messageID
                        ? message.replacingPinned(isPinned, pinnedAt: pinnedAt, pinnedBy: pinnedBy)
                        : message
                }
            }
            // 置顶栏以服务端置顶列表为准（含未加载到本地的消息）。
            if activeRoomID == roomID, let activeDetailController, let token {
                await activeDetailController.refreshPinnedMessages(token: token)
            }
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    private func handleReactionUpdateEvent(_ event: WebSocketServerEvent) async {
        let roomID = event.stringValue(for: "room_id") ?? ""
        let messageID = event.stringValue(for: "message_id") ?? ""
        guard activeRoomID == roomID, let activeDetailController, let token else {
            return
        }
        do {
            try await activeDetailController.refreshReactions(messageID: messageID, token: token)
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    /// 历史被清空：会话仍保留，只清空本地消息缓存、当前页消息与列表预览（Android 会先移除再靠下一次刷新找回，iOS 直接保留避免闪烁）。
    func handleHistoryClearedEvent(_ event: WebSocketServerEvent) {
        let roomID = event.stringValue(for: "room_id")?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        guard !roomID.isEmpty else {
            return
        }
        // 019：接收方按权益保留原文（`retained`）时不清空本地历史，只插入提示；为对方删除（4）时把之前的消息标为已删除。
        if let info = RoomHistoryClearedInfo(event: event), info.retained {
            do {
                // 为对方删除（4）与对方清空（3，T043 起同样以 `is_deleted` 返回原文）：之前的消息标为已删除并按权益保留原文，
                // 权益收窄时与撤回一样擦除。
                let reason = info.deletedReason ?? .historyCleared
                if reason == .deletedForBoth || reason == .historyCleared {
                    let cutoff = info.clearedAt ?? Date()
                    let retain = retentionPolicy.retains(reason)
                    try updateCachedMessages(roomID: roomID) { messages in
                        messages.map { message in
                            guard !message.isDeleted, !message.id.hasPrefix("local-"), message.timestamp <= cutoff,
                                  message.messageType != .system else { return message }
                            return message.replacingDeleted(reason: reason, deletedBy: info.clearedBy, retainOriginal: retain)
                        }
                    }
                    // 为对方删除（4）：服务端会话末条不算这类消息（对方清空 3 + 权益保留时照常算，不改预览）。
                    if reason == .deletedForBoth,
                       let chat = listController.chats.first(where: { $0.roomID == roomID }),
                       let lastID = chat.lastMessageID, let lastAt = chat.lastMessageAt, lastAt <= cutoff,
                       try listController.applyLastMessageDeleted(roomID: roomID, messageID: lastID, recalledByAdmin: false) {
                        scheduleChatListResync(reason: "last message deleted for both")
                    }
                }
                if activeRoomID == roomID, let activeDetailController {
                    try activeDetailController.applyHistoryCleared(info)
                }
            } catch {
                errorMessage = RedCodeUserText.message(for: error)
            }
            return
        }
        do {
            try messageCacheStore.clear(roomID: roomID)
            try listController.applyHistoryCleared(roomID: roomID)
            if activeRoomID == roomID, let activeDetailController {
                try activeDetailController.applyHistoryCleared()
            }
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    /// 019 本人设备事件：`messages_hidden`（仅自己删除）、`chat_deleted`（删除聊天）。
    func handleMessagingGapsEvent(_ event: WebSocketServerEvent) async {
        guard let parsed = MessagingGapsEvent(event: event) else { return }
        do {
            switch parsed {
            case .messagesHidden(let roomID, let messageIDs):
                let ids = Set(messageIDs)
                try updateCachedMessages(roomID: roomID) { $0.filter { !ids.contains($0.id) } }
                if activeRoomID == roomID, let activeDetailController {
                    try activeDetailController.applyMessagesHidden(roomID: roomID, messageIDs: messageIDs)
                }
                // 隐藏的是会话末条：重新读取会话列表（预览回退到上一条可见消息，按服务端可见规则）。
                if let chat = listController.chats.first(where: { $0.roomID == roomID }),
                   let last = chat.lastMessageID, ids.contains(last) {
                    await resyncChats(reason: "last message hidden")
                }
            case .chatDeleted(let roomID, _, _, let leftGroup):
                try listController.applyChatDeleted(roomID: roomID, messageCacheStore: messageCacheStore)
                if activeRoomID == roomID, let activeDetailController {
                    try activeDetailController.applyHistoryCleared(roomID: roomID)
                }
                if leftGroup {
                    await syncRooms(listController.chats.map(\.roomID), pruneMissing: true)
                }
            }
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    private func handleRoomRemovedEvent(_ event: WebSocketServerEvent) {
        let roomID = event.stringValue(for: "room_id") ?? ""
        guard !roomID.isEmpty else {
            return
        }
        do {
            try listController.removeRoom(roomID)
            try messageCacheStore.clear(roomID: roomID)
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
        Task {
            await syncRooms(listController.chats.map(\.roomID), pruneMissing: true)
        }
    }

    private func handleGroupMemberChangedEvent(_ event: WebSocketServerEvent) async {
        let roomID = event.stringValue(for: "room_id")?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        guard !roomID.isEmpty else {
            errorMessage = RedCodeL10n.string("error_generic")
            return
        }
        // 本人被移出：会话立即出列表（服务端 `/chats` 只列本人仍在的群，与 Flutter 重读后的结果一致）；
        // 其余变更（加入、角色、禁言）同样重读 `/chats`。多条事件合并成在途请求。
        if Self.isSelfRemoval(event, currentUserID: currentUserID) {
            do {
                try listController.removeRoom(roomID)
            } catch {
                errorMessage = RedCodeUserText.message(for: error)
            }
        }
        scheduleChatListResync(reason: "group member changed")
        var handlingError: Error?
        do {
            try await roomEventHandler.reconcile(roomID: roomID)
        } catch {
            handlingError = error
        }
        let refreshError = await refreshActiveGroupMembers(roomID: roomID)
        handlingError = handlingError ?? refreshError
        if let handlingError {
            errorMessage = RedCodeUserText.message(for: handlingError)
        }
    }

    /// `group_owner_transferred`（服务端只发这一条，不另发 `group_member_changed`）：打开中的群资料按服务端重读成员与角色，
    /// 管理入口随之刷新。会话列表不带角色，不重读。
    private func handleGroupOwnerTransferredEvent(_ event: WebSocketServerEvent) async {
        let roomID = event.stringValue(for: "room_id")?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        guard !roomID.isEmpty else { return }
        if let error = await refreshActiveGroupMembers(roomID: roomID) {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    /// 打开中的群资料是这个群时重读群资料 / 设置（公告事件另重读公告），群名、简介、开关、公告即时更新。
    /// 重读在事件循环外执行（审查 M5）：同一个群重读进行中再来事件时合并为结束后补读一次，公告标记按 OR 合并。
    private func refreshActiveGroupInfo(_ event: WebSocketServerEvent, includesAnnouncement: Bool) async {
        let roomID = event.stringValue(for: "room_id")?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        guard !roomID.isEmpty, activeGroupRoomID == roomID, activeGroupController != nil, token != nil else { return }
        backgroundRefreshes.submit("group_info:\(roomID)", flag: includesAnnouncement) { [weak self] _, announcement in
            await self?.performActiveGroupInfoRefresh(roomID: roomID, includesAnnouncement: announcement)
        }
    }

    private func performActiveGroupInfoRefresh(roomID: String, includesAnnouncement: Bool) async {
        // 执行时再确认：期间可能已离开这个群或退出登录。
        guard activeGroupRoomID == roomID, let activeGroupController, let token else { return }
        do {
            try await activeGroupController.refreshGroupInfo(roomID: roomID, token: token, includesAnnouncement: includesAnnouncement)
        } catch {
            AppLog.warn("realtime", "refresh open group info failed room=\(LogFormat.id(roomID))", error: error)
        }
    }

    /// 打开中的群资料（`attachGroupController`）是这个群时重读成员；返回失败原因。
    private func refreshActiveGroupMembers(roomID: String) async -> Error? {
        guard activeGroupRoomID == roomID, let activeGroupController, let token, let currentUserID else { return nil }
        do {
            try await activeGroupController.refreshMembers(roomID: roomID, token: token, currentUserID: currentUserID)
            return nil
        } catch {
            return error
        }
    }

    @discardableResult
    private func refreshChatsFromServer() async -> Bool {
        guard let token else {
            return false
        }
        do {
            try await listController.refreshChats(token: token)
            await syncRooms(listController.chats.map(\.roomID), pruneMissing: true)
            // 017：会话列表的 `latest_seq` 判断各房间是否落后；当前房间立即追平，其它房间打开时追平。
            for chat in listController.chats {
                if let latest = chat.latestSeq { seqBook.noteLatest(roomID: chat.roomID, latestSeq: latest) }
            }
            if !activeRoomID.isEmpty, seqBook.isBehind(roomID: activeRoomID) {
                await catchUpActiveRoomBySeq(reason: "chat-list")
            }
            scheduleMessageCachePrewarm()
            return true
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            return false
        }
    }

    /// 预热顶部前 N 个尚未缓存消息的会话（只读拉取首屏并合并写入本地缓存），减少跨区首次点开转圈。
    func scheduleMessageCachePrewarm() {
        guard prewarmTask == nil, prewarmLimit > 0, prewarmPageSize > 0,
              token != nil, currentUserID != nil, !listController.chats.isEmpty else {
            return
        }
        prewarmTask = Task { [weak self] in
            defer { self?.prewarmTask = nil }
            await self?.runMessageCachePrewarm()
        }
    }

    private func runMessageCachePrewarm() async {
        if prewarmDelay > 0 {
            try? await Task.sleep(nanoseconds: UInt64(prewarmDelay * 1_000_000_000))
        }
        guard !Task.isCancelled,
              let token,
              let accountID = currentUserID,
              !listController.chats.isEmpty else {
            return
        }
        let cachedRoomIDs = Set((try? messageCacheStore.listRoomIDs()) ?? [])
        let candidates = listController.chats
            .map(\.roomID)
            .filter { roomID in
                !roomID.isEmpty
                    && roomID != activeRoomID
                    && !cachedRoomIDs.contains(roomID)
                    && !attemptedPrewarmRoomIDs.contains(roomID)
            }
        let targets = Array(candidates.prefix(prewarmLimit))
        guard !targets.isEmpty else { return }
        for roomID in targets { attemptedPrewarmRoomIDs.insert(roomID) }

        let batchSize = max(prewarmConcurrency, 1)
        let pageSize = prewarmPageSize
        var warmed = 0
        for batch in targets.chunked(into: batchSize) {
            guard !Task.isCancelled, self.token == token, self.currentUserID == accountID else { break }
            let fetched: [(String, [ChatMessage]?)] = await withTaskGroup(of: (String, [ChatMessage]?).self) { group in
                for roomID in batch {
                    group.addTask { [weak self] in
                        guard let self else { return (roomID, nil) }
                        let remote = try? await self.listController.loadMessagesForPrewarm(
                            roomID: roomID,
                            token: token,
                            limit: pageSize
                        )
                        return (roomID, remote)
                    }
                }
                var results: [(String, [ChatMessage]?)] = []
                for await pair in group { results.append(pair) }
                return results
            }
            guard !Task.isCancelled, self.token == token, self.currentUserID == accountID else { break }
            for (roomID, remote) in fetched {
                guard let remote, !remote.isEmpty else { continue }
                do {
                    let current = (try? messageCacheStore.loadMessages(roomID: roomID)
                        .map(ChatMessage.init(cacheDraft:))
                        .hydratingShellQuotes()) ?? []
                    var resolved: [ChatMessage] = []
                    resolved.reserveCapacity(remote.count)
                    for message in remote {
                        let existing = current.first { $0.id == message.id }
                        resolved.append(
                            try await incomingResolver.resolve(
                                message,
                                source: .history,
                                accountID: accountID,
                                token: token,
                                cachedMessage: existing
                            )
                        )
                    }
                    guard !Task.isCancelled, self.token == token, self.currentUserID == accountID else { break }
                    let latestLocal = (try? messageCacheStore.loadMessages(roomID: roomID)
                        .map(ChatMessage.init(cacheDraft:))
                        .hydratingShellQuotes()) ?? []
                    let merged = ChatDetailController.mergeMessages(current: latestLocal, incoming: resolved)
                    try messageCacheStore.saveMessages(roomID: roomID, messages: merged.map(\.cacheDraft))
                    warmed += 1
                } catch {
                    // 单会话预热或解密失败不影响其它会话，下次打开房间再走正常流程。
                }
            }
        }
        AppLog.info("chat", "prewarm done rooms=\(warmed)/\(targets.count)")
    }

    private func markActiveRoomReadIfNeeded(_ roomID: String) async throws {
        guard let token else {
            return
        }
        // 详情页的已读闸门拦下时（桌面端窗口不在前台等，018 T026）不清零列表未读；未设闸门时与之前一致。
        let reported = try await activeDetailController?.markLatestIncomingRead(token: token, currentUserID: currentUserID) ?? true
        if reported, let currentUserID {
            try listController.applyMessageRead(roomID: roomID, readerID: currentUserID, currentUserID: currentUserID)
        }
    }

    private func persistMessage(_ message: ChatMessage) throws {
        try updateCachedMessages(roomID: message.roomID) { messages in
            ChatDetailController.mergeMessages(current: messages, incoming: [message])
        }
    }

    private func updateCachedMessages(
        roomID: String,
        transform: ([ChatMessage]) -> [ChatMessage]
    ) throws {
        let roomID = roomID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !roomID.isEmpty else {
            return
        }
        let current = try messageCacheStore.loadMessages(roomID: roomID).map(ChatMessage.init(cacheDraft:)).hydratingShellQuotes()
        let updated = transform(current)
        try messageCacheStore.saveMessages(roomID: roomID, messages: updated.map(\.cacheDraft))
    }

    /// 读 WebSocket 当前状态（连接状态提示每 0.5 秒调用；断线时没有事件，不能只靠事件刷新）。
    private func pollConnectionStatus() async -> WebSocketConnectionStatus {
        let status = await webSocket.snapshot().status
        connectionStatus = status
        return status
    }

    private func refreshSnapshot() async {
        let snapshot = await webSocket.snapshot()
        connectionStatus = snapshot.status
        currentConnectionID = snapshot.connectionID
        errorMessage = snapshot.lastError.isEmpty ? errorMessage : RedCodeUserText.sanitize(snapshot.lastError)
    }
}

private func parseDate(_ value: JSONValue?) -> Date? {
    switch value {
    case .number(let number):
        let seconds = number > 1_000_000_000_000 ? number / 1000 : number
        return Date(timeIntervalSince1970: seconds)
    case .string(let string):
        guard !string.isEmpty else {
            return nil
        }
        let fractionalFormatter = ISO8601DateFormatter()
        fractionalFormatter.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        if let date = fractionalFormatter.date(from: string) {
            return date
        }
        let formatter = ISO8601DateFormatter()
        formatter.formatOptions = [.withInternetDateTime]
        return formatter.date(from: string)
    case .bool, .array, .object, .null, .none:
        return nil
    }
}
