import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

// MARK: - 拼音分组 / 索引

final class ContactDirectorySectionsTests: XCTestCase {
    /// 稳定的假拼音，避免依赖系统转换表。
    private let fake: ContactNameLatinizer = { name in
        let table: [Character: String] = ["张": "zhang", "王": "wang", "李": "li", "阿": "a"]
        return name.map { table[$0] ?? String($0) }.joined()
    }

    private func contact(_ id: String, _ name: String) -> ContactSummary {
        ContactSummary(userID: id, username: "u-\(id)", nickname: name)
    }

    func testSystemLatinizerConvertsChineseToPinyinLetters() {
        XCTAssertEqual(ContactDirectory.sectionLetter(for: "张三"), "Z")
        XCTAssertEqual(ContactDirectory.sectionLetter(for: "王小明"), "W")
        XCTAssertEqual(ContactDirectory.sectionLetter(for: "Álvaro"), "A")
        XCTAssertEqual(ContactDirectory.sectionLetter(for: "bob"), "B")
    }

    func testNonLatinStartsFallBackToHash() {
        XCTAssertEqual(ContactDirectory.sectionLetter(for: "123abc", latinizer: { $0 }), "#")
        XCTAssertEqual(ContactDirectory.sectionLetter(for: "  ", latinizer: { $0 }), "#")
        XCTAssertEqual(ContactDirectory.sectionLetter(for: "😀", latinizer: { $0 }), "#")
        XCTAssertEqual(ContactDirectory.sectionLetter(for: "あ", latinizer: { $0 }), "#")
    }

    func testSectionsAreSortedWithHashLastAndMembersSortedByLatinName() {
        let sections = ContactDirectory.sections(
            for: [
                contact("1", "张三"), contact("2", "Alice"), contact("3", "9号"),
                contact("4", "阿狸"), contact("5", "bob"), contact("6", "王五"),
            ],
            latinizer: fake
        )
        XCTAssertEqual(sections.map(\.letter), ["A", "B", "W", "Z", "#"])
        // 阿狸 -> "a狸"，Alice -> "alice"；组内按拉丁名称（小写）排序，"alice" < "a狸"。
        XCTAssertEqual(sections.first { $0.letter == "A" }?.contacts.map(\.userID), ["2", "4"])
        XCTAssertEqual(sections.last?.contacts.map(\.userID), ["3"])
    }

    func testIndexLettersCoverAToZPlusHash() {
        XCTAssertEqual(ContactDirectory.indexLetters.count, 27)
        XCTAssertEqual(ContactDirectory.indexLetters.first, "A")
        XCTAssertEqual(ContactDirectory.indexLetters[25], "Z")
        XCTAssertEqual(ContactDirectory.indexLetters.last, "#")
    }

    func testResolveIndexTargetJumpsToNextAvailableSection() {
        let available = ["B", "M", "#"]
        XCTAssertEqual(ContactDirectory.resolveIndexTarget(letter: "B", availableLetters: available), "B")
        XCTAssertEqual(ContactDirectory.resolveIndexTarget(letter: "C", availableLetters: available), "M")
        XCTAssertEqual(ContactDirectory.resolveIndexTarget(letter: "Z", availableLetters: available), "#")
        XCTAssertEqual(ContactDirectory.resolveIndexTarget(letter: "A", availableLetters: ["B"]), "B")
        XCTAssertEqual(ContactDirectory.resolveIndexTarget(letter: "Z", availableLetters: ["B"]), "B")
        XCTAssertNil(ContactDirectory.resolveIndexTarget(letter: "A", availableLetters: []))
        XCTAssertNil(ContactDirectory.resolveIndexTarget(letter: "?", availableLetters: ["B"]))
    }

    func testLetterAtOffsetClampsToBounds() {
        XCTAssertEqual(ContactDirectory.letter(atOffset: -20, totalHeight: 540), "A")
        XCTAssertEqual(ContactDirectory.letter(atOffset: 0, totalHeight: 540), "A")
        XCTAssertEqual(ContactDirectory.letter(atOffset: 25, totalHeight: 540), "B")
        XCTAssertEqual(ContactDirectory.letter(atOffset: 9999, totalHeight: 540), "#")
        XCTAssertEqual(ContactDirectory.letter(atOffset: 10, totalHeight: 0), "A")
    }

