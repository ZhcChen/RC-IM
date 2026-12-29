import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking

@MainActor
final class ScannedUserCardControllerTests: XCTestCase {
    private func user(_ relation: ScanUserRelation) -> ScannedUser {
        ScannedUser(card: QRUserCard(id: "u2", nickname: "Bob", username: "bob"), relation: relation)
    }

    func testSendFriendRequestMarksOutgoingPending() async {
        let api = CardMockFriendAPI()
        let controller = ScannedUserCardController(user: user(.none), friendAPI: api, tokenProvider: { "tok" })
        XCTAssertTrue(controller.canSendRequest)

        await controller.sendFriendRequest()

        XCTAssertEqual(controller.user.relation, .outgoingPending)
        XCTAssertNil(controller.errorMessage)
        XCTAssertFalse(controller.canSendRequest)
        XCTAssertEqual(api.sent, ["u2:tok"])
    }

    func testNonePendingRelationsCannotSend() async {
        for relation in [ScanUserRelation.friend, .incomingPending, .outgoingPending, .isSelf] {
            let api = CardMockFriendAPI()
            let controller = ScannedUserCardController(user: user(relation), friendAPI: api, tokenProvider: { "tok" })
            XCTAssertFalse(controller.canSendRequest)
            await controller.sendFriendRequest()
            XCTAssertEqual(api.sent, [])
            XCTAssertEqual(controller.user.relation, relation)
        }
    }

    func testFailureKeepsRelationAndAllowsRetry() async {
        let api = CardMockFriendAPI()
        api.failure = NetworkFailure(kind: .offline, message: "x")
        let controller = ScannedUserCardController(user: user(.none), friendAPI: api, tokenProvider: { "tok" })

        await controller.sendFriendRequest()
        XCTAssertEqual(controller.user.relation, .none)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("scan_error_network"))
        XCTAssertFalse(controller.isSending)

        api.failure = NetworkFailure.http(statusCode: 400, message: "已存在待处理申请")
        await controller.sendFriendRequest()
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("discover_card_send_failed"))

        api.failure = NetworkFailure.http(statusCode: 500, message: "HTTP 500")
        await controller.sendFriendRequest()
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("discover_card_send_failed"))

        api.failure = nil
        await controller.sendFriendRequest()
        XCTAssertEqual(controller.user.relation, .outgoingPending)
        XCTAssertNil(controller.errorMessage)
    }

    func testMissingTokenFailsWithoutNetwork() async {
        let api = CardMockFriendAPI()
        let controller = ScannedUserCardController(user: user(.none), friendAPI: api, tokenProvider: { nil })
        await controller.sendFriendRequest()
        XCTAssertEqual(api.sent, [])
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("discover_card_send_failed"))
    }
}

private final class CardMockFriendAPI: FriendAPIService, @unchecked Sendable {
    private let lock = NSLock()
    private var recorded: [String] = []
    var failure: Error?

    var sent: [String] { lock.lock(); defer { lock.unlock() }; return recorded }

    private func record(_ value: String) { lock.lock(); recorded.append(value); lock.unlock() }

    func sendFriendRequest(targetUserID: String, message: String?, token: String) async throws -> FriendRequestInfo {
        record("\(targetUserID):\(token)")
        if let failure { throw failure }
        return FriendRequestInfo(
            id: "r1",
            requester: AuthUser(id: "me", username: "me"),
            addressee: AuthUser(id: targetUserID, username: "bob"),
            status: .pending
        )
    }

    func searchUsers(keyword: String, limit: Int, token: String) async throws -> [AuthUser] { [] }
    func fetchFriends(token: String) async throws -> [FriendInfo] { [] }
    func fetchFriendRequests(direction: String?, status: String?, token: String) async throws -> [FriendRequestInfo] { [] }
    func respondFriendRequest(requestID: String, action: FriendRequestAction, token: String) async throws -> FriendRequestInfo {
        throw RedCodeError.validation("unused")
    }
    func ensurePrivateChat(friendUserID: String, token: String) async throws -> EnsurePrivateChatResult {
        throw RedCodeError.validation("unused")
    }
    func deleteFriend(friendUserID: String, token: String) async throws {}
}
