import Combine
import Foundation

/// “正在输入”（011 D14）：本人输入上报与对方输入显示的模型层，口径对齐桌面 CUI 与 Android。
///
/// 服务端协议（`api/src/websocket/mod.rs`）：客户端发 `typing {room_id, is_typing}`，要求已订阅该房间；
/// 同一连接、同一房间、同一状态 1200ms 内重复帧被丢弃，状态翻转（true/false）立即放行。
/// 服务端向房间广播 `typing_update {room_id, user_id, is_typing, expires_in_ms}`（`true` 时 `expires_in_ms = 6000`），
/// 不按隐私开关过滤；输入状态只本机直投，不排队、不补拉。
public struct ChatTypingPolicy: Equatable, Sendable {
    /// 持续输入时 `is_typing=true` 的最小重发间隔（服务端 6 秒过期，3 秒重发保活）。
    public var throttle: TimeInterval
    /// 最后一次输入后多久自动发 `false`。
    public var idle: TimeInterval

    public init(throttle: TimeInterval = 3, idle: TimeInterval = 5) {
        self.throttle = throttle
        self.idle = idle
    }

    public static let standard = ChatTypingPolicy()
}

/// 本人输入上报：节流的 `true`、空闲 / 发送 / 清空 / 离开会话时的 `false`，隐私开关关闭则一律不发。
@MainActor
public final class ChatTypingOutput {
    public typealias Sender = @Sendable (_ roomID: String, _ isTyping: Bool) async -> Void

    private let policy: ChatTypingPolicy
    private let now: () -> Date
    private let isEnabled: @MainActor () -> Bool
    private let send: Sender

    /// 已向服务端宣告“正在输入”的会话（最多一个）。
    public private(set) var activeRoomID: String?
    private var lastSentAt: Date?
    private var idleTask: Task<Void, Never>?
    /// 上行串行：保证 `true`、`false` 按产生顺序发出。
    private var sendTail: Task<Void, Never>?

    public init(
        policy: ChatTypingPolicy = .standard,
        now: @escaping () -> Date = Date.init,
        isEnabled: @escaping @MainActor () -> Bool,
        send: @escaping Sender
    ) {
        self.policy = policy
        self.now = now
        self.isEnabled = isEnabled
        self.send = send
    }

    deinit {
        idleTask?.cancel()
    }

    /// 输入框文本变化：非空视为正在输入（节流重发），空白视为清空。
    public func textChanged(roomID: String, text: String) {
        let room = roomID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !room.isEmpty else { return }
        // 隐私开关关闭（含输入中途关闭）：不发 true；已宣告过则补发 false。
        guard isEnabled() else {
            stop()
            return
        }
        guard !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
            if activeRoomID == room { stop() }
            return
        }
        if let active = activeRoomID, active != room { stop() }
        let current = now()
        if activeRoomID == nil || lastSentAt.map({ current.timeIntervalSince($0) >= policy.throttle }) ?? true {
            activeRoomID = room
            lastSentAt = current
            enqueue(roomID: room, isTyping: true)
        }
        scheduleIdleStop()
    }

    /// 发送、离开会话、退出登录、切后台：立即收尾（未宣告过则什么都不发）。
    public func stop() {
        idleTask?.cancel()
        idleTask = nil
        guard let room = activeRoomID else { return }
        activeRoomID = nil
        lastSentAt = nil
        enqueue(roomID: room, isTyping: false)
    }

    /// 只在指定会话仍是活动会话时收尾（会话页离开时用，避免误停另一个会话）。
    public func stop(roomID: String) {
        let room = roomID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard activeRoomID == room else { return }
        stop()
    }

    private func scheduleIdleStop() {
        idleTask?.cancel()
        let idle = policy.idle
        idleTask = Task { [weak self] in
            try? await Task.sleep(nanoseconds: UInt64(idle * 1_000_000_000))
            guard !Task.isCancelled else { return }
            self?.idleTask = nil
            self?.stop()
        }
    }

    private func enqueue(roomID: String, isTyping: Bool) {
        let previous = sendTail
        let send = self.send
        sendTail = Task {
            await previous?.value
            await send(roomID, isTyping)
        }
    }

    /// 测试用：等待已入队的上行全部发出。
    func drainForTests() async {
        await sendTail?.value
    }
}

