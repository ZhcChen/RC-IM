import Foundation
import RedCodeCore
import RedCodeNetworking

/// 名片页的初始资料：好友列表、搜索结果或扫码入口都用它先渲染，再由 `GET /users/{id}/card` 校正关系。
public struct ContactProfileSeed: Equatable, Hashable, Identifiable, Sendable {
    public var id: String { userID }
    public let userID: String
    public let username: String
    public let nickname: String?
    public let avatarURL: String?
    public let avatarObjectKey: String?
    /// 入口已知是好友（来自联系人列表）时为 true；名片接口返回前先按好友渲染，避免闪烁。
    public let assumeFriend: Bool
    /// 搜索结果里服务端按对方隐私返回的手机号（011 FR-024）；不可见或旧服务端时为 nil。
    public let phone: String?
    /// 入口已知对方在我的黑名单里（来自黑名单页）。名片接口不返回拉黑状态，`load()` 会再按黑名单接口校正。
    public let knownBlocked: Bool

    public init(
        userID: String,
        username: String,
        nickname: String? = nil,
        avatarURL: String? = nil,
        avatarObjectKey: String? = nil,
        assumeFriend: Bool = false,
        phone: String? = nil,
        knownBlocked: Bool = false
    ) {
        self.userID = userID
        self.username = username
        self.nickname = nickname
        self.avatarURL = avatarURL
        self.avatarObjectKey = avatarObjectKey
        self.assumeFriend = assumeFriend
        self.phone = phone
        self.knownBlocked = knownBlocked
    }

    public init(contact: ContactSummary) {
        self.init(
            userID: contact.userID,
            username: contact.username,
            nickname: contact.nickname,
            avatarURL: contact.avatarURL,
            avatarObjectKey: contact.avatarObjectKey,
            assumeFriend: true
        )
    }

    public init(user: AuthUser) {
        self.init(
            userID: user.id,
            username: user.username,
            nickname: user.nickname,
            avatarURL: user.avatarURL,
            avatarObjectKey: user.avatarObjectKey,
            phone: user.phone
        )
    }

    public var displayName: String {
        if let nickname = nickname?.trimmingCharacters(in: .whitespacesAndNewlines), !nickname.isEmpty {
            return nickname
        }
        return username
    }
}

/// 当前用户与对方的关系（对应 Android `ContactRelation`）。
public enum ContactRelation: Equatable, Sendable {
    case none
    case friend
    case selfUser
    case incomingPending
    case outgoingPending

    public static func resolve(card: UserCard?, assumeFriend: Bool) -> ContactRelation {
        guard let card else { return assumeFriend ? .friend : .none }
        if card.isSelf { return .selfUser }
        if card.isFriend { return .friend }
        if card.hasPendingRequest {
            return card.pendingDirection == .incoming ? .incomingPending : .outgoingPending
        }
        return .none
    }
}

@MainActor
public final class UserCardController: ObservableObject {
    public static let requestMessageLimit = 80

    @Published public private(set) var card: UserCard?
    @Published public private(set) var relation: ContactRelation
    @Published public private(set) var incomingRequestID: String?
    @Published public private(set) var isLoading = false
    @Published public private(set) var isSubmitting = false
    @Published public private(set) var errorMessage: String?
    @Published public private(set) var noticeMessage: String?
    /// 服务端以 403 `40305` 拒绝查看资料或添加好友（后台开启「群成员资料仅群主/管理员可见」，对方是同群普通成员）：
    /// 隐藏「加好友」入口与账号行。
    @Published public private(set) var isProfileRestricted = false
    /// 好友资料（`GET /users/{id}`）里按对方隐私返回的手机号；不可见、旧服务端或接口失败时为 nil（不显示手机号行）。
    @Published public private(set) var detailPhone: String?
    /// 对方在我的黑名单里（入口带入、黑名单接口校正或刚拉黑）；解除后为 false。
    @Published public private(set) var isBlocked: Bool
    /// 发好友申请被对方隐私设置拒绝（服务端 40303）：不再提供“添加好友”。
    @Published public private(set) var isFriendRequestRejectedByPrivacy = false

    public let seed: ContactProfileSeed
    private let friendAPI: any FriendAPIService
    private let relationAPI: (any FriendRelationAPIService)?
    private let privacyAPI: (any UserPrivacyAPIService)?
    private let blockLookupAPI: (any BlockedUserLookupService)?

    public init(
        seed: ContactProfileSeed,
        friendAPI: any FriendAPIService,
        relationAPI: (any FriendRelationAPIService)?,
        privacyAPI: (any UserPrivacyAPIService)? = nil,
        blockLookupAPI: (any BlockedUserLookupService)? = nil
    ) {
        self.seed = seed
        self.friendAPI = friendAPI
        self.relationAPI = relationAPI
        self.privacyAPI = privacyAPI ?? (friendAPI as? any UserPrivacyAPIService)
        self.blockLookupAPI = blockLookupAPI ?? (friendAPI as? any BlockedUserLookupService)
        self.relation = ContactRelation.resolve(card: nil, assumeFriend: seed.assumeFriend)
        self.isBlocked = seed.knownBlocked
    }

    /// 资料页手机号（已格式化）；按服务端返回决定，见 `V4ProfilePrivacy.phone`。
    public var visiblePhone: String? {
        V4ProfilePrivacy.phone(relation: relation, detailPhone: detailPhone, searchPhone: seed.phone, restricted: isProfileRestricted)
    }