    func testFilterMatchesDisplayNameRemarkAndAccountIgnoringCase() {
        var withRemark = contact("1", "Bob")
        withRemark.remark = "老王"
        let list = [withRemark, contact("2", "Carol")]
        XCTAssertEqual(ContactDirectory.filter(list, query: "老王").map(\.userID), ["1"])
        XCTAssertEqual(ContactDirectory.filter(list, query: "CAR").map(\.userID), ["2"])
        XCTAssertEqual(ContactDirectory.filter(list, query: "u-2").map(\.userID), ["2"])
        XCTAssertEqual(ContactDirectory.filter(list, query: "  ").count, 2)
        XCTAssertTrue(ContactDirectory.filter(list, query: "zzz").isEmpty)
    }
}

// MARK: - 关系解析与名片控制器

@MainActor
final class UserCardControllerTests: XCTestCase {
    func testRelationResolution() {
        XCTAssertEqual(ContactRelation.resolve(card: nil, assumeFriend: true), .friend)
        XCTAssertEqual(ContactRelation.resolve(card: nil, assumeFriend: false), .none)
        XCTAssertEqual(ContactRelation.resolve(card: UserCard(id: "a", username: "a", isSelf: true), assumeFriend: true), .selfUser)
        XCTAssertEqual(ContactRelation.resolve(card: UserCard(id: "a", username: "a", isFriend: true), assumeFriend: false), .friend)
        XCTAssertEqual(
            ContactRelation.resolve(
                card: UserCard(id: "a", username: "a", hasPendingRequest: true, pendingDirection: .incoming),
                assumeFriend: false
            ),
            .incomingPending
        )
        XCTAssertEqual(
            ContactRelation.resolve(
                card: UserCard(id: "a", username: "a", hasPendingRequest: true, pendingDirection: .outgoing),
                assumeFriend: false
            ),
            .outgoingPending
        )
        XCTAssertEqual(ContactRelation.resolve(card: UserCard(id: "a", username: "a"), assumeFriend: true), .none)
    }

    func testLoadFillsStrangerCardAndResolvesIncomingRequestID() async {
        let relation = StubRelationAPI(card: UserCard(
            id: "u2", nickname: "Bob", username: "bob", hasPendingRequest: true, pendingDirection: .incoming
        ))
        let friend = StubFriendAPI(incoming: [
            FriendRequestInfo(
                id: "req-7", requester: AuthUser(id: "u2", username: "bob"),
                addressee: AuthUser(id: "me", username: "me"), status: .pending, isIncoming: true
            ),
        ])
        let controller = UserCardController(
            seed: ContactProfileSeed(userID: "u2", username: "bob"), friendAPI: friend, relationAPI: relation
        )
        XCTAssertEqual(controller.relation, .none)

        await controller.load(token: "tok")

        XCTAssertEqual(controller.relation, .incomingPending)
        XCTAssertEqual(controller.incomingRequestID, "req-7")
        XCTAssertEqual(controller.displayName, "Bob")
        let cardCalls = await relation.cardCalls
        XCTAssertEqual(cardCalls, ["u2"])
    }

