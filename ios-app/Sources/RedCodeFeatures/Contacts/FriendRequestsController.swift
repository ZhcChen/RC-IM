import Combine
import Foundation
import RedCodeCore
import RedCodeNetworking

public enum FriendRequestTab: Hashable, Sendable {
    case incoming
    case outgoing
}

/// “新的朋友”页：收到 / 发出两个 Tab，列出各状态的申请；支持接受、忽略与撤回（`POST /friends/requests/{id}/withdraw`）。
@MainActor
public final class FriendRequestsController: ObservableObject {
    @Published public private(set) var incoming: [FriendRequestInfo] = []
    @Published public private(set) var outgoing: [FriendRequestInfo] = []
    @Published public var tab: FriendRequestTab = .incoming
    @Published public private(set) var isRefreshing = false
    @Published public private(set) var submittingIDs: Set<String> = []
    @Published public private(set) var errorMessage: String?
    @Published public private(set) var noticeMessage: String?
    /// 后台开关 `friend_request_withdraw_enabled`：关闭时隐藏“撤回申请”。
    /// 取自应用共享的 `SettingsController` 缓存并随其变化；未注入、未拉取到或旧服务端缺省时按允许处理。
    @Published public private(set) var canWithdrawRequests = true

    private let api: any FriendAPIService
    private let relationAPI: (any FriendRelationAPIService)?
    private let settings: SettingsController?

    public init(
        api: any FriendAPIService,
        relationAPI: (any FriendRelationAPIService)?,
        settings: SettingsController? = nil
    ) {
        self.api = api
        self.relationAPI = relationAPI
        self.settings = settings
        // 立即读取共享缓存值，并跟随后续刷新 / 403 修正同步更新。
        settings?.$generalSettings
            .map { $0?.friendRequestWithdrawEnabled ?? true }
            .removeDuplicates()
            .assign(to: &$canWithdrawRequests)
    }

    public var activeRequests: [FriendRequestInfo] { tab == .incoming ? incoming : outgoing }
    public var pendingIncomingCount: Int { incoming.filter { $0.status == .pending }.count }

    public func consumeNotice() { noticeMessage = nil }

    /// 重读收到与发出的申请；全局设置（撤回开关）过期才拉取。
    public func refresh(token: String) async {
        isRefreshing = true
        errorMessage = nil
        defer { isRefreshing = false }
        // 全局设置与申请列表并行拉取；按钮先按缓存值展示，刷新结果经共享缓存推送过来。
        async let policy: Void = refreshWithdrawPolicy()
        do {
            incoming = try await api.fetchFriendRequests(direction: "incoming", status: nil, token: token).sortedNewestFirst()
            outgoing = try await api.fetchFriendRequests(direction: "outgoing", status: nil, token: token).sortedNewestFirst()
        } catch {
            errorMessage = RedCodeL10n.string("contacts_request_load_failed")
        }
        await policy
    }

    /// 通过共享 `SettingsController` 刷新全局设置；失败时保留上次已知值（服务端仍会以 403 兜底）。
    private func refreshWithdrawPolicy() async {
        guard let settings else { return }
        await settings.refreshGeneralSettingsIfStale()
    }

    /// 接受或忽略收到的申请；成功后用服务端返回的状态替换本地条目。
    @discardableResult
    public func respond(requestID: String, action: FriendRequestAction, token: String) async -> FriendRequestInfo? {
        guard !submittingIDs.contains(requestID) else { return nil }
        submittingIDs.insert(requestID)
        defer { submittingIDs.remove(requestID) }
        do {
            let updated = try await api.respondFriendRequest(requestID: requestID, action: action, token: token)
            incoming = incoming.replacing(requestID: requestID, with: updated, isIncoming: true)
            errorMessage = nil
            return updated
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            return nil
        }
    }

    /// 撤回自己发出的待处理申请。
    @discardableResult
    public func withdraw(requestID: String, token: String) async -> FriendRequestInfo? {
        guard !submittingIDs.contains(requestID) else { return nil }
        guard canWithdrawRequests else {
            errorMessage = RedCodeL10n.string("contacts_request_withdraw_disabled")
            return nil
        }
        guard let relationAPI else {
            errorMessage = RedCodeL10n.string("contacts_action_unavailable")
            return nil
        }
        submittingIDs.insert(requestID)
        defer { submittingIDs.remove(requestID) }
        do {
            let updated = try await relationAPI.withdrawFriendRequest(requestID: requestID, token: token)
            outgoing = outgoing.replacing(requestID: requestID, with: updated, isIncoming: false)
            errorMessage = nil
            noticeMessage = RedCodeL10n.string("contacts_request_withdrawn_done")
            return updated
        } catch where Self.isWithdrawDisabledRejection(error) {
            // 后台刚关闭开关：立即修正共享缓存并隐藏按钮，不等下一次刷新。
            if let settings {
                settings.markFriendRequestWithdrawDisabled()
            } else {
                canWithdrawRequests = false
            }
            errorMessage = RedCodeL10n.string("contacts_request_withdraw_disabled")
            return nil
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            return nil
        }
    }

    /// 服务端撤回开关关闭时的 403 文案（中文原文或西语翻译）。
    static let withdrawDisabledMessages: Set<String> = [
        "当前不允许撤回好友申请",
        "Actualmente no se permite retirar solicitudes de amistad",
    ]

    static func isWithdrawDisabledRejection(_ error: Error) -> Bool {
        guard let failure = error as? NetworkFailure,
              failure.statusCode == 403 || failure.kind == .forbidden else {
            return false
        }
        return withdrawDisabledMessages.contains(failure.message.trimmingCharacters(in: .whitespacesAndNewlines))
    }
}

private extension Array where Element == FriendRequestInfo {
    func sortedNewestFirst() -> [FriendRequestInfo] {
        sorted { ($0.createdAt ?? .distantPast) > ($1.createdAt ?? .distantPast) }
    }

    /// 以服务端返回的状态替换条目，保留本地方向（返回体的 `is_incoming` 以请求方视角计算）。
    func replacing(requestID: String, with updated: FriendRequestInfo, isIncoming: Bool) -> [FriendRequestInfo] {
        map { item in
            guard item.id == requestID else { return item }
            return FriendRequestInfo(
                id: item.id,
                requester: item.requester,
                addressee: item.addressee,
                status: updated.status,
                message: item.message,
                createdAt: item.createdAt,
                respondedAt: updated.respondedAt ?? item.respondedAt,
                isIncoming: isIncoming
            )
        }
    }
}
