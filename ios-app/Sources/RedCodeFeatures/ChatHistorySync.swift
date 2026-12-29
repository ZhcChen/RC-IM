import Foundation
import RedCodeNetworking

/// 已读上报闸门（018 T026）：参数为房间 ID 与将要上报的最新一条他人消息 ID（没有可上报的消息时为 nil）；
/// 返回 false 时共享层不自动上报，也不清零会话列表未读。见 `ChatDetailController.readReportGate`。
public typealias ChatReadReportGate = @MainActor (_ roomID: String, _ latestIncomingMessageID: String?) -> Bool

/// 更早历史分页状态（`ChatDetailController.olderHistoryState`）。
public enum ChatOlderHistoryState: Equatable, Sendable {
    /// 还有更早的，未在加载。
    case more
    case loading
    case failed
    /// 已到最早一条。
    case exhausted
}

/// 一次缺口补拉的结果。
public struct ChatCatchUpOutcome: Equatable, Sendable {
    public var pages = 0
    public var applied = 0
    /// 超过最多页数仍未追平。
    public var overflowed = false
    public var failed = false

    public init(pages: Int = 0, applied: Int = 0, overflowed: Bool = false, failed: Bool = false) {
        self.pages = pages
        self.applied = applied
        self.overflowed = overflowed
        self.failed = failed
    }
}

/// 历史分页与补拉的累计计数（诊断与测试用）。
public struct ChatHistorySyncStats: Equatable, Sendable {
    public var olderPages = 0
    public var catchUpRuns = 0
    public var catchUpPages = 0
    public var catchUpApplied = 0
    public var catchUpOverflows = 0
    /// 离线对账删除的本地多余行数（019 T044）。
    public var reconciledRemovals = 0

    public init() {}
}

/// 历史分页（`before_id`）与缺口补拉（`since_id`）的纯规则（018 T026；口径 Flutter `conversation_controller.dart`：
/// `pageSize = 50`、`maxCatchUpPages = 10`）。
public enum ChatHistorySync {
    public static let pageSize = 50
    public static let maxCatchUpPages = 10

    /// 补拉游标：最新一条已确认（服务端 ID）的消息（`messages` 为时间升序）。
    public static func cursor(in messages: [ChatMessage]) -> ChatMessage? {
        messages.last { !$0.id.hasPrefix("local-") && !$0.id.isEmpty }
    }

    /// 一页补拉结果之后的游标：取本页时间最新的一条（不依赖服务端返回顺序）；空页返回 nil 表示已追平。
    public static func nextCursor(after page: [ChatMessage]) -> ChatMessage? {
        page.max { ($0.timestamp, $0.id) < ($1.timestamp, $1.id) }
    }

    /// 本页之后是否还要继续：满页且游标前进了。
    public static func shouldContinueCatchUp(page: [ChatMessage], previousCursorID: String?, pageSize: Int = pageSize) -> Bool {
        guard page.count >= pageSize, let next = nextCursor(after: page) else { return false }
        return next.id != previousCursorID
    }

    /// 更早一页的 `before_id`：已加载里最早的已确认消息（`messages` 为时间升序）。
    public static func beforeID(in messages: [ChatMessage]) -> String? {
        messages.first { !$0.id.hasPrefix("local-") && !$0.id.isEmpty }?.id
    }

    /// 本页之后是否还有更早的：满页且确实新增了消息（服务端不认识 `before_id` 时会回退成最新一页，新增为 0）。
    public static func hasMoreOlder(pageCount: Int, added: Int, pageSize: Int = pageSize) -> Bool {
        added > 0 && pageCount >= pageSize
    }
}

/// 离线对账（019 T044）：服务端只靠在线 WebSocket 事件下发撤回、为对方删除、他端仅自己删除、删除聊天，
/// 离线设备上线后要以服务端返回的最新窗口为准，删掉窗口时间范围内本地多余的行，并按会话的可见起点截断。
///
/// - 只删已确认的服务端消息：本地待发 / 失败（`local-` 前缀或发送中、失败状态）一律保留；
/// - 窗口：服务端这页最早一条到最新一条；不满页说明已到最早，下界放开；
/// - 服务端这页为空时不对账（保守：避免异常空响应清掉本地历史；整段删除由 `/chats` 的可见起点截断处理）；
/// - 比窗口最新一条更新的本地消息保留（可能是请求在途时经 WebSocket 到达的新消息）；
/// - 开通权益保留原文的行，服务端以 `is_deleted` 行返回，本就在返回里，不会被误删。
public enum ChatHistoryReconciler {
    /// 本地消息里应删除的 ID（服务端最新窗口里不存在、且落在窗口时间范围内）。
    public static func staleIDs(
        local: [ChatMessage],
        remote: [ChatMessage],
        pageLimit: Int
    ) -> Set<String> {
        guard let upper = remote.map(\.timestamp).max() else { return [] }
        let remoteIDs = Set(remote.map(\.id))
        let lower: Date? = remote.count >= pageLimit ? remote.map(\.timestamp).min() : nil
        var stale = Set<String>()
        for message in local where isReconcilable(message) && !remoteIDs.contains(message.id) {
            if let lower, message.timestamp < lower { continue }
            if message.timestamp > upper { continue }
            stale.insert(message.id)
        }
        return stale
    }

    /// 可参与对账的本地行：已确认的服务端消息。
    public static func isReconcilable(_ message: ChatMessage) -> Bool {
        !message.id.isEmpty && !message.id.hasPrefix("local-")
            && message.status != .sending && message.status != .failed
    }

    /// 按会话可见起点截断：`history_cleared_at`（本人清空 / 删除聊天）与 `chat_deleted_at`（删除聊天）中较晚者
    /// 及之前的已确认消息删除。`chat_deleted_at` 晚于本地最新一条时即整段清空（会话以空历史重新出现）。
    public static func cutoff(historyClearedAt: Date?, chatDeletedAt: Date?) -> Date? {
        switch (historyClearedAt, chatDeletedAt) {
        case let (cleared?, deleted?): return max(cleared, deleted)
        case let (cleared?, nil): return cleared
        case let (nil, deleted?): return deleted
        case (nil, nil): return nil
        }
    }

    public static func truncated(_ messages: [ChatMessage], historyClearedAt: Date?, chatDeletedAt: Date?) -> [ChatMessage] {
        guard let cutoff = cutoff(historyClearedAt: historyClearedAt, chatDeletedAt: chatDeletedAt) else { return messages }
        return messages.filter { !isReconcilable($0) || $0.timestamp > cutoff }
    }
}
