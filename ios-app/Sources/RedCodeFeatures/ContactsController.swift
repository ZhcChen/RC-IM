import Foundation
import Combine
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

public struct ContactSummary: Equatable, Identifiable, Sendable {
    public var id: String { userID }

    public let userID: String
    public let username: String
    public let nickname: String?
    public let avatarURL: String?
    public let avatarObjectKey: String?
    public let friendshipStatus: String
    public let updatedAt: Date
    /// 当前用户给该好友设置的备注（仅自己可见）；缓存恢复的联系人没有该字段，等远端刷新后补齐。
    public var remark: String?
    /// 019 FR-015：对方已注销账号（好友列表保留，显示“昵称（已注销）”）。
    public var accountDeleted = false

    public init(
        userID: String,
        username: String,
        nickname: String? = nil,
        avatarURL: String? = nil,
        avatarObjectKey: String? = nil,
        friendshipStatus: String = "accepted",
        updatedAt: Date = Date(),
        remark: String? = nil
    ) {
        self.userID = userID
        self.username = username
        self.nickname = nickname
        self.avatarURL = avatarURL
        self.avatarObjectKey = avatarObjectKey
        self.friendshipStatus = friendshipStatus
        self.updatedAt = updatedAt
        self.remark = remark
    }

    public var displayName: String {
        PeerAccountPresentation.displayName(remark: remark, nickname: nickname, username: username, accountDeleted: accountDeleted)
    }
}

@MainActor
public final class ContactsController: ObservableObject {
    @Published public private(set) var contacts: [ContactSummary] = []
    @Published public private(set) var pendingIncomingCount = 0
    /// 好友申请实时变化次数（`friend_request_update`）：打开中的申请页据此重新拉取（011 T043）。
    @Published public private(set) var friendRequestRevision = 0
    /// 待处理的「收到的群邀请」数量；来源是 `groupInvitations`（缺省为 0，不影响没有群接口的场景）。
    @Published public private(set) var pendingGroupInvitationCount = 0
    @Published public private(set) var isLoading = false
    @Published public private(set) var errorMessage: String?
    /// 后台开关「群成员资料仅群主/管理员可见」（`group_member_profile_admin_only`）：取自共享 `SettingsController`
    /// 缓存并随其刷新；未注入、未拉取到或旧服务端缺省时按关闭处理（行为不变）。
    @Published public private(set) var groupMemberProfileAdminOnly = false
    /// 好友备注映射（userID -> 备注），随 `contacts` 变化（刷新、改备注、删好友、实时 `friendship_deleted` 重读）同步；
    /// 群聊发送者名、引用、置顶、搜索、已读名单、本地通知按 备注 > 昵称 > 账号 显示（V23-30）。
    @Published public private(set) var friendRemarks: [String: String] = [:]

    private let api: any FriendAPIService
    private let cacheStore: any ContactCacheStore
    let relationAPI: (any FriendRelationAPIService)?
    let reportAPI: (any ReportAPIService)?
    private let groupInvitations: (any GroupExtrasAPIService)?
    /// 应用共享的全局设置（如是否允许撤回好友申请）；缺省时按服务端默认值处理。
    private let settings: SettingsController?

    /// `relationAPI` / `reportAPI` 缺省时尝试从 `api` 推导（生产环境的 `FriendAPIClient` 同时实现好友关系接口），
    /// 因此不需要改动应用装配代码；测试可显式注入。
    public init(
        api: any FriendAPIService,
        cacheStore: any ContactCacheStore,
        relationAPI: (any FriendRelationAPIService)? = nil,
        reportAPI: (any ReportAPIService)? = nil,
        groupInvitations: (any GroupExtrasAPIService)? = nil,
        settings: SettingsController? = nil
    ) {
        self.groupInvitations = groupInvitations
        self.settings = settings
        self.api = api
        self.cacheStore = cacheStore
        self.relationAPI = relationAPI ?? (api as? any FriendRelationAPIService)
        self.reportAPI = reportAPI ?? (api as? FriendAPIClient).map(ReportAPIClient.init(friendClient:))
        settings?.$generalSettings
            .map { $0?.groupMemberProfileAdminOnly ?? false }
            .removeDuplicates()
            .assign(to: &$groupMemberProfileAdminOnly)
        $contacts
            .map(GroupPolicy.memberRemarks(contacts:))
            .removeDuplicates()
            .assign(to: &$friendRemarks)
    }

    /// 好友 userID 集合（群成员资料可见性判定：好友不受限）。
    public var friendUserIDs: Set<String> { Set(contacts.map(\.userID).filter { !$0.isEmpty }) }

    /// 名片页控制器：走 `GET /users/{id}/card`。
    public func makeUserCardController(seed: ContactProfileSeed) -> UserCardController {
        UserCardController(seed: seed, friendAPI: api, relationAPI: relationAPI, privacyAPI: privacyAPI)
    }

    /// 用户资料 / 解除拉黑接口（生产环境 `FriendAPIClient` 实现）；测试替身不实现时为 nil，资料页不显示手机号。
    public var privacyAPI: (any UserPrivacyAPIService)? { api as? any UserPrivacyAPIService }