/// 对方输入状态：按会话记录“谁在输入 + 过期时间”，到期自动消失；不显示本人。
@MainActor
public final class ChatTypingTracker: ObservableObject {
    /// 服务端未给 `expires_in_ms` 时的兜底（服务端 `true` 固定 6000）。
    public static let defaultTTL: TimeInterval = 6
    /// 过期时间上限，防异常值让“正在输入”挂住。
    public static let maxTTL: TimeInterval = 15

    @Published public private(set) var typers: [String: [Entry]] = [:]
    public var currentUserID: String = ""

    public struct Entry: Equatable, Sendable {
        public let userID: String
        public let expiresAt: Date
    }

    private let now: () -> Date
    private var pruneTask: Task<Void, Never>?

    public init(now: @escaping () -> Date = Date.init) {
        self.now = now
    }

    deinit {
        pruneTask?.cancel()
    }

    /// 处理 `typing_update`：`false` 立即移除，`true` 记录 / 续期。
    public func apply(roomID: String, userID: String, isTyping: Bool, expiresInMs: Int?) {
        let room = roomID.trimmingCharacters(in: .whitespacesAndNewlines)
        let user = userID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !room.isEmpty, !user.isEmpty, user != currentUserID else { return }
        var entries = typers[room] ?? []
        entries.removeAll { $0.userID == user }
        if isTyping {
            var ttl = Double(expiresInMs ?? 0) / 1000
            if ttl <= 0 { ttl = Self.defaultTTL }
            ttl = min(ttl, Self.maxTTL)
            entries.append(Entry(userID: user, expiresAt: now().addingTimeInterval(ttl)))
        }
        typers[room] = entries.isEmpty ? nil : entries
        schedulePrune()
    }

    /// 当前仍有效的输入者（按开始输入的先后）。
    public func typingUserIDs(roomID: String) -> [String] {
        let current = now()
        return (typers[roomID] ?? []).filter { $0.expiresAt > current }.map(\.userID)
    }

    /// 清掉已过期条目。
    public func prune() {
        let current = now()
        var next: [String: [Entry]] = [:]
        for (room, entries) in typers {
            let alive = entries.filter { $0.expiresAt > current }
            if !alive.isEmpty { next[room] = alive }
        }
        if next != typers { typers = next }
        schedulePrune()
    }

    /// 断线重连、退出登录：输入状态不补拉，旧状态一律作废。
    public func clear() {
        pruneTask?.cancel()
        pruneTask = nil
        if !typers.isEmpty { typers = [:] }
    }

    private func schedulePrune() {
        pruneTask?.cancel()
        pruneTask = nil
        guard let earliest = typers.values.flatMap({ $0 }).map(\.expiresAt).min() else { return }
        let delay = max(earliest.timeIntervalSince(now()), 0) + 0.05
        pruneTask = Task { [weak self] in
            try? await Task.sleep(nanoseconds: UInt64(delay * 1_000_000_000))
            guard !Task.isCancelled else { return }
            self?.prune()
        }
    }
}

/// 副标题文案：私聊“正在输入…”，群聊“<名字> 正在输入…”（设计稿 `M.typing`）。
public enum ChatTypingText {
    /// - Parameters:
    ///   - userIDs: 正在输入的用户。
    ///   - isGroup: 群聊显示名字。
    ///   - nameFor: 群成员显示名；解析不到的成员忽略，全部解析不到时退回无名文案。
    public static func subtitle(userIDs: [String], isGroup: Bool, nameFor: (String) -> String?) -> String? {
        guard !userIDs.isEmpty else { return nil }
        guard isGroup else { return RedCodeL10n.string("v4_chat_typing") }
        let names = userIDs.compactMap { nameFor($0) }.filter { !$0.isEmpty }
        guard !names.isEmpty else { return RedCodeL10n.string("v4_chat_typing") }
        let shown = names.prefix(2).joined(separator: ", ") + (names.count > 2 ? " +\(names.count - 2)" : "")
        return RedCodeL10n.format("v4_chat_typing_named", shown)
    }
}
