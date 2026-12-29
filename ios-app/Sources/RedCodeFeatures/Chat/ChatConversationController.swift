import Foundation
import Combine
import RedCodeNetworking

// 批次 P1：聊天信息页的会话级操作（对照 Android `ChatConversationDetailScreen` + `ChatDetailViewModel.clearHistory`）。
// 置顶 / 免打扰直接走 `ChatListController`（与会话列表共用同一份状态），这里只负责“清空聊天记录”。

/// 清空聊天记录的可用性规则（对照 Android `resolveClearHistoryPermission`）：
/// 服务端必须持久化消息（relay-only 不支持）；私聊双方都可清空，群聊仅群主；收藏夹不可用。
public enum ChatClearHistoryPolicy {
    public static func isAllowed(
        roomType: ChatType,
        runtime: MessageRuntimeSettings?,
        currentUserID: String,
        ownerID: String?
    ) -> Bool {
        guard let runtime, runtime.serverStorageMode == "persist" else { return false }
        switch roomType {
        case .privateChat:
            return true
        case .group:
            guard !currentUserID.isEmpty, let ownerID else { return false }
            return ownerID == currentUserID
        case .favorite, .unknown:
            return false
        }
    }
}

@MainActor
public final class ChatConversationController: ObservableObject {
    @Published public private(set) var canClearHistory = false
    @Published public private(set) var isClearing = false
    @Published public private(set) var errorMessage: String?
    /// 清空成功后置为 true，页面据此给出提示并可返回。
    @Published public private(set) var didClearHistory = false

    private let roomID: String
    private let roomType: ChatType
    private let currentUserID: String
    private let api: (any ChatConversationAPIService)?
    private let loadRuntime: () async -> MessageRuntimeSettings?
    private let loadOwnerID: () async -> String?
    private let onHistoryCleared: @MainActor () throws -> Void

    public init(
        roomID: String,
        roomType: ChatType,
        currentUserID: String,
        api: (any ChatConversationAPIService)?,
        loadRuntime: @escaping () async -> MessageRuntimeSettings?,
        loadOwnerID: @escaping () async -> String? = { nil },
        onHistoryCleared: @escaping @MainActor () throws -> Void
    ) {
        self.roomID = roomID
        self.roomType = roomType
        self.currentUserID = currentUserID
        self.api = api
        self.loadRuntime = loadRuntime
        self.loadOwnerID = loadOwnerID
        self.onHistoryCleared = onHistoryCleared
    }

    /// 刷新“是否允许清空”；加载期间保持禁用，失败按不允许处理。
    public func refreshPermission() async {
        canClearHistory = false
        canClearHistory = await resolvePermission()
    }

    /// 二次确认之后调用。再次校验权限，成功后清掉本地消息 / 缓存 / 列表预览。
    @discardableResult
    public func clearHistory(token: String) async -> Bool {
        guard !isClearing else { return false }
        guard let api else {
            errorMessage = RedCodeL10n.string("chat_clear_history_failed")
            return false
        }
        isClearing = true
        errorMessage = nil
        defer { isClearing = false }
        let allowed = await resolvePermission()
        canClearHistory = allowed
        guard allowed else {
            errorMessage = RedCodeL10n.string("chat_clear_history_failed")
            return false
        }
        do {
            _ = try await api.clearMessages(roomID: roomID, token: token)
            try onHistoryCleared()
            didClearHistory = true
            return true
        } catch {
            canClearHistory = false
            let message = RedCodeUserText.message(for: error)
            errorMessage = message.isEmpty ? RedCodeL10n.string("chat_clear_history_failed") : message
            return false
        }
    }

    public func dismissError() {
        errorMessage = nil
    }

    public func acknowledgeCleared() {
        didClearHistory = false
    }

    private func resolvePermission() async -> Bool {
        let runtime = await loadRuntime()
        let ownerID = roomType == .group ? await loadOwnerID() : nil
        return ChatClearHistoryPolicy.isAllowed(
            roomType: roomType,
            runtime: runtime,
            currentUserID: currentUserID,
            ownerID: ownerID
        )
    }
}
