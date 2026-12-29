import Foundation
import RedCodeCore
import RedCodeNetworking

/// 视口已读（015 FR-021/FR-022，iOS T060）的纯状态：哪些消息行在视口里、已确认的已读水位、能否上报。
///
/// 规则（与桌面 `cc_read_cond` 一致）：
/// - 只在 App 前台（`scenePhase == .active`）、会话页可见（未被子页面盖住、所在 Tab 可见）且首屏定位完成时上报；
/// - 上报目标是**视口内**最新一条可计未读的他人消息（不是会话末条）：停在历史位置时新消息不在视口里，不会被标已读；
///   离开底部后往下翻也按视口逐步推进；
/// - 水位只前进：不比已确认 / 在途 / 被拒的水位新的不再报（服务端水位同样单调）。
public struct ChatViewportReadState: Equatable, Sendable {
    public private(set) var visibleIDs: Set<String> = []
    public var isAppActive = true
    public var isPageVisible = false
    /// 首屏定位（未读分隔线）完成：之前排出过的最新几行、跳转途中扫过的行都不算看到。
    public var isPositionSettled = false
    /// 已确认的已读水位：本机上报成功、本人他端已读，或进入会话时服务端给出的已读位置。
    private(set) var acked: ChatMessageOrderKey?
    /// 正在上报的目标。
    private(set) var inFlight: ChatMessageOrderKey?
    /// 被服务端拒绝（403/404 等不可重试）的最新目标：不比它新的不再反复上报。
    private(set) var rejected: ChatMessageOrderKey?

    public init() {}

    public var canReport: Bool { isAppActive && isPageVisible && isPositionSettled }

    /// 用列表此刻真正在视口里的行替换记录（行的出现 / 消失回调可能滞后）。
    public mutating func replaceVisible(_ ids: Set<String>) { visibleIDs = ids }
    public mutating func rowAppeared(_ id: String) { visibleIDs.insert(id) }
    public mutating func rowDisappeared(_ id: String) { visibleIDs.remove(id) }

    /// 能计入未读、可作为已读上报目标的消息：他人发的、服务端已确认的非系统、未删除消息（口径同服务端未读数）。
    public static func isReportable(_ message: ChatMessage, currentUserID: String) -> Bool {
        !message.id.isEmpty && !message.id.hasPrefix("local-")
            && !message.senderID.isEmpty && message.senderID != currentUserID
            && message.messageType != .system && !message.isDeleted
            && message.status != .sending && message.status != .failed
    }

    static func key(_ message: ChatMessage) -> ChatMessageOrderKey {
        ChatMessageOrderKey(at: message.timestamp, id: message.id)
    }

    /// 现在应上报的消息：可上报时，视口内最新一条可上报消息，且比已确认 / 在途 / 被拒的水位都新。
    public func target(in messages: [ChatMessage], currentUserID: String) -> ChatMessage? {
        guard canReport, !visibleIDs.isEmpty else { return nil }
        let candidate = messages
            .filter { visibleIDs.contains($0.id) && Self.isReportable($0, currentUserID: currentUserID) }
            .max { Self.key($0) < Self.key($1) }
        guard let candidate else { return nil }
        let key = Self.key(candidate)
        for floor in [acked, inFlight, rejected].compactMap({ $0 }) where key <= floor {
            return nil
        }
        return candidate
    }

    /// 记下已确认水位（只前进）。
    mutating func acknowledge(_ key: ChatMessageOrderKey) {
        if let acked, key <= acked { return }
        acked = key
    }

    mutating func begin(_ key: ChatMessageOrderKey) { inFlight = key }

    mutating func finish(_ key: ChatMessageOrderKey, outcome: ChatViewportReadOutcome) {
        if inFlight == key { inFlight = nil }
        switch outcome {
        case .reported: acknowledge(key)
        case .rejected: if rejected.map({ key > $0 }) ?? true { rejected = key }
        case .failed, .skipped: break
        }
    }