    func testLoadFailureKeepsSeedAndReportsError() async {
        let relation = StubRelationAPI(cardError: NetworkFailure(kind: .notFound, message: "用户不存在", statusCode: 404))
        let controller = UserCardController(
            seed: ContactProfileSeed(userID: "u2", username: "bob", nickname: "Bobby", assumeFriend: true),
            friendAPI: StubFriendAPI(), relationAPI: relation
        )

        await controller.load(token: "tok")

        XCTAssertEqual(controller.relation, .friend)
        XCTAssertEqual(controller.displayName, "Bobby")
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("contacts_card_load_failed"))
        XCTAssertFalse(controller.isLoading)
    }

    func testSendFriendRequestTrimsMessageAndMovesToOutgoingPending() async {
        let friend = StubFriendAPI()
        let controller = UserCardController(
            seed: ContactProfileSeed(userID: "u3", username: "carol"), friendAPI: friend, relationAPI: StubRelationAPI()
        )
        let long = String(repeating: "好", count: 120)

        let ok = await controller.sendFriendRequest(message: "  " + long + "  ", token: "tok")

        XCTAssertTrue(ok)
        XCTAssertEqual(controller.relation, .outgoingPending)
        let sent = await friend.sentMessages
        XCTAssertEqual(sent.first??.count, UserCardController.requestMessageLimit)
        let again = await controller.sendFriendRequest(message: "x", token: "tok")
        XCTAssertFalse(again, "已是待处理状态不应重复发送")
    }

    func testSendFriendRequestFailureKeepsRelationNone() async {
        let friend = StubFriendAPI(sendError: NetworkFailure(kind: .forbidden, message: "操作被阻止", statusCode: 403))
        let controller = UserCardController(
            seed: ContactProfileSeed(userID: "u3", username: "carol"), friendAPI: friend, relationAPI: StubRelationAPI()
        )

        let ok = await controller.sendFriendRequest(message: nil, token: "tok")

        XCTAssertFalse(ok)
        XCTAssertEqual(controller.relation, .none)
        XCTAssertNotNil(controller.errorMessage)
        XCTAssertFalse(controller.isSubmitting)
    }

    func testRespondAcceptMakesFriendAndDeclineClearsRelation() async {
        let relation = StubRelationAPI(card: UserCard(
            id: "u2", username: "bob", hasPendingRequest: true, pendingDirection: .incoming
        ))
        let friend = StubFriendAPI(incoming: [
            FriendRequestInfo(
                id: "req-1", requester: AuthUser(id: "u2", username: "bob"),
                addressee: AuthUser(id: "me", username: "me"), status: .pending, isIncoming: true
            ),
        ])
        let accept = UserCardController(seed: ContactProfileSeed(userID: "u2", username: "bob"), friendAPI: friend, relationAPI: relation)
        await accept.load(token: "tok")
        let accepted = await accept.respond(action: .accept, token: "tok")
        XCTAssertTrue(accepted)
        XCTAssertEqual(accept.relation, .friend)

        let decline = UserCardController(seed: ContactProfileSeed(userID: "u2", username: "bob"), friendAPI: friend, relationAPI: relation)
        await decline.load(token: "tok")
        _ = await decline.respond(action: .decline, token: "tok")
        XCTAssertEqual(decline.relation, .none)

        let respondCalls = await friend.responded
        XCTAssertEqual(respondCalls, ["req-1:accept", "req-1:decline"])
    }

    func testRespondWithoutResolvedRequestIsIgnored() async {
        let controller = UserCardController(
            seed: ContactProfileSeed(userID: "u2", username: "bob"), friendAPI: StubFriendAPI(), relationAPI: StubRelationAPI()
        )
        let result = await controller.respond(action: .accept, token: "tok")
        XCTAssertFalse(result)
    }

    func testBlockCallsAPIAndPostsNotice() async {
        let relation = StubRelationAPI()
        let controller = UserCardController(
            seed: ContactProfileSeed(userID: "u4", username: "dave"), friendAPI: StubFriendAPI(), relationAPI: relation
        )

        let ok = await controller.block(token: "tok")

        XCTAssertTrue(ok)
        XCTAssertEqual(controller.noticeMessage, RedCodeL10n.string("contacts_blocked_done"))
        let blocked = await relation.blocked
        XCTAssertEqual(blocked, ["u4"])
        controller.consumeNotice()
        XCTAssertNil(controller.noticeMessage)
    }

    func testBlockFailureAndMissingAPIReportErrors() async {
        let failing = UserCardController(
            seed: ContactProfileSeed(userID: "u4", username: "dave"), friendAPI: StubFriendAPI(),
            relationAPI: StubRelationAPI(blockError: NetworkFailure(kind: .server, message: "失败", statusCode: 500))
        )
        let ok = await failing.block(token: "tok")
        XCTAssertFalse(ok)
        XCTAssertNil(failing.noticeMessage)
        XCTAssertNotNil(failing.errorMessage)

        let unavailable = UserCardController(
            seed: ContactProfileSeed(userID: "u4", username: "dave"), friendAPI: StubFriendAPI(), relationAPI: nil
        )
        let ok2 = await unavailable.block(token: "tok")
        XCTAssertFalse(ok2)
        XCTAssertEqual(unavailable.errorMessage, RedCodeL10n.string("contacts_action_unavailable"))
    }
}

// MARK: - 备注（ContactsController）

@MainActor
final class ContactsRemarkTests: XCTestCase {
    private func makeController(relation: StubRelationAPI?, friends: [FriendInfo]) throws -> (ContactsController, GRDBContactCacheStore) {
        let cache = GRDBContactCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let controller = ContactsController(
            api: StubFriendAPI(friends: friends), cacheStore: cache, relationAPI: relation
        )
        return (controller, cache)
    }

