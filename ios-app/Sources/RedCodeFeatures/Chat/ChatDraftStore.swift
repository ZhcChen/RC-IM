import Combine
import Foundation
import SwiftUI

/// 会话输入草稿（011 T052，iOS 原来只在聊天页 `@State`，离开会话即丢）：按账号 + 会话隔离，存本机 `UserDefaults`。
///
/// 口径同 macOS `MacChatDraftStore` 与 Flutter `chat_draft_store.dart`：空白草稿等同清除；会话列表据此显示“[草稿]”前缀。
/// 聊天页打开时恢复、输入变化时写入、发送后（输入框清空）自动清除；切换账号时 `activate(userID:)` 只读该账号的草稿；
/// 退出登录（手动或被动：刷新被拒、设备被移除、封禁、删号）时 `clearActiveAccount()` 删除该账号全部草稿（“退出即清”）。
///
/// 性能（审查发现 5）：每输入一字只更新内存并经 `roomChanges` 通知**这一个会话**（列表行按会话订阅，不整表重算）；
/// 写入 `UserDefaults` 防抖（默认 0.3 秒），离开聊天页、进入后台、切换账号时 `flush()` 立即落盘。
@MainActor
public final class ChatDraftStore: ObservableObject {
    public static let keyPrefix = "redcode.ios.chat.draft.v1."

    /// 当前账号的草稿（roomID → 正文）。不再 `@Published`：变化经 `roomChanges` 按会话通知。
    public private(set) var drafts: [String: String] = [:]
    public private(set) var userID: String?
    /// 草稿变化的会话 ID；nil 表示全部（切换账号 / 清空账号）。
    public let roomChanges = PassthroughSubject<String?, Never>()

    private let defaults: UserDefaults
    private let persistDelay: TimeInterval
    /// 待写入的键（完整 `UserDefaults` 键 → 正文）。
    private var pendingWrites: [String: String] = [:]
    private var flushTask: Task<Void, Never>?

    public init(defaults: UserDefaults = .standard, persistDelay: TimeInterval = 0.3) {
        self.defaults = defaults
        self.persistDelay = persistDelay
    }

    /// 切换到某账号（nil 表示已退出）：只加载该账号的草稿。
    public func activate(userID: String?) {
        let normalized = userID.flatMap { $0.isEmpty ? nil : $0 }
        guard normalized != self.userID else { return }
        flush()
        self.userID = normalized
        defer { roomChanges.send(nil) }
        guard let normalized else {
            drafts = [:]
            return
        }
        let prefix = Self.accountPrefix(normalized)
        var loaded: [String: String] = [:]
        for (key, value) in defaults.dictionaryRepresentation() where key.hasPrefix(prefix) {
            guard let text = value as? String else { continue }
            loaded[String(key.dropFirst(prefix.count))] = text
        }
        drafts = loaded
    }

    public func draft(for roomID: String) -> String? {
        drafts[roomID]
    }

    /// 写入草稿；空白等同清除。没有激活账号时忽略。内存立即更新，落盘防抖。
    public func setDraft(_ text: String, roomID: String) {
        guard let userID, !roomID.isEmpty else { return }
        if text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            clear(roomID: roomID)
            return
        }
        guard drafts[roomID] != text else { return }
        drafts[roomID] = text
        roomChanges.send(roomID)
        pendingWrites[Self.key(userID: userID, roomID: roomID)] = text
        schedulePersist()
    }

    public func clear(roomID: String) {
        guard let userID else { return }
        let key = Self.key(userID: userID, roomID: roomID)
        pendingWrites[key] = nil
        if drafts[roomID] != nil {
            drafts[roomID] = nil
            roomChanges.send(roomID)
        }
        defaults.removeObject(forKey: key)
    }

    /// 立即写入防抖中的草稿（离开聊天页、进入后台、切换账号时调用）。
    public func flush() {
        flushTask?.cancel()
        flushTask = nil
        guard !pendingWrites.isEmpty else { return }
        for (key, text) in pendingWrites { defaults.set(text, forKey: key) }
        pendingWrites = [:]
    }

    /// 删除某账号的全部草稿（含防抖中未落盘的），并回到未激活状态。
    public func clearAccount(userID: String) {
        let prefix = Self.accountPrefix(userID)
        pendingWrites = pendingWrites.filter { !$0.key.hasPrefix(prefix) }
        for key in defaults.dictionaryRepresentation().keys where key.hasPrefix(prefix) {
            defaults.removeObject(forKey: key)
        }
        if self.userID == userID {
            drafts = [:]
            self.userID = nil
            roomChanges.send(nil)
        }
    }

    /// 退出登录（手动或被动）：删除当前激活账号的全部草稿（审查发现 4，“退出即清”）。
    public func clearActiveAccount() {
        guard let userID else { return }
        clearAccount(userID: userID)
    }

    private func schedulePersist() {
        guard persistDelay > 0 else {
            flush()
            return
        }
        guard flushTask == nil else { return }
        let nanos = UInt64(persistDelay * 1_000_000_000)
        flushTask = Task { @MainActor [weak self] in
            try? await Task.sleep(nanoseconds: nanos)
            guard !Task.isCancelled, let self else { return }
            self.flushTask = nil
            self.flush()
        }
    }

    /// 会话列表预览：多行折成一行；空白返回 nil。
    public static func preview(_ draft: String?) -> String? {
        guard let draft else { return nil }
        let folded = draft
            .components(separatedBy: .newlines)
            .map { $0.trimmingCharacters(in: .whitespaces) }
            .filter { !$0.isEmpty }
            .joined(separator: " ")
        return folded.isEmpty ? nil : folded
    }

    static func accountPrefix(_ userID: String) -> String {
        "\(keyPrefix)\(userID)."
    }

    static func key(userID: String, roomID: String) -> String {
        accountPrefix(userID) + roomID
    }
}

private struct ChatDraftStoreKey: EnvironmentKey {
    static let defaultValue: ChatDraftStore? = nil
}

public extension EnvironmentValues {
    /// 会话草稿（App 组合根注入；未注入时为 nil，草稿只在页面内）。
    var chatDraftStore: ChatDraftStore? {
        get { self[ChatDraftStoreKey.self] }
        set { self[ChatDraftStoreKey.self] = newValue }
    }
}

/// 按会话订阅草稿的列表行包装（审查发现 5）：只有本会话的草稿变化才重算该行，输入时不整表重算。
struct ChatDraftRowObserver<Content: View>: View {
    let store: ChatDraftStore
    let roomID: String
    let content: (String?) -> Content
    @State private var draft: String?
    @State private var loaded = false

    var body: some View {
        content(loaded ? draft : store.draft(for: roomID))
            .onAppear {
                draft = store.draft(for: roomID)
                loaded = true
            }
            .onReceive(store.roomChanges.filter { [roomID] in $0 == nil || $0 == roomID }) { _ in
                let next = store.draft(for: roomID)
                if next != draft { draft = next }
                loaded = true
            }
    }
}