    /// 进入会话时的已读位置（服务端水位）：优先 `last_read_at`，再 `last_read_message_id` 对应的已加载消息；
    /// 服务端两者都没给（旧服务端）且未读为 0 时才取已加载的最新一条。都没有时为 nil（视口内的都可以报）。
    ///
    /// 独立复核 #8：不能“未读为 0 就取最新”——enterRoom 的 HTTP 已拿到新消息、而 WS 事件未处理时列表未读仍是 0，
    /// 水位直接设到最新会让这条消息永不上报，徽标卡 1。服务端水位（真实已读位置）在场时以它为准。
    public static func initialWatermark(
        messages: [ChatMessage],
        lastReadMessageID: String?,
        lastReadAt: Date?,
        unreadCount: Int
    ) -> ChatViewportReadWatermark? {
        if let lastReadAt {
            // 同一时刻的消息一并算读到（服务端按 created_at 比较）。
            return ChatViewportReadWatermark(key: ChatMessageOrderKey(at: lastReadAt, id: ChatViewportReadWatermark.maxID))
        }
        if let lastReadMessageID, let read = messages.first(where: { $0.id == lastReadMessageID }) {
            return ChatViewportReadWatermark(key: key(read))
        }
        if unreadCount <= 0, lastReadMessageID == nil, let latest = messages.max(by: { key($0) < key($1) }) {
            return ChatViewportReadWatermark(key: key(latest))
        }
        return nil
    }

    /// 会话页对视口已读而言是否“可见”（独立复核 #3）：所在 Tab 被选中、enterRoom 已完成，
    /// 且没有 sheet / fullScreenCover（置顶列表、贴纸商店、相册、相机、文件选取、翻译语言）盖住。
    /// 推入子页面会触发 onDisappear（reset），不在这里判断。
    public static func isPageVisible(tabSelected: Bool, watermarkReady: Bool, coveredByModal: Bool) -> Bool {
        tabSelected && watermarkReady && !coveredByModal
    }

    /// 首屏定位（未读分隔线）完成前列表能否直接停在最新一条（独立复核 #2）：只有已知没有未读时才可以。
    /// 有未读时要等落点：页面据此先按住列表不显示，定位前也不追随新消息滚到底部。
    /// （倒排列表首屏总会先排出最新的几行；这些行不会被误报已读，靠的是上报前按真实可见行校正，见 `visibleRowsProvider`。）
    public static func mayScrollToLatestBeforeAnchor(anchorResolved: Bool, knownUnread: Int) -> Bool {
        anchorResolved || knownUnread <= 0
    }

    /// 首屏未读锚点是否可以最终落定：需已进入房间（`!roomID.isEmpty`）、远端首次同步已完成（`!isLoading && !isSyncing`）、
    /// 有可展示消息且不在跳转上下文模式，避免 `primeFromCache` 提前置 `isLoading = false` 时锁死旧锚点。
    public static func canResolveUnreadAnchor(
        alreadyResolved: Bool,
        roomID: String,
        isLoading: Bool,
        isSyncing: Bool,
        hasMessages: Bool,
        isViewingContext: Bool
    ) -> Bool {
        !alreadyResolved && !roomID.isEmpty && !isLoading && !isSyncing && hasMessages && !isViewingContext
    }
}

/// 已读水位（时间 + ID 定序）。
public struct ChatViewportReadWatermark: Equatable, Sendable {
    let key: ChatMessageOrderKey

    /// 比任何服务端消息 ID（UUID 小写十六进制与 `-`）都大，用于“该时刻及之前全部已读”。
    static let maxID = "~"

    /// 本人他端已读事件的 `read_until_at`：该时刻及之前的消息都已读。
    public init(readUntil: Date) {
        key = ChatMessageOrderKey(at: readUntil, id: Self.maxID)
    }

    init(key: ChatMessageOrderKey) { self.key = key }

    public var date: Date { key.at }
}