    func testRemarkOverridesNicknameAndClearingRestoresIt() async throws {
        let relation = StubRelationAPI()
        let (controller, cache) = try makeController(
            relation: relation,
            friends: [FriendInfo(id: "f1", user: AuthUser(id: "u2", username: "bob", nickname: "Bob"), remark: "老王")]
        )
        try await controller.refreshContacts(token: "tok")
        XCTAssertEqual(controller.contacts.first?.displayName, "老王")
        XCTAssertEqual(controller.contacts.first?.remark, "老王")

        let saved = try await controller.updateRemark(userID: "u2", remark: "   ", token: "tok")

        XCTAssertNil(saved)
        XCTAssertEqual(controller.contacts.first?.displayName, "Bob")
        XCTAssertEqual(try cache.loadContacts().first?.nickname, "Bob")
        let remarkCalls = await relation.remarkCalls
        XCTAssertEqual(remarkCalls.first?.remark, "")
    }

    func testRemarkIsLimitedTo24CharactersAndUpdatesCache() async throws {
        let relation = StubRelationAPI(remarkEcho: true)
        let (controller, cache) = try makeController(
            relation: relation,
            friends: [FriendInfo(id: "f1", user: AuthUser(id: "u2", username: "bob", nickname: "Bob"))]
        )
        try await controller.refreshContacts(token: "tok")

        let saved = try await controller.updateRemark(
            userID: "u2", remark: String(repeating: "a", count: 40), token: "tok"
        )

        XCTAssertEqual(saved?.count, ContactsController.remarkLimit)
        XCTAssertEqual(controller.contacts.first?.displayName.count, ContactsController.remarkLimit)
        XCTAssertEqual(try cache.loadContacts().first?.nickname?.count, ContactsController.remarkLimit)
    }

    func testRemarkFailureKeepsContactAndRecordsError() async throws {
        let relation = StubRelationAPI(remarkError: NetworkFailure(kind: .server, message: "保存失败", statusCode: 500))
        let (controller, _) = try makeController(
            relation: relation,
            friends: [FriendInfo(id: "f1", user: AuthUser(id: "u2", username: "bob", nickname: "Bob"))]
        )
        try await controller.refreshContacts(token: "tok")

        do {
            _ = try await controller.updateRemark(userID: "u2", remark: "新备注", token: "tok")
            XCTFail("应当抛出错误")
        } catch {
            XCTAssertEqual(controller.contacts.first?.displayName, "Bob")
            XCTAssertNotNil(controller.errorMessage)
        }
    }

    func testRemarkWithoutRelationAPIFailsGracefully() async throws {
        let (controller, _) = try makeController(relation: nil, friends: [])
        do {
            _ = try await controller.updateRemark(userID: "u2", remark: "x", token: "tok")
            XCTFail("应当抛出错误")
        } catch {
            XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("contacts_action_unavailable"))
        }
    }

    func testMakeReportControllerRequiresReportAPI() throws {
        let cache = GRDBContactCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let target = ReportTarget.user(id: "u2", name: "Bob")
        let without = ContactsController(api: StubFriendAPI(), cacheStore: cache)
        XCTAssertNil(without.makeReportController(target: target))
        let with = ContactsController(api: StubFriendAPI(), cacheStore: cache, reportAPI: StubReportAPI())
        XCTAssertEqual(with.makeReportController(target: target)?.target, target)
    }
}

// MARK: - 测试替身

