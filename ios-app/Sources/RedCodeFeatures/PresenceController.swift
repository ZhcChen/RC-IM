import Foundation
import RedCodeNetworking

/// 轮询间隔的等待器；测试注入手动推进的实现，避免真实计时。
public protocol PresenceTicker: Sendable {
    func sleep(seconds: TimeInterval) async throws
}

public struct SystemPresenceTicker: PresenceTicker {
    public init() {}

    public func sleep(seconds: TimeInterval) async throws {
        try await Task.sleep(nanoseconds: UInt64(max(0, seconds) * 1_000_000_000))
    }
}

/// 列表类页面的可见来源（会话列表 / 联系人），任一可见即按 60 秒批量轮询。
public enum PresenceListSource: String, Hashable, Sendable {
    case chats
    case contacts
}

/// 在线状态缓存与轮询（全应用唯一实例）。
///
/// - 私聊页：进入立即查询对方，之后每 30 秒一次，离开停止。
/// - 会话列表 / 联系人可见时：批量查询私聊对象与好友（去重、每批 ≤200），每 60 秒一次。
/// - App 进入后台全部暂停，回前台按当前可见状态恢复；接口 404（旧服务端）后本进程内停用。
/// - 结果里缺失的 id 视为无权查看，从缓存移除（不显示）。
@MainActor
public final class PresenceController: ObservableObject {
    public static let chatPollInterval: TimeInterval = 30
    public static let listPollInterval: TimeInterval = 60

    @Published public private(set) var entries: [String: UserPresence] = [:]
    /// 每轮查询完成时更新，驱动副标题里的相对时间重新计算。
    @Published public private(set) var lastRefreshAt: Date?
    public private(set) var isSupported = true

    /// 会话列表与联系人里需要批量查询的用户 id（由应用层注入，每轮取最新值）。
    public var listTargets: @MainActor () -> [String]

    private let api: any PresenceAPIService
    private let tokenProvider: @MainActor () -> String?
    private let ticker: any PresenceTicker
    private let clock: @MainActor () -> Date

    private var isAppForeground = true
    private var activeChatPeerID: String?
    private var visibleListSources: Set<PresenceListSource> = []
    private var chatTask: Task<Void, Never>?
    private var chatTaskPeerID: String?
    private var listTask: Task<Void, Never>?
    private var inFlightIDs: Set<String> = []
    /// 本次登录内至少查询过一次的 id；列表新增对象时只补查这些之外的。
    private var queriedIDs: Set<String> = []

    public init(
        api: any PresenceAPIService,
        tokenProvider: @escaping @MainActor () -> String?,
        listTargets: @escaping @MainActor () -> [String] = { [] },
        ticker: any PresenceTicker = SystemPresenceTicker(),
        clock: @escaping @MainActor () -> Date = { Date() }
    ) {
        self.api = api
        self.tokenProvider = tokenProvider
        self.listTargets = listTargets
        self.ticker = ticker
        self.clock = clock
    }

    deinit {
        chatTask?.cancel()
        listTask?.cancel()
    }

    public func presence(for userID: String?) -> UserPresence? {
        guard let userID = userID?.trimmingCharacters(in: .whitespacesAndNewlines), !userID.isEmpty else {
            return nil
        }
        return entries[userID]
    }

    public func isOnline(_ userID: String?) -> Bool {
        presence(for: userID)?.online == true
    }

    public var isChatPolling: Bool { chatTask != nil }
    public var isListPolling: Bool { listTask != nil }

    // MARK: 生命周期输入

    public func enterChat(peerID: String?) {
        let peerID = peerID?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        activeChatPeerID = peerID.isEmpty ? nil : peerID
        reconcile()
    }

    /// 只在离开的正是当前私聊时停止，避免新页面先出现、旧页面后消失时误停。
    public func leaveChat(peerID: String?) {
        let peerID = peerID?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        guard activeChatPeerID == peerID else {
            return
        }
        activeChatPeerID = nil
        reconcile()
    }

    public func setListVisible(_ source: PresenceListSource, visible: Bool) {
        if visible {
            visibleListSources.insert(source)
        } else {
            visibleListSources.remove(source)
        }
        reconcile()
    }

    public func setAppForeground(_ foreground: Bool) {
        guard isAppForeground != foreground else {
            return
        }
        isAppForeground = foreground
        reconcile()
    }

    /// 会话列表 / 联系人数据变化时调用：列表可见时立即补查新出现的对象，不必等下一轮 60 秒。
    public func listTargetsDidChange() async {
        guard isSupported, isAppForeground, !visibleListSources.isEmpty else {
            return
        }
        let fresh = listTargets().filter { !queriedIDs.contains($0) }
        guard !fresh.isEmpty else {
            return
        }
        await refresh(userIDs: fresh)
    }

    /// 退出登录：停止轮询并清空缓存（支持状态保留，旧服务端不会因换号恢复）。
    public func reset() {
        activeChatPeerID = nil
        visibleListSources.removeAll()
        cancelChatTask()
        cancelListTask()
        inFlightIDs.removeAll()
        queriedIDs.removeAll()
        entries = [:]
        lastRefreshAt = nil
    }

    // MARK: 查询