public enum ChatViewportReadOutcome: Equatable, Sendable {
    case reported
    /// 服务端明确拒绝（403/404 等）：不重试同一水位。
    case rejected
    /// 网络 / 超时 / 5xx / 401：退避后重试。
    case failed
    /// 没有发请求（未登录）：不算已读、不记拒绝、不退避重试；之后视口 / 可见性变化时照常再看。
    case skipped

    /// 失败分类：网络、超时、5xx、401（令牌刷新后可成功）、408 / 429 可重试；其它 4xx 视为拒绝。
    /// 未登录（`ChatViewportReadSkipped`）不重试（独立复核 #9）。
    public static func classify(_ error: Error) -> ChatViewportReadOutcome {
        if error is ChatViewportReadSkipped { return .skipped }
        guard let failure = error as? NetworkFailure, let status = failure.statusCode else { return .failed }
        if status == 401 || status == 408 || status == 429 { return .failed }
        return (400..<500).contains(status) ? .rejected : .failed
    }
}

/// 上报闭包没有发请求（例如已退出登录、没有会话令牌）时抛出：上报器既不重试也不记拒绝。
public struct ChatViewportReadSkipped: Error, Equatable, Sendable {
    public init() {}
}

/// 视口已读上报器（015 T060）：消息行出现 / 消失、前后台、页面可见性变化时调用；节流 400ms 后按当时的视口上报一次，
/// 失败按 1/2/5/10 秒退避重试，上报成功后通过 `onReported` 让调用方本地更新会话未读。
@MainActor
public final class ChatViewportReadReporter {
    public typealias Report = @MainActor (_ message: ChatMessage) async throws -> Void
    public typealias Sleep = @Sendable (_ seconds: TimeInterval) async -> Void

    public private(set) var state = ChatViewportReadState()
    /// 本次会话内成功上报次数（诊断与测试）。
    public private(set) var reportCount = 0
    public var throttle: TimeInterval = 0.4
    public var retryDelays: [TimeInterval] = [1, 2, 5, 10]
    public var onReported: (@MainActor (_ message: ChatMessage) -> Void)?
    /// 列表此刻真正在视口里的行（可选）：给了就在每次上报前以它为准，返回 nil 时沿用行出现 / 消失的记录。
    public var visibleRowsProvider: (@MainActor () -> Set<String>?)?

    private let sleep: Sleep
    private var messages: @MainActor () -> [ChatMessage] = { [] }
    private var currentUserID = ""
    private var report: Report?
    private var generation = 0
    private var failures = 0
    /// 正在上报（同一时刻最多一条，结束后再按当时视口看一次）。
    private var isFlushing = false
    /// 已排定的一次上报（节流或退避中）。测试里等待它结束。
    private(set) var pendingTask: Task<Void, Never>?

    public init(sleep: @escaping Sleep = { seconds in
        try? await Task.sleep(nanoseconds: UInt64(max(seconds, 0) * 1_000_000_000))
    }) {
        self.sleep = sleep
    }

    /// 进入会话：换代次（旧会话在途结果作废），清空视口与水位。
    public func configure(
        currentUserID: String,
        initialWatermark: ChatViewportReadWatermark?,
        messages: @escaping @MainActor () -> [ChatMessage],
        report: @escaping Report
    ) {
        generation += 1
        pendingTask?.cancel()
        pendingTask = nil
        isFlushing = false
        failures = 0
        reportCount = 0
        let keepActive = state.isAppActive
        state = ChatViewportReadState()
        state.isAppActive = keepActive
        if let initialWatermark { state.acknowledge(initialWatermark.key) }
        self.currentUserID = currentUserID
        self.messages = messages
        self.report = report
    }

    /// 离开会话：作废排定的上报，不再上报。
    public func reset() {
        generation += 1
        pendingTask?.cancel()
        pendingTask = nil
        isFlushing = false
        report = nil
        let keepActive = state.isAppActive
        state = ChatViewportReadState()
        state.isAppActive = keepActive
    }

    public func rowAppeared(_ id: String) {
        state.rowAppeared(id)
        schedule()
    }