    public var displayName: String { card?.displayName ?? seed.displayName }
    public var accountName: String { card?.username ?? seed.username }
    /// 账号行是否可显示：受限或账号为空串时不显示。
    public var showsAccount: Bool {
        !isProfileRestricted && !accountName.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }
    /// 「加好友」入口：无关系且未被资料可见性限制。
    public var canSendFriendRequest: Bool { relation == .none && !isProfileRestricted && !isFriendRequestRejectedByPrivacy }
    public var avatarURL: String? { card?.avatarURL ?? seed.avatarURL }

    public func consumeNotice() { noticeMessage = nil }

    /// 拉取名片并校正关系；接口失败时保留入口资料，只记录错误（不阻断查看）。
    public func load(token: String) async {
        guard let relationAPI else { return }
        isLoading = true
        defer { isLoading = false }
        do {
            let fetched = try await relationAPI.fetchUserCard(userID: seed.userID, token: token)
            card = fetched
            relation = ContactRelation.resolve(card: fetched, assumeFriend: seed.assumeFriend)
            errorMessage = nil
            if relation == .incomingPending {
                incomingRequestID = try? await friendAPI
                    .fetchFriendRequests(direction: "incoming", status: "pending", token: token)
                    .first { $0.requester.id == seed.userID }?.id
            } else {
                incomingRequestID = nil
            }
            await loadDetail(token: token)
            await loadBlockedState(token: token)
        } catch {
            if RedCodeUserText.isMemberProfileRestricted(error) {
                isProfileRestricted = true
                errorMessage = RedCodeUserText.memberProfileRestrictedMessage
            } else {
                errorMessage = RedCodeL10n.string("contacts_card_load_failed")
            }
        }
    }

    /// 名片接口不带拉黑状态：按黑名单接口校正 `isBlocked`（审查 M2）。查询期间本页刚拉黑 / 解除过则以本页操作为准；
    /// 查询失败保留入口带入的状态。
    private func loadBlockedState(token: String) async {
        guard relation != .selfUser, let blockLookupAPI else { return }
        let before = isBlocked
        guard let blocked = try? await blockLookupAPI.isUserBlocked(userID: seed.userID, token: token),
              isBlocked == before else { return }
        isBlocked = blocked
    }

    /// 好友或本人：拉取 `GET /users/{id}` 取手机号（按对方隐私返回）。非好友服务端会 403，不请求；
    /// 失败（旧服务端 404、网络错误）只是不显示手机号。
    private func loadDetail(token: String) async {
        guard relation == .friend || relation == .selfUser, let privacyAPI else {
            detailPhone = nil
            return
        }
        detailPhone = (try? await privacyAPI.fetchUserDetail(userID: seed.userID, token: token))?.phone
    }

    /// 发送好友申请（带申请说明，最多 80 字）。
    @discardableResult
    public func sendFriendRequest(message: String?, token: String) async -> Bool {
        guard canSendFriendRequest, !isSubmitting else { return false }
        isSubmitting = true
        defer { isSubmitting = false }
        do {
            let trimmed = message.map { String($0.trimmingCharacters(in: .whitespacesAndNewlines).prefix(Self.requestMessageLimit)) }
            _ = try await friendAPI.sendFriendRequest(targetUserID: seed.userID, message: trimmed, token: token)
            relation = .outgoingPending
            errorMessage = nil
            return true
        } catch {
            if RedCodeUserText.isMemberProfileRestricted(error) { isProfileRestricted = true }
            if RedCodeUserText.isFriendRequestPolicyRejected(error) { isFriendRequestRejectedByPrivacy = true }
            errorMessage = RedCodeUserText.message(for: error)
            return false
        }
    }

    /// 处理对方发来的申请；成功后接受 -> 好友，忽略 -> 无关系。
    @discardableResult
    public func respond(action: FriendRequestAction, token: String) async -> Bool {
        guard relation == .incomingPending, let requestID = incomingRequestID, !isSubmitting else { return false }
        isSubmitting = true
        defer { isSubmitting = false }
        do {
            _ = try await friendAPI.respondFriendRequest(requestID: requestID, action: action, token: token)
            relation = action == .accept ? .friend : .none
            incomingRequestID = nil
            errorMessage = nil
            return true
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            return false
        }
    }

    /// 加入黑名单（`POST /users/blocked`）。
    @discardableResult
    public func block(token: String) async -> Bool {
        guard let relationAPI, !isSubmitting else {
            errorMessage = RedCodeL10n.string("contacts_action_unavailable")
            return false
        }
        isSubmitting = true
        defer { isSubmitting = false }
        do {
            try await relationAPI.blockUser(userID: seed.userID, token: token)
            isBlocked = true
            noticeMessage = RedCodeL10n.string("contacts_blocked_done")
            errorMessage = nil
            return true
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            return false
        }
    }

    /// 移出黑名单（`DELETE /users/blocked/{id}`）。
    @discardableResult
    public func unblock(token: String) async -> Bool {
        guard let privacyAPI, !isSubmitting else {
            errorMessage = RedCodeL10n.string("contacts_action_unavailable")
            return false
        }
        isSubmitting = true
        defer { isSubmitting = false }
        do {
            try await privacyAPI.unblockUser(userID: seed.userID, token: token)
            isBlocked = false
            noticeMessage = RedCodeL10n.string("v4_contacts_unblocked_done")
            errorMessage = nil
            return true
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            return false
        }
    }

    public func clearError() { errorMessage = nil }
}
