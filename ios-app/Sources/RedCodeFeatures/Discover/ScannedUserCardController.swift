import Foundation
import RedCodeNetworking

/// 扫码名片确认页状态：展示被扫用户并发送好友申请（复用现有 `FriendAPIService`）。
@MainActor
public final class ScannedUserCardController: ObservableObject {
    @Published public private(set) var user: ScannedUser
    @Published public private(set) var isSending = false
    @Published public private(set) var errorMessage: String?

    private let friendAPI: any FriendAPIService
    private let tokenProvider: @MainActor () -> String?

    public init(user: ScannedUser, friendAPI: any FriendAPIService, tokenProvider: @escaping @MainActor () -> String?) {
        self.user = user
        self.friendAPI = friendAPI
        self.tokenProvider = tokenProvider
    }

    public var canSendRequest: Bool {
        user.relation == .none && !isSending
    }

    public func sendFriendRequest() async {
        guard canSendRequest else { return }
        guard let token = tokenProvider(), !token.isEmpty else {
            errorMessage = RedCodeL10n.string("discover_card_send_failed")
            return
        }
        isSending = true
        errorMessage = nil
        do {
            _ = try await friendAPI.sendFriendRequest(targetUserID: user.card.id, message: nil, token: token)
            user.relation = .outgoingPending
        } catch {
            errorMessage = Self.message(for: error)
        }
        isSending = false
    }

    private static func message(for error: Error) -> String {
        if let failure = error as? NetworkFailure, failure.kind == .offline || failure.kind == .timeout {
            return RedCodeL10n.string("scan_error_network")
        }
        if let failure = error as? NetworkFailure, failure.statusCode != nil,
           !failure.message.isEmpty, !failure.message.hasPrefix("HTTP ") {
            return RedCodeUserText.sanitize(failure.message, fallbackKey: "discover_card_send_failed")
        }
        return RedCodeL10n.string("discover_card_send_failed")
    }
}
