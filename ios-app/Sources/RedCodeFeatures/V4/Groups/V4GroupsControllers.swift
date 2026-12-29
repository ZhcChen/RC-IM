import Foundation
import Combine
import RedCodeNetworking

// v4 群组模块新增的两个控制器：邀请链接管理（群主 / 管理员）与通过链接加群。其余群能力沿用
// `GroupManagementController` / `GroupJoinController`，不改接口。

/// 本进程内记住“服务端没有邀请链接接口”（v3 服务端 404/405），之后不再请求，入口直接隐藏。
@MainActor
public enum V4InviteLinkSupport {
    public private(set) static var isMissing = false

    static func markMissing() { isMissing = true }

    /// 测试用。
    static func reset() { isMissing = false }
}

extension GroupManagementController {
    /// 邀请链接接口（`RoomAPIClient` 实现）；注入的接口不支持时为 nil。
    var inviteLinkAPI: (any GroupInviteLinkAPIService)? { api as? any GroupInviteLinkAPIService }

    /// 当前服务端可能支持邀请链接（接口存在且本进程未遇到 404/405）。
    var inviteLinksAvailable: Bool { inviteLinkAPI != nil && !V4InviteLinkSupport.isMissing }

    public func makeInviteLinksController(roomID: String) -> V4InviteLinksController? {
        guard let inviteLinkAPI else { return nil }
        return V4InviteLinksController(roomID: roomID, api: inviteLinkAPI)
    }

    public func makeJoinByLinkController(code: String?) -> V4GroupJoinByLinkController? {
        guard let inviteLinkAPI else { return nil }
        return V4GroupJoinByLinkController(api: inviteLinkAPI, extras: extras, code: code)
    }
}

// MARK: - 邀请链接管理

@MainActor
public final class V4InviteLinksController: ObservableObject {
    public enum Phase: Equatable {
        case idle
        case loading
        case loaded
        /// 旧服务端没有接口：入口隐藏。
        case unsupported
        case failed(String)
    }

    @Published public private(set) var phase: Phase = .idle
    @Published public private(set) var links: [GroupInviteLink] = []
    @Published public private(set) var maxActiveLinks = 20
    @Published public private(set) var busyLinkID: String?
    @Published public private(set) var isCreating = false
    /// 操作失败的提示（页面内红字）。
    @Published public var errorMessage: String?
    /// 操作成功的轻提示。
    @Published public var toast: String?

    public let roomID: String
    private let api: any GroupInviteLinkAPIService
    private let now: () -> Date

    public init(roomID: String, api: any GroupInviteLinkAPIService, now: @escaping () -> Date = Date.init) {
        self.roomID = roomID
        self.api = api
        self.now = now
    }

    public var site: URL? { api.inviteLinkSiteURL }

    public func state(of link: GroupInviteLink) -> V4InviteLinkState {
        V4InviteLinkState.derive(link, now: now())
    }

    /// 当前链接：最新的有效链接（服务端新建的在前）。
    public var currentLink: GroupInviteLink? {
        links.first { state(of: $0).isUsable }
    }

    /// 其它链接（含已失效），用于状态列表。
    public var otherLinks: [GroupInviteLink] {
        let current = currentLink?.id
        return links.filter { $0.id != current }
    }

    public var activeCount: Int { links.filter { state(of: $0).isUsable }.count }
    public var canCreateMore: Bool { activeCount < maxActiveLinks }
    public var nowDate: Date { now() }

    public func shareURL(for link: GroupInviteLink) -> String {
        V4InviteLinkCode.shareURL(code: link.code, site: site)
    }

    public func displayURL(for link: GroupInviteLink) -> String {
        V4InviteLinkCode.displayURL(code: link.code, site: site)
    }

    public func load(token: String) async {
        guard !V4InviteLinkSupport.isMissing else {
            phase = .unsupported
            return
        }
        if links.isEmpty { phase = .loading }
        do {
            let list = try await api.listInviteLinks(roomID: roomID, token: token)
            links = list.links
            maxActiveLinks = list.maxActiveLinks ?? maxActiveLinks
            phase = .loaded
        } catch {
            if let failure = error as? NetworkFailure, failure.isInviteLinkEndpointMissing {
                V4InviteLinkSupport.markMissing()
                phase = .unsupported
            } else {
                phase = links.isEmpty ? .failed(RedCodeUserText.message(for: error)) : .loaded
                if !links.isEmpty { errorMessage = RedCodeUserText.message(for: error) }
            }
        }
    }

    /// 创建新链接；设置不合法时不发请求，返回 false。
    @discardableResult
    public func create(draft: V4InviteLinkDraft, token: String) async -> Bool {
        if let problem = draft.validate() {
            errorMessage = RedCodeL10n.string(problem.messageKey)
            return false
        }
        guard !isCreating else { return false }
        isCreating = true
        errorMessage = nil
        defer { isCreating = false }
        do {
            let link = try await api.createInviteLink(roomID: roomID, request: draft.request, token: token)
            links = [link] + links.filter { $0.id != link.id }
            toast = RedCodeL10n.string("v4_groups_link_created")
            return true
        } catch {
            errorMessage = Self.message(for: error)
            return false
        }
    }

    /// 重置：撤销旧链接并以相同设置生成新链接。
    public func reset(_ link: GroupInviteLink, token: String) async {
        guard busyLinkID == nil else { return }
        busyLinkID = link.id
        errorMessage = nil
        defer { busyLinkID = nil }
        do {
            let result = try await api.resetInviteLink(roomID: roomID, linkID: link.id, token: token)
            links = [result.link] + links.map { $0.id == result.revoked.id ? result.revoked : $0 }.filter { $0.id != result.link.id }
            toast = RedCodeL10n.string("v4_groups_link_reset_done")
        } catch {
            errorMessage = Self.message(for: error)
        }
    }