    /// 注册账号手机号规则（添加好友按手机号搜索用）；未下发时 nil，调用方用墨西哥默认规则。
    public var accountPhoneRule: AccountPhoneRule? { settings?.generalSettings?.accountPhoneRule }

    public func makeFriendRequestsController() -> FriendRequestsController {
        FriendRequestsController(api: api, relationAPI: relationAPI, settings: settings)
    }

    /// 举报控制器；没有可用的举报客户端时返回 nil（界面显示“当前无法提交举报”）。
    public func makeReportController(target: ReportTarget) -> ReportController? {
        reportAPI.map { ReportController(target: target, api: $0) }
    }

    /// 修改好友备注（`PATCH /friends/{id}/remark`，空白即清除），成功后更新列表与缓存。
    @discardableResult
    public func updateRemark(userID: String, remark: String?, token: String) async throws -> String? {
        guard let relationAPI else {
            let error = NetworkFailure(kind: .unknown, message: RedCodeL10n.string("contacts_action_unavailable"))
            errorMessage = error.message
            throw error
        }
        do {
            let normalized = String((remark ?? "").trimmingCharacters(in: .whitespacesAndNewlines).prefix(Self.remarkLimit))
            let result = try await relationAPI.updateFriendRemark(friendUserID: userID, remark: normalized, token: token)
            let saved = result.remark?.trimmingCharacters(in: .whitespacesAndNewlines).nilIfEmpty
            contacts = contacts.map { contact in
                guard contact.userID == userID else { return contact }
                var updated = contact
                updated.remark = saved
                return updated
            }.sortedForContacts()
            try? cacheStore.saveContacts(contacts.map(\.cacheDraft))
            errorMessage = nil
            return saved
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    public static let remarkLimit = 24

    public func loadCachedContacts() throws {
        contacts = try cacheStore.loadContacts().map(ContactSummary.init(cacheDraft:)).sortedForContacts()
    }

    /// 聊天 Tab 冷启动/登录后调用：内存里还没有联系人时先读缓存再拉一次远端，
    /// 让群消息发送者名、会话预览前缀有备注可用。已有联系人（其它页面加载过）时不重复拉取；失败静默。
    public func bootstrapIfNeeded(token: String) async {
        guard contacts.isEmpty else { return }
        try? loadCachedContacts()
        try? await refreshContacts(token: token)
    }

    public func refreshContacts(token: String) async throws {
        try await runThrowingLoadingOperation {
            let cached = try cacheStore.loadContacts().map(ContactSummary.init(cacheDraft:))
            if !cached.isEmpty {
                // 缓存无备注（旧缓存行）时保留内存里已有的备注，避免先丢后补的闪烁。
                let memoryRemarks = Dictionary(
                    contacts.compactMap { c in c.remark.map { (c.userID, $0) } },
                    uniquingKeysWith: { first, _ in first }
                )
                contacts = cached.map { c in
                    guard c.remark == nil, let kept = memoryRemarks[c.userID] else { return c }
                    var merged = c
                    merged.remark = kept
                    return merged
                }.sortedForContacts()
            }

            let remoteContacts = try await api.fetchFriends(token: token)
                .map(ContactSummary.init(friendInfo:))
                .sortedForContacts()
            contacts = remoteContacts
            try cacheStore.saveContacts(remoteContacts.map(\.cacheDraft))

            let requests = try await api.fetchFriendRequests(direction: "incoming", status: "pending", token: token)
            pendingIncomingCount = requests.count
            await refreshGroupInvitationBadge(token: token)
        }
    }

    /// 拉取「收到的群邀请」并更新待处理数；失败时保留上一次的数值（角标不因网络抖动清零）。
    public func refreshGroupInvitationBadge(token: String) async {
        guard let groupInvitations else { return }
        if let invitations = try? await groupInvitations.listReceivedInvitations(status: nil, token: token) {
            pendingGroupInvitationCount = invitations.filter { $0.status == .pending }.count
        }
    }

    /// 实时事件 `friend_request_update`：通知打开中的申请页重读，刷新待处理角标与好友列表（对方接受后成为好友）。
    public func handleFriendRequestUpdate(token: String) async {
        friendRequestRevision += 1
        AppLog.info("contacts", "event friend_request_update")
        try? await refreshIncomingRequestBadge(token: token)
        try? await refreshContacts(token: token)
    }

    public func refreshIncomingRequestBadge(token: String) async throws {
        let requests = try await api.fetchFriendRequests(direction: "incoming", status: "pending", token: token)
        pendingIncomingCount = requests.count
    }

    /// 全局搜索“@用户名”段（011 T047）：`GET /users/search`，不改本控制器状态（添加好友页的搜索结果不受影响）。
    public func searchDirectory(keyword: String, limit: Int = 20, token: String) async throws -> [AuthUser] {
        try await api.searchUsers(keyword: keyword, limit: limit, token: token)
    }

    public func ensurePrivateChat(contact: ContactSummary, token: String) async throws -> ChatSummary {
        do {
            let result = try await api.ensurePrivateChat(friendUserID: contact.userID, token: token)
            return ChatSummary(
                roomID: result.roomID,
                displayName: result.friendName,
                roomType: result.roomType,
                avatarURL: result.friendAvatarURL,
                avatarObjectKey: result.friendAvatarObjectKey,
                friendUserID: result.friendID
            )
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    public func deleteContact(userID: String, token: String) async throws {
        let previous = contacts
        contacts = contacts.filter { $0.userID != userID }
        try cacheStore.remove(userID: userID)

        do {
            try await api.deleteFriend(friendUserID: userID, token: token)
        } catch {
            contacts = previous
            try cacheStore.saveContacts(previous.map(\.cacheDraft))
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    private func runThrowingLoadingOperation(_ operation: () async throws -> Void) async throws {
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }

        do {
            try await operation()
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }
}

@MainActor
public final class AddFriendController: ObservableObject {
    @Published public private(set) var searchResults: [AuthUser] = []
    @Published public private(set) var incomingRequests: [FriendRequestInfo] = []
    @Published public private(set) var outgoingRequests: [FriendRequestInfo] = []
    @Published public private(set) var isSearching = false
    @Published public private(set) var isLoadingRequests = false
    @Published public private(set) var errorMessage: String?
    /// 本次页面里已发出申请的用户（结果卡片显示“已发送”）。
    @Published public private(set) var sentUserIDs: Set<String> = []
    /// 发申请被对方隐私设置拒绝（服务端 40303）的用户。
    @Published public private(set) var privacyRejectedUserIDs: Set<String> = []

    private let api: any FriendAPIService

    public init(api: any FriendAPIService) {
        self.api = api
    }

    /// 清空搜索结果与错误（切换手机号 / 用户名模式、重新输入时）。
    public func clearSearch() {
        searchResults = []
        errorMessage = nil
    }

    public func searchUsers(keyword: String, token: String) async throws {
        let normalizedKeyword = keyword.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !normalizedKeyword.isEmpty else {
            searchResults = []
            return
        }

        isSearching = true
        errorMessage = nil
        defer { isSearching = false }

        do {
            searchResults = try await api.searchUsers(keyword: normalizedKeyword, limit: 20, token: token)
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    public func loadRequests(token: String) async throws {
        isLoadingRequests = true
        errorMessage = nil
        defer { isLoadingRequests = false }

        do {
            incomingRequests = try await api.fetchFriendRequests(
                direction: "incoming",
                status: "pending",
                token: token
            )
            outgoingRequests = try await api.fetchFriendRequests(
                direction: "outgoing",
                status: "pending",
                token: token
            )
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    public func sendFriendRequest(targetUserID: String, message: String?, token: String) async throws -> FriendRequestInfo {
        do {
            let request = try await api.sendFriendRequest(
                targetUserID: targetUserID,
                message: message,
                token: token
            )
            outgoingRequests = ([request] + outgoingRequests.filter { $0.id != request.id })
            sentUserIDs.insert(targetUserID)
            return request
        } catch {
            if RedCodeUserText.isFriendRequestPolicyRejected(error) { privacyRejectedUserIDs.insert(targetUserID) }
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    public func respondRequest(
        requestID: String,
        action: FriendRequestAction,
        token: String
    ) async throws -> FriendRequestInfo {
        do {
            let request = try await api.respondFriendRequest(requestID: requestID, action: action, token: token)
            incomingRequests = incomingRequests.filter { $0.id != requestID }
            return request
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }
}

private extension ContactSummary {
    init(friendInfo: FriendInfo) {
        self.init(
            userID: friendInfo.user.id,
            username: friendInfo.user.username,
            nickname: friendInfo.user.nickname,
            avatarURL: friendInfo.user.avatarURL,
            avatarObjectKey: friendInfo.user.avatarObjectKey,
            friendshipStatus: "accepted",
            updatedAt: friendInfo.createdAt ?? Date(),
            remark: friendInfo.remark
        )
        accountDeleted = friendInfo.user.isAccountDeleted
    }

    init(cacheDraft draft: RedCodeContactDraft) {
        self.init(
            userID: draft.userID,
            username: draft.username,
            nickname: draft.nickname,
            avatarURL: draft.avatarURL,
            avatarObjectKey: draft.avatarObjectKey,
            friendshipStatus: draft.friendshipStatus,
            updatedAt: draft.updatedAt,
            remark: draft.remark
        )
    }

    var cacheDraft: RedCodeContactDraft {
        RedCodeContactDraft(
            userID: userID,
            username: username,
            nickname: nickname,
            avatarURL: avatarURL,
            avatarObjectKey: avatarObjectKey,
            friendshipStatus: friendshipStatus,
            updatedAt: updatedAt,
            remark: remark
        )
    }
}

private extension String {
    var nilIfEmpty: String? { isEmpty ? nil : self }
}

private extension Array where Element == ContactSummary {
    func sortedForContacts() -> [ContactSummary] {
        sorted {
            $0.displayName.localizedCaseInsensitiveCompare($1.displayName) == .orderedAscending
        }
    }
}