    /// 查询一组用户：去重、跳过正在请求中的 id，按 200 一批顺序请求并合并进缓存。
    public func refresh(userIDs: [String]) async {
        guard isSupported, let token = tokenProvider(), !token.isEmpty else {
            return
        }
        var seen = Set<String>()
        let ids = userIDs
            .map { $0.trimmingCharacters(in: .whitespacesAndNewlines) }
            .filter { !$0.isEmpty && !inFlightIDs.contains($0) && seen.insert($0).inserted }
        guard !ids.isEmpty else {
            return
        }
        inFlightIDs.formUnion(ids)
        queriedIDs.formUnion(ids)
        defer { inFlightIDs.subtract(ids) }

        let batchSize = PresenceAPIEndpoint.maxUserIDsPerRequest
        for start in stride(from: 0, to: ids.count, by: batchSize) {
            let batch = Array(ids[start..<min(start + batchSize, ids.count)])
            do {
                let result = try await api.fetchPresence(userIDs: batch, token: token)
                apply(result, queried: batch)
            } catch let failure as NetworkFailure where failure.statusCode == 404 {
                disable()
                return
            } catch {
                // 网络失败等保留上次结果，下一轮再试。
                if Task.isCancelled { return }
            }
        }
        lastRefreshAt = clock()
    }

    // MARK: 内部

    private func apply(_ result: [UserPresence], queried: [String]) {
        var next = entries
        let byID = Dictionary(result.map { ($0.userID, $0) }, uniquingKeysWith: { _, latest in latest })
        for id in queried {
            if let presence = byID[id] {
                next[id] = presence
            } else {
                next.removeValue(forKey: id)
            }
        }
        if next != entries {
            entries = next
        }
    }

    private func disable() {
        isSupported = false
        cancelChatTask()
        cancelListTask()
        entries = [:]
    }

    private func reconcile() {
        let canPoll = isSupported && isAppForeground

        if canPoll, let peerID = activeChatPeerID {
            if chatTask == nil || chatTaskPeerID != peerID {
                cancelChatTask()
                chatTaskPeerID = peerID
                chatTask = makeLoop(interval: Self.chatPollInterval) { [peerID] in [peerID] }
            }
        } else {
            cancelChatTask()
        }

        if canPoll, !visibleListSources.isEmpty {
            if listTask == nil {
                listTask = makeLoop(interval: Self.listPollInterval) { [weak self] in
                    self?.listTargets() ?? []
                }
            }
        } else {
            cancelListTask()
        }
    }

    private func makeLoop(
        interval: TimeInterval,
        targets: @escaping @MainActor () -> [String]
    ) -> Task<Void, Never> {
        let ticker = self.ticker
        return Task { [weak self] in
            while !Task.isCancelled {
                guard let self else { return }
                await self.refresh(userIDs: targets())
                do {
                    try await ticker.sleep(seconds: interval)
                } catch {
                    return
                }
            }
        }
    }

    private func cancelChatTask() {
        chatTask?.cancel()
        chatTask = nil
        chatTaskPeerID = nil
    }

    private func cancelListTask() {
        listTask?.cancel()
        listTask = nil
    }
}

/// 私聊副标题文案（本地时区）：在线 / 刚刚 / X 分钟前 / X 小时前（今天）/ 昨天 HH:mm / MM-dd（跨年带年份）/ 很久以前（无时间）；
/// 服务端未返回该用户（无权查看）时为 nil。
public enum PresenceText {
    public static func subtitle(
        for presence: UserPresence?,
        now: Date,
        calendar: Calendar = .current,
        language: AppLanguage? = nil
    ) -> String? {
        guard let presence else {
            return nil
        }
        if presence.online {
            return RedCodeL10n.string("presence_online", language: language)
        }
        guard let lastSeen = presence.lastSeenAt else {
            // 对方隐藏了最后在线时间（011 FR-024）：服务端给模糊档位，按档位显示“最近 / 一周内 / 一个月内 / 很久以前”。
            if let key = bucketKey(presence.lastSeenBucket) {
                return RedCodeL10n.string(key, language: language)
            }
            // 服务端返回了该用户（有权查看）但离线且无最后在线时间：显示“很久以前在线”，不再隐藏整行。
            return RedCodeL10n.string("presence_last_seen_long_ago", language: language)
        }
        let elapsed = now.timeIntervalSince(lastSeen)
        if elapsed < 60 {
            return RedCodeL10n.string("presence_last_seen_just_now", language: language)
        }
        if elapsed < 3600 {
            return RedCodeL10n.format("presence_last_seen_minutes", Int(elapsed / 60), language: language)
        }
        if calendar.isDate(lastSeen, inSameDayAs: now) {
            return RedCodeL10n.format("presence_last_seen_hours", Int(elapsed / 3600), language: language)
        }
        if let yesterday = calendar.date(byAdding: .day, value: -1, to: now),
           calendar.isDate(lastSeen, inSameDayAs: yesterday) {
            return RedCodeL10n.format(
                "presence_last_seen_yesterday",
                format(lastSeen, pattern: "HH:mm", calendar: calendar),
                language: language
            )
        }
        let sameYear = calendar.component(.year, from: lastSeen) == calendar.component(.year, from: now)
        return RedCodeL10n.format(
            "presence_last_seen_date",
            format(lastSeen, pattern: sameYear ? "MM-dd" : "yyyy-MM-dd", calendar: calendar),
            language: language
        )
    }

    /// 模糊档位 → 文案 key；不认识的档位（以后服务端新增）按“很久以前”处理由调用方兜底。
    static func bucketKey(_ bucket: String?) -> String? {
        switch bucket {
        case "recently": "presence_last_seen_recently"
        case "within_week": "presence_last_seen_within_week"
        case "within_month": "presence_last_seen_within_month"
        case "long_ago": "presence_last_seen_long_ago"
        default: nil
        }
    }

    private static func format(_ date: Date, pattern: String, calendar: Calendar) -> String {
        let formatter = DateFormatter()
        formatter.calendar = calendar
        formatter.timeZone = calendar.timeZone
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.dateFormat = pattern
        return formatter.string(from: date)
    }
}
