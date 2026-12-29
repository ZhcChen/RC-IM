import Foundation
import RedCodeNetworking

/// 024 FR-007：打开会话时的落点选择——有最早一条未读 @ 就落到它，失败回落到 015 的“第一条未读”。
public enum ChatMentionLanding {
    /// 要落到的未读 @ 消息 ID；没有、不是群聊、未读或未读 @ 为 0，或本次已指定定位目标（搜索 / 收藏跳转）时为 nil。
    public static func initialTarget(
        firstUnreadMentionMessageID: String?,
        roomType: ChatType,
        focusMessageID: String?,
        unreadCount: Int = 1,
        unreadMentionCount: Int = 1
    ) -> String? {
        guard roomType == .group, focusMessageID == nil, unreadCount > 0, unreadMentionCount > 0 else { return nil }
        let id = firstUnreadMentionMessageID?.trimmingCharacters(in: .whitespacesAndNewlines)
        return (id?.isEmpty ?? true) ? nil : id
    }

    /// 跳转到未读 @ 的结果是否需要回落到“第一条未读”落点：目标已删除 / 不可见 / 加载失败时回落。
    public static func shouldFallbackToUnread(after outcome: ChatJumpOutcome) -> Bool {
        switch outcome {
        case .scrolled, .loadedContext: return false
        case .unavailable, .failed: return true
        }
    }

    /// 打开会话时跳到未读 @：加载失败（网络抖动、请求超时等瞬时错误）不等于目标不可用，先重试再回落；
    /// 目标已删除 / 不可见（`.unavailable`）重试没有意义，直接返回让调用方回落。
    /// 最多尝试 `maxAttempts` 次，每次失败后等 `retryDelay`；任务被取消时立即停止。
    @MainActor
    public static func jumpWithRetry(
        maxAttempts: Int = 3,
        retryDelay: TimeInterval = 0.4,
        sleep: (TimeInterval) async -> Void = { try? await Task.sleep(nanoseconds: UInt64($0 * 1_000_000_000)) },
        jump: () async -> ChatJumpOutcome
    ) async -> ChatJumpOutcome {
        var outcome = await jump()
        var attempt = 1
        while outcome == .failed, attempt < max(maxAttempts, 1), !Task.isCancelled {
            await sleep(retryDelay)
            if Task.isCancelled { break }
            outcome = await jump()
            attempt += 1
        }
        return outcome
    }
}

/// 024 FR-008：会话内“@”快捷按钮的逐条跳转——按时间顺序跳过未读 @。
public enum ChatMentionNavigator {
    /// 已加载消息里仍未读的 @ 我的消息 ID（按时间 / ID 升序）：晚于已读水位、他人发的、未删除、非系统。
    /// 没有水位（旧服务端 / 尚未确认）时已加载的 @ 都算未读。
    public static func unreadMentionIDs(
        in messages: [ChatMessage],
        currentUserID: String,
        readUntil: Date?,
        readUntilID: String?
    ) -> [String] {
        messages
            .filter { message in
                guard message.mentions(userID: currentUserID), !message.id.hasPrefix("local-") else { return false }
                guard let readUntil else { return true }
                return ChatMessageOrderKey(at: message.timestamp, id: message.id)
                    > ChatMessageOrderKey(at: readUntil, id: readUntilID ?? "~")
            }
            .sorted {
                ChatMessageOrderKey(at: $0.timestamp, id: $0.id) < ChatMessageOrderKey(at: $1.timestamp, id: $1.id)
            }
            .map(\.id)
    }

    /// 点“@”按钮后要跳到哪一条。
    /// - `unreadIDs`：已加载消息里仍未读的 @（升序）；`totalUnread`：会话当前未读 @ 数；
    /// - 还有没加载进来的未读 @（总数大于已加载数）时，它们比已加载的更早：先去服务端给的最早一条；
    /// - 否则从上次跳到的那一条往后逐条走，走到头回到最早一条；上次跳到的已读掉了就从最早一条重新开始。
    public static func nextTarget(
        unreadIDs: [String],
        totalUnread: Int,
        lastJumpedID: String?,
        serverFirstID: String?
    ) -> String? {
        if let serverFirstID, !unreadIDs.contains(serverFirstID), totalUnread > unreadIDs.count,
           lastJumpedID != serverFirstID {
            return serverFirstID
        }
        guard !unreadIDs.isEmpty else { return serverFirstID }
        if let lastJumpedID, let index = unreadIDs.firstIndex(of: lastJumpedID) {
            return unreadIDs[(index + 1) % unreadIDs.count]
        }
        return unreadIDs[0]
    }
}