actor StubRelationAPI: FriendRelationAPIService {
    private let card: UserCard?
    private let cardError: Error?
    private let blockError: Error?
    private let remarkError: Error?
    private let remarkEcho: Bool
    private let withdrawError: Error?
    private(set) var cardCalls: [String] = []
    private(set) var blocked: [String] = []
    private(set) var remarkCalls: [(friend: String, remark: String)] = []
    private(set) var withdrawCalls: [String] = []

    init(
        card: UserCard? = nil, cardError: Error? = nil, blockError: Error? = nil, remarkError: Error? = nil,
        remarkEcho: Bool = false, withdrawError: Error? = nil
    ) {
        self.withdrawError = withdrawError
        self.card = card
        self.cardError = cardError
        self.blockError = blockError
        self.remarkError = remarkError
        self.remarkEcho = remarkEcho
    }

    func fetchUserCard(userID: String, token: String) async throws -> UserCard {
        cardCalls.append(userID)
        if let cardError { throw cardError }
        return card ?? UserCard(id: userID, username: userID)
    }

    func updateFriendRemark(friendUserID: String, remark: String?, token: String) async throws -> UpdateFriendRemarkResult {
        remarkCalls.append((friendUserID, remark ?? ""))
        if let remarkError { throw remarkError }
        // 服务端回显规范化后的备注；空串视为清除。
        let normalized = (remark ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        return UpdateFriendRemarkResult(remark: remarkEcho ? normalized : (normalized.isEmpty ? nil : normalized))
    }

    func withdrawFriendRequest(requestID: String, token: String) async throws -> FriendRequestInfo {
        withdrawCalls.append(requestID)
        if let withdrawError { throw withdrawError }
        return FriendRequestInfo(
            id: requestID, requester: AuthUser(id: "me", username: "me"),
            addressee: AuthUser(id: "u2", username: "bob"), status: .withdrawn, isIncoming: false
        )
    }

    func blockUser(userID: String, token: String) async throws {
        if let blockError { throw blockError }
        blocked.append(userID)
    }
}

actor StubFriendAPI: FriendAPIService {
    private let friends: [FriendInfo]
    private let incoming: [FriendRequestInfo]
    private let outgoing: [FriendRequestInfo]
    private let sendError: Error?
    private let respondError: Error?
    private let fetchError: Error?
    private(set) var sentMessages: [String?] = []
    private(set) var responded: [String] = []
    private(set) var fetchCalls: [String] = []

    init(
        friends: [FriendInfo] = [], incoming: [FriendRequestInfo] = [], outgoing: [FriendRequestInfo] = [],
        sendError: Error? = nil, respondError: Error? = nil, fetchError: Error? = nil
    ) {
        self.friends = friends
        self.incoming = incoming
        self.outgoing = outgoing
        self.sendError = sendError
        self.respondError = respondError
        self.fetchError = fetchError
    }

    func searchUsers(keyword: String, limit: Int, token: String) async throws -> [AuthUser] { [] }
    func fetchFriends(token: String) async throws -> [FriendInfo] { friends }

    func sendFriendRequest(targetUserID: String, message: String?, token: String) async throws -> FriendRequestInfo {
        if let sendError { throw sendError }
        sentMessages.append(message)
        return FriendRequestInfo(
            id: "sent", requester: AuthUser(id: "me", username: "me"),
            addressee: AuthUser(id: targetUserID, username: targetUserID), status: .pending
        )
    }

    func fetchFriendRequests(direction: String?, status: String?, token: String) async throws -> [FriendRequestInfo] {
        fetchCalls.append("\(direction ?? "nil"):\(status ?? "nil")")
        if let fetchError { throw fetchError }
        return direction == "outgoing" ? outgoing : incoming
    }

    func respondFriendRequest(requestID: String, action: FriendRequestAction, token: String) async throws -> FriendRequestInfo {
        if let respondError { throw respondError }
        responded.append("\(requestID):\(action.rawValue)")
        return FriendRequestInfo(
            id: requestID, requester: AuthUser(id: "u2", username: "bob"),
            addressee: AuthUser(id: "me", username: "me"),
            status: action == .accept ? .accepted : .declined, isIncoming: true
        )
    }

    func ensurePrivateChat(friendUserID: String, token: String) async throws -> EnsurePrivateChatResult {
        EnsurePrivateChatResult(roomID: "r", roomName: "n", friendID: friendUserID, friendName: "n")
    }

    func deleteFriend(friendUserID: String, token: String) async throws {}
}

actor StubReportAPI: ReportAPIService {
    private let uploadErrors: [String: Error]
    private let submitError: Error?
    private(set) var uploads: [String] = []
    private(set) var submissions: [(type: ReportTargetType, id: String, content: String, keys: [String])] = []

    init(uploadErrors: [String: Error] = [:], submitError: Error? = nil) {
        self.uploadErrors = uploadErrors
        self.submitError = submitError
    }

    func uploadAttachment(_ payload: ReportAttachmentPayload, token: String) async throws -> String {
        uploads.append(payload.fileName)
        if let error = uploadErrors[payload.fileName] { throw error }
        return "key-" + payload.fileName
    }

    func createReport(
        targetType: ReportTargetType, targetID: String, content: String, attachmentKeys: [String], token: String
    ) async throws -> String {
        if let submitError { throw submitError }
        submissions.append((targetType, targetID, content, attachmentKeys))
        return "举报已提交"
    }
}