    public func delete(_ link: GroupInviteLink, token: String) async {
        guard busyLinkID == nil else { return }
        busyLinkID = link.id
        errorMessage = nil
        defer { busyLinkID = nil }
        do {
            _ = try await api.deleteInviteLink(roomID: roomID, linkID: link.id, token: token)
            links.removeAll { $0.id == link.id }
            toast = RedCodeL10n.string("v4_groups_link_deleted")
        } catch {
            errorMessage = Self.message(for: error)
        }
    }

    /// 管理接口错误：50001 超出有效链接数、41003 已撤销的再重置，其余沿用统一文案。
    static func message(for error: Error) -> String {
        if let failure = error as? NetworkFailure {
            if failure.serverCode == 50001 { return RedCodeL10n.string("v4_groups_link_error_max") }
            if failure.serverCode == 41003 { return RedCodeL10n.string("v4_groups_join_revoked_title") }
        }
        return RedCodeUserText.message(for: error)
    }
}

// MARK: - 通过链接加群

@MainActor
public final class V4GroupJoinByLinkController: ObservableObject {
    public enum Phase: Equatable {
        /// 还没有邀请码（“通过链接加入”入口，等待粘贴）。
        case idle
        case loading
        case ready(GroupInviteLinkPreview, V4InviteJoinState)
        case failed(V4InviteJoinError)
    }

    @Published public private(set) var code: String?
    @Published public private(set) var phase: Phase = .idle
    @Published public private(set) var isSubmitting = false
    /// 加入失败但页面状态不变时的提示（网络等）。
    @Published public var notice: String?
    /// 已加入（或本就在群内）后的群 ID。
    @Published public private(set) var joinedRoomID: String?
    /// 粘贴的内容无法识别。
    @Published public private(set) var inputInvalid = false

    private let api: any GroupInviteLinkAPIService
    private let extras: (any GroupExtrasAPIService)?
    private var generation = 0

    public init(api: any GroupInviteLinkAPIService, extras: (any GroupExtrasAPIService)?, code: String?) {
        self.api = api
        self.extras = extras
        self.code = code.flatMap(V4InviteLinkCode.code(from:))
    }

    public var preview: GroupInviteLinkPreview? {
        if case let .ready(preview, _) = phase { return preview }
        return nil
    }

    public var state: V4InviteJoinState? {
        if case let .ready(_, state) = phase { return state }
        return nil
    }

    public var roomID: String? { preview?.room?.id ?? joinedRoomID }

    /// 粘贴 / 输入链接：识别出邀请码才查询；识别不了标红。
    @discardableResult
    public func submitInput(_ text: String) -> Bool {
        guard let parsed = V4InviteLinkCode.code(from: text) else {
            inputInvalid = !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
            return false
        }
        inputInvalid = false
        generation += 1
        code = parsed
        phase = .idle
        notice = nil
        return true
    }

    public func load(token: String) async {
        guard let code else { return }
        generation += 1
        let current = generation
        phase = .loading
        notice = nil
        do {
            let preview = try await api.fetchInviteLinkPreview(code: code, token: token)
            guard current == generation else { return }
            var approved = false
            // 需审核且已有申请被通过：用现有加群状态接口确认，之后沿用 `/rooms/{id}/join` 入群。
            if preview.requireReview, !preview.isMember, !preview.pendingReview, preview.status == .active,
               let roomID = preview.room?.id, let extras {
                if let status = try? await extras.fetchJoinStatus(roomID: roomID, token: token) {
                    approved = status.request?.status == .approved
                }
            }
            guard current == generation else { return }
            let state = V4InviteJoinState.from(preview: preview, approvedRequest: approved)
            if state == .member { joinedRoomID = preview.room?.id }
            phase = .ready(preview, state)
        } catch {
            guard current == generation else { return }
            phase = .failed(V4InviteJoinError.classify(error))
        }
    }

    /// 底部主按钮：加入 / 申请加入 / 审核通过后加入。打开群聊由页面处理。
    public func performPrimary(token: String) async {
        guard case let .ready(preview, state) = phase, !isSubmitting, let code else { return }
        let current = generation
        isSubmitting = true
        notice = nil
        defer { if current == generation { isSubmitting = false } }
        do {
            switch state.action {
            case .join, .apply:
                let result = try await api.joinViaInviteLink(code: code, token: token)
                guard current == generation else { return }
                switch result.result {
                case .joined:
                    joinedRoomID = result.roomID.isEmpty ? preview.room?.id : result.roomID
                    phase = .ready(preview, .member)
                case .pendingReview, .unknown:
                    phase = .ready(preview, .pendingReview)
                }
            case .joinApproved:
                guard let roomID = preview.room?.id, let extras else { return }
                try await extras.joinGroup(roomID: roomID, token: token)
                guard current == generation else { return }
                joinedRoomID = roomID
                phase = .ready(preview, .member)
            case .openChat, .none:
                return
            }
        } catch {
            guard current == generation else { return }
            let classified = V4InviteJoinError.classify(error)
            if let next = classified.joinState {
                if next == .member { joinedRoomID = preview.room?.id }
                phase = .ready(preview, next)
            } else {
                notice = classified.message
            }
        }
    }
}