    public func rowDisappeared(_ id: String) {
        state.rowDisappeared(id)
    }

    /// `scenePhase` 变化：非 active 时不上报（已排定的作废）；回到前台按当时视口补报。
    public func setAppActive(_ active: Bool) {
        guard state.isAppActive != active else { return }
        state.isAppActive = active
        active ? schedule() : cancelPending()
    }

    public func setPageVisible(_ visible: Bool) {
        guard state.isPageVisible != visible else { return }
        state.isPageVisible = visible
        visible ? schedule() : cancelPending()
    }

    public func setPositionSettled(_ settled: Bool) {
        guard state.isPositionSettled != settled else { return }
        state.isPositionSettled = settled
        settled ? schedule() : cancelPending()
    }

    /// 视口内的消息变化（本地待发确认、撤回等）后再看一次。
    public func messagesChanged() { schedule() }

    /// enterRoom 完成：设初始水位。`session` 是进入会话时（configure 之后）记下的代次；
    /// 期间已离开会话（reset / 重新 configure、`.task` 被取消）时不再生效，返回 false（独立复核 #10）。
    @discardableResult
    public func watermarkReady(_ watermark: ChatViewportReadWatermark?, session expected: Int) -> Bool {
        guard generation == expected, report != nil else { return false }
        if let watermark { state.acknowledge(watermark.key) }
        return true
    }

    /// 本人他端已读（`message_read` 的 `read_until_at`）：水位之前的不再上报。
    public func acknowledge(_ watermark: ChatViewportReadWatermark) {
        state.acknowledge(watermark.key)
    }

    /// 会话代次（每次 configure / reset 加一）：延迟回调据此丢弃上一次进入会话的结果。
    public var session: Int { generation }

    /// 已确认的已读水位（时间与 ID）；“回到底部”第一次点击据此找第一条未读。
    public var acknowledgedWatermark: (date: Date, id: String)? {
        state.acked.map { ($0.at, $0.id) }
    }

    /// 当前应上报的目标（不发请求）。
    public var currentTarget: ChatMessage? {
        report == nil ? nil : state.target(in: messages(), currentUserID: currentUserID)
    }

    private func cancelPending() {
        pendingTask?.cancel()
        pendingTask = nil
    }

    /// 有真实可见行来源时，以它覆盖行出现 / 消失的记录。
    private func syncVisibleRows() {
        if let visible = visibleRowsProvider?() { state.replaceVisible(visible) }
    }

    private func schedule(after delay: TimeInterval? = nil) {
        guard pendingTask == nil, !isFlushing else { return }
        syncVisibleRows()
        guard currentTarget != nil else { return }
        let expected = generation
        let wait = delay ?? throttle
        pendingTask = Task { @MainActor [weak self, sleep] in
            await sleep(wait)
            guard let self, !Task.isCancelled, self.generation == expected else { return }
            self.pendingTask = nil
            await self.flush(generation: expected)
        }
    }

    /// 按当前视口上报一次（节流到期时调用）。
    private func flush(generation expected: Int) async {
        syncVisibleRows()
        guard let report, let target = currentTarget else { return }
        let key = ChatViewportReadState.key(target)
        state.begin(key)
        isFlushing = true
        let outcome: ChatViewportReadOutcome
        do {
            try await report(target)
            outcome = .reported
        } catch {
            outcome = ChatViewportReadOutcome.classify(error)
            AppLog.warn("read", "viewport report failed msg=\(LogFormat.id(target.id)) outcome=\(outcome)", error: error)
        }
        guard generation == expected else { return }
        isFlushing = false
        state.finish(key, outcome: outcome)
        switch outcome {
        case .reported:
            failures = 0
            reportCount += 1
            onReported?(target)
            schedule()
        case .rejected:
            failures = 0
            schedule()
        case .skipped:
            failures = 0
        case .failed:
            failures += 1
            let delays = retryDelays.isEmpty ? [1] : retryDelays
            schedule(after: delays[min(failures - 1, delays.count - 1)])
        }
    }
}
