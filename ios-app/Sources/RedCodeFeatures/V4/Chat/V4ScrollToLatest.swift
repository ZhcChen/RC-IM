import Foundation
import RedCodeNetworking

/// “回到底部”按钮的状态（设计稿 `ui-v4/mobile/chat.js` `.scroll-down`：上翻离开底部即出现，带新消息计数；011 T046）。
///
/// 时间线底部放一个哨兵行，出现 / 消失即“在底部 / 离开底部”；消息变化时决定是否自动滚到最新：
/// - 在底部、本人刚发出、首次加载：滚到最新；
/// - 离开底部时收到别人的新消息：不打断阅读，只累加计数；回到底部（滚动或点按钮）清零。
struct V4ScrollToLatest: Equatable {
    /// 哨兵行是否可见。初始按在底部（首屏会滚到最新）。
    private(set) var isAtBottom = true
    /// 离开底部后收到的新消息数（不含本人发出的）。
    private(set) var unseenCount = 0
    /// 上次看到的消息 ID 与其中最新一条的时间（判断哪些是新到的）。
    private var knownIDs: Set<String>?
    private var latestTimestamp: Date?

    /// 哨兵行出现：回到底部，计数清零。
    mutating func bottomAppeared() {
        isAtBottom = true
        unseenCount = 0
    }

    /// 哨兵行消失：离开底部。
    mutating func bottomDisappeared() {
        isAtBottom = false
    }

    /// 点按钮回到最新：计数清零（随后的滚动会让哨兵行出现）。
    mutating func jumpedToLatest() {
        unseenCount = 0
    }

    /// 时间线出现时记下当前消息（`onChange` 不对初始值触发；不记的话第一条新消息会被当成首屏而强制滚到底）。
    /// 从跳转上下文回到最新时也调用：先记下最新页，避免把整页当成新消息计数后再清零（角标闪一下，审查 L2）。
    mutating func timelineAppeared(_ messages: [ChatMessage], currentUserID: String = "") {
        remember(messages, currentUserID: currentUserID)
    }

    /// 消息列表变化后调用；返回是否应自动滚到最新。
    /// 新消息按“之前没见过、且不早于上次最新一条”判断：同一秒到达的消息排序可能插在末条之前，不能只看末尾追加。
    mutating func messagesChanged(_ messages: [ChatMessage], currentUserID: String) -> Bool {
        guard let known = knownIDs, !known.isEmpty else {
            remember(messages, currentUserID: currentUserID)
            return true
        }
        let floor = latestTimestamp ?? .distantPast
        let arrived = messages.filter { !known.contains($0.id) && $0.timestamp >= floor }
        let latestChanged = messages.last.map { !known.contains($0.id) } ?? false
        remember(messages, currentUserID: currentUserID)
        guard !arrived.isEmpty else {
            // 删除 / 撤回 / 状态变化：在底部且末条变了时跟随，否则保持位置。
            return latestChanged && isAtBottom
        }
        if !currentUserID.isEmpty, arrived.contains(where: { $0.senderID == currentUserID }) {
            // 本人刚发出：总是回到最新（同 Telegram）。
            unseenCount = 0
            return true
        }
        if isAtBottom { return true }
        unseenCount += arrived.count
        return false
    }

    /// 时间下限只取别人发来的、服务端确认过的消息：本人乐观发送的消息用本机时间，设备时钟比服务端快时
    /// 会把下限抬高，之后别人发来的消息都被漏计（审查 L1）。
    private mutating func remember(_ messages: [ChatMessage], currentUserID: String = "") {
        knownIDs = Set(messages.map(\.id))
        latestTimestamp = messages
            .filter { message in
                let isOwn = !currentUserID.isEmpty && message.senderID == currentUserID
                return !isOwn && message.status != .sending && message.status != .failed
            }
            .map(\.timestamp)
            .max()
    }
}
