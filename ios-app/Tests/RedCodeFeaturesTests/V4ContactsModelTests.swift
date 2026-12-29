import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// v4 联系人（011 T028）纯逻辑与控制器：搜索、分组排序、隐私显示规则矩阵、40303 提示映射、旧服务端降级、添加好友输入。
@MainActor
final class V4ContactsModelTests: XCTestCase {
    override func setUp() async throws {
        RedCodeL10n.override = nil
    }

    // MARK: - 搜索

    private let contacts = [
        ContactSummary(userID: "u-ana", username: "525512349876", nickname: "Ana López", remark: "VIP · Ciudad"),
        ContactSummary(userID: "u-miguel", username: "525533441200", nickname: "miguel", remark: "老客户"),
        ContactSummary(userID: "u-wang", username: "525586866868", nickname: "王小明"),
        ContactSummary(userID: "u-zoe", username: "525545456767", nickname: "Zoé"),
        ContactSummary(userID: "u-num", username: "525500001111", nickname: "123 Tienda"),
    ]

    func testSearchMatchesRemarkNicknameAndUsername() {
        let ids = { (query: String) in V4ContactSearch.filter(self.contacts, query: query).map(\.userID) }
        XCTAssertEqual(ids("vip"), ["u-ana"], "备注")
        XCTAssertEqual(ids("lopez"), ["u-ana"], "设了备注也能按原昵称搜，忽略重音")
        XCTAssertEqual(ids("ZOE"), ["u-zoe"], "忽略大小写与重音")
        XCTAssertEqual(ids("@52553344"), ["u-miguel"], "用户名可带 @")
        XCTAssertEqual(ids("老客户"), ["u-miguel"])
        XCTAssertEqual(ids("  "), contacts.map(\.userID), "空关键字返回全部")
        XCTAssertEqual(ids("nadie"), [])
    }

    // MARK: - 分组与排序

    func testSectionsUseRemarkFirstLetterPinyinAndHashLast() {
        let sections = ContactDirectory.sections(for: contacts)
        XCTAssertEqual(sections.map(\.letter), ["L", "V", "W", "Z", "#"])
        // 备注“老客户”→ lao → L；“VIP · Ciudad”按备注归 V（不按原昵称 A）。
        XCTAssertEqual(sections.first { $0.letter == "L" }?.contacts.map(\.userID), ["u-miguel"])
        XCTAssertEqual(sections.first { $0.letter == "V" }?.contacts.map(\.userID), ["u-ana"])
        XCTAssertEqual(sections.last?.contacts.map(\.userID), ["u-num"])
    }

    func testSectionSortingWithinLetterIsByLatinName() {
        let list = [
            ContactSummary(userID: "3", username: "c", nickname: "Carlos Ruiz"),
            ContactSummary(userID: "1", username: "a", nickname: "carla"),
            ContactSummary(userID: "2", username: "b", nickname: "Cami"),
        ]
        XCTAssertEqual(ContactDirectory.sections(for: list).first?.contacts.map(\.userID), ["2", "1", "3"])
    }

    func testRowModelShowsRemarkWithOriginalNameAndStatus() {
        let now = Date(timeIntervalSince1970: 1_800_000_000)
        let ana = V4ContactRowModel(contact: contacts[0], presence: UserPresence(userID: "u-ana", online: true), now: now)
        XCTAssertEqual(ana.title, "VIP · Ciudad")
        XCTAssertEqual(ana.originalName, "Ana López")
        XCTAssertEqual(ana.status, RedCodeL10n.string("presence_online"))
        XCTAssertTrue(ana.online)

        let zoe = V4ContactRowModel(contact: contacts[3], presence: nil, now: now)
        XCTAssertEqual(zoe.title, "Zoé")
        XCTAssertNil(zoe.originalName)
        XCTAssertNil(zoe.status, "没有在线状态数据时不显示副标题")
        XCTAssertFalse(zoe.online)
    }

    // MARK: - 隐私显示规则矩阵（最后在线 / 手机号 × 所有人 / 联系人 / 没有人 × 是否好友）

    func testPrivacyMatrixForLastSeenAndPhone() async {
        let now = Date(timeIntervalSince1970: 1_800_000_000)
        for visibility in PrivacyServer.Visibility.allCases {
            for isFriend in [true, false] {
                let label = "\(visibility) / 好友=\(isFriend)"
                let server = PrivacyServer(
                    lastSeenVisibility: visibility,
                    phoneVisibility: visibility,
                    isFriend: isFriend,
                    lastSeenAt: now.addingTimeInterval(-5 * 60)
                )
                let shouldSee = visibility == .everyone || (visibility == .contacts && isFriend)

                // 最后在线：可见时精确时间，否则服务端给的模糊档位（5 分钟前 → recently）。
                let presence = server.presence(now: now)
                let lastSeen = V4LastSeen(presence: presence, now: now)
                XCTAssertEqual(
                    lastSeen?.text,
                    shouldSee ? RedCodeL10n.format("presence_last_seen_minutes", 5) : RedCodeL10n.string("presence_last_seen_recently"),
                    label
                )

                // 手机号：好友走 `/users/{id}`，非好友走搜索结果；隐藏时客户端不显示手机号行。
                let card = await server.loadedCard(viaSearch: !isFriend)
                XCTAssertEqual(card.relation, isFriend ? .friend : .none, label)
                XCTAssertEqual(card.visiblePhone, shouldSee ? "+52 55 1234 9876" : nil, label)
            }
        }
    }

    func testPresenceBucketsMapToCoarseTexts() {
        let now = Date()
        let expected = [
            "recently": "presence_last_seen_recently",
            "within_week": "presence_last_seen_within_week",
            "within_month": "presence_last_seen_within_month",
            "long_ago": "presence_last_seen_long_ago",
        ]
        for (bucket, key) in expected {
            let presence = UserPresence(userID: "u", online: false, lastSeenAt: nil, lastSeenBucket: bucket)
            XCTAssertEqual(V4LastSeen(presence: presence, now: now)?.text, RedCodeL10n.string(key), bucket)
        }
        // 以后服务端新增的未知档位按“很久以前”兜底。
        let unknown = UserPresence(userID: "u", online: false, lastSeenAt: nil, lastSeenBucket: "someday")
        XCTAssertEqual(V4LastSeen(presence: unknown, now: now)?.text, RedCodeL10n.string("presence_last_seen_long_ago"))
        XCTAssertNil(V4LastSeen(presence: nil, now: now), "服务端没返回该用户：不显示")
    }

    func testPresenceDecodesOptionalBucket() throws {
        let hidden = try JSONDecoder().decode(
            UserPresence.self,
            from: Data(#"{"user_id":"u","online":false,"last_seen_at":null,"last_seen_bucket":"within_week"}"#.utf8)
        )
        XCTAssertEqual(hidden.lastSeenBucket, "within_week")
        XCTAssertNil(hidden.lastSeenAt)
        // v3 服务端：没有该字段。
        let legacy = try JSONDecoder().decode(
            UserPresence.self,
            from: Data(#"{"user_id":"u","online":false,"last_seen_at":"2026-11-20T10:00:00Z"}"#.utf8)
        )
        XCTAssertNil(legacy.lastSeenBucket)
        XCTAssertNotNil(legacy.lastSeenAt)
    }

    func testUserDecodesOptionalPhone() throws {
        let withPhone = try JSONDecoder().decode(
            AuthUser.self, from: Data(#"{"id":"u","username":"525512349876","phone":"525512349876"}"#.utf8)
        )
        XCTAssertEqual(withPhone.phone, "525512349876")
        let legacy = try JSONDecoder().decode(AuthUser.self, from: Data(#"{"id":"u","username":"525512349876"}"#.utf8))
        XCTAssertNil(legacy.phone, "v3 服务端不返回 phone：不显示手机号")
    }

    // MARK: - 旧服务端降级

    func testLegacyServerHidesPrivacyElements() async {
        // v3：`GET /users/{id}` 404（或无 phone 字段），名片照常；在线状态没有档位、也没有最后在线时间时按 v3 显示“很久以前”。
        let server = PrivacyServer(lastSeenVisibility: .everyone, phoneVisibility: .everyone, isFriend: true, lastSeenAt: nil, legacy: true)
        let card = await server.loadedCard(viaSearch: false)
        XCTAssertEqual(card.relation, .friend)
        XCTAssertNil(card.detailPhone)
        XCTAssertNil(card.visiblePhone)
        XCTAssertNil(card.errorMessage, "资料接口失败不影响名片")
        XCTAssertEqual(
            V4LastSeen(presence: UserPresence(userID: "u", online: false), now: Date())?.text,
            RedCodeL10n.string("presence_last_seen_long_ago")
        )
    }

    func testControllerWithoutPrivacyAPIDoesNotShowPhone() async {
        // 测试替身 / 旧装配没有资料接口：不请求、不显示。
        let controller = UserCardController(
            seed: ContactProfileSeed(userID: "u2", username: "525512349876", assumeFriend: true),
            friendAPI: StubFriendAPI(),
            relationAPI: StubRelationAPI(card: UserCard(id: "u2", username: "525512349876", isFriend: true))
        )
        await controller.load(token: "t")
        XCTAssertEqual(controller.relation, .friend)
        XCTAssertNil(controller.visiblePhone)
    }

    // MARK: - 40303

    func testFriendRequestPolicyRejectionMapsToLocalizedMessage() {
        for serverText in ["对方的隐私设置不允许添加好友", "La configuración de privacidad de este usuario no permite agregarlo como amigo"] {
            let failure = NetworkFailure(kind: .forbidden, message: serverText, statusCode: 403, serverCode: 40303)
            XCTAssertTrue(failure.isFriendRequestPolicyRejected)
            XCTAssertTrue(RedCodeUserText.isFriendRequestPolicyRejected(failure))
            XCTAssertEqual(RedCodeUserText.message(for: failure), RedCodeL10n.string("v4_contacts_request_privacy_rejected"))
        }
        // 其它 403 不受影响。
        let other = NetworkFailure(kind: .forbidden, message: "x", statusCode: 403, serverCode: 40305)
        XCTAssertFalse(other.isFriendRequestPolicyRejected)
        XCTAssertNotEqual(RedCodeUserText.message(for: other), RedCodeL10n.string("v4_contacts_request_privacy_rejected"))
        for language in AppLanguage.allCases {
            XCTAssertFalse(RedCodeL10n.string("v4_contacts_request_privacy_rejected", language: language).isEmpty, "\(language)")
        }
    }

    func testProfileRequestRejectedByPrivacyDisablesAdd() async {
        let server = PrivacyServer(lastSeenVisibility: .everyone, phoneVisibility: .everyone, isFriend: false, lastSeenAt: nil, acceptsRequests: false)
        let card = await server.loadedCard(viaSearch: true)
        XCTAssertTrue(card.canSendFriendRequest)
        let sent = await card.sendFriendRequest(message: "Hola", token: "t")
        XCTAssertFalse(sent)
        XCTAssertTrue(card.isFriendRequestRejectedByPrivacy)
        XCTAssertFalse(card.canSendFriendRequest)
        XCTAssertEqual(card.relation, .none)
        XCTAssertEqual(card.errorMessage, RedCodeL10n.string("v4_contacts_request_privacy_rejected"))
    }

    func testAddFriendControllerRecordsPrivacyRejection() async {
        let api = StubFriendAPI(sendError: NetworkFailure(kind: .forbidden, message: "x", statusCode: 403, serverCode: 40303))
        let controller = AddFriendController(api: api)
        do {
            _ = try await controller.sendFriendRequest(targetUserID: "u-pedro", message: nil, token: "t")
            XCTFail("应抛出")
        } catch {}
        XCTAssertEqual(controller.privacyRejectedUserIDs, ["u-pedro"])
        XCTAssertTrue(controller.sentUserIDs.isEmpty)
        XCTAssertEqual(
            V4AddFriendCardState.resolve(isFriend: false, sent: false, rejected: true, incoming: false),
            .privacyRejected
        )

        let ok = AddFriendController(api: StubFriendAPI())
        _ = try? await ok.sendFriendRequest(targetUserID: "u-luis", message: "Hola", token: "t")
        XCTAssertEqual(ok.sentUserIDs, ["u-luis"])
        XCTAssertTrue(ok.privacyRejectedUserIDs.isEmpty)
    }

    func testAddFriendCardStatePriority() {
        XCTAssertEqual(V4AddFriendCardState.resolve(isFriend: true, sent: true, rejected: true, incoming: true), .friend)
        XCTAssertEqual(V4AddFriendCardState.resolve(isFriend: false, sent: true, rejected: false, incoming: true), .sent)
        XCTAssertEqual(V4AddFriendCardState.resolve(isFriend: false, sent: false, rejected: false, incoming: true), .incoming)
        XCTAssertEqual(V4AddFriendCardState.resolve(isFriend: false, sent: false, rejected: false, incoming: false), .add)
    }

    func testDiscoverableByPhoneOffHidesUserFromPhoneSearch() async throws {
        let hidden = PrivacyServer(lastSeenVisibility: .everyone, phoneVisibility: .everyone, isFriend: false, lastSeenAt: nil, discoverableByPhone: false)
        let keyword = try XCTUnwrap(try? V4AddFriendQuery.keyword(mode: .phone, input: "55 1234 9876", rule: nil, selfAccount: nil).get())
        XCTAssertEqual(keyword, "525512349876")
        let byPhone = try await hidden.searchUsers(keyword: keyword, limit: 20, token: "t")
        XCTAssertTrue(byPhone.isEmpty, "关闭“通过手机号找到我”时按号码搜不到")
        let visible = PrivacyServer(lastSeenVisibility: .everyone, phoneVisibility: .everyone, isFriend: false, lastSeenAt: nil)
        let found = try await visible.searchUsers(keyword: keyword, limit: 20, token: "t")
        XCTAssertEqual(found.map(\.id), ["u-ana"])
    }

    // MARK: - 添加好友输入

    func testAddFriendKeywordRules() {
        func keyword(_ mode: V4AddFriendMode, _ input: String, rule: AccountPhoneRule? = nil, me: String? = "525500000000") -> Result<String, V4AddFriendQuery.InputError> {
            V4AddFriendQuery.keyword(mode: mode, input: input, rule: rule, selfAccount: me)
        }
        XCTAssertEqual(keyword(.phone, "55 9876 1234"), .success("525598761234"))
        XCTAssertEqual(keyword(.phone, "+52 55 9876 1234"), .success("525598761234"), "粘贴带区号的完整号码")
        XCTAssertEqual(keyword(.phone, ""), .failure(.emptyPhone))
        XCTAssertEqual(keyword(.phone, "55 98"), .failure(.phoneLength(expected: 10, actual: 4)))
        XCTAssertEqual(keyword(.phone, "5500000000"), .failure(.selfAccount))
        XCTAssertEqual(
            keyword(.phone, "612345678", rule: AccountPhoneRule(countryCode: "34", localLength: 9)),
            .success("34612345678"),
            "按服务端下发的账号规则"
        )
        XCTAssertEqual(keyword(.username, " @525512349876 "), .success("525512349876"))
        XCTAssertEqual(keyword(.username, "@"), .failure(.emptyUsername))
        XCTAssertFalse(V4AddFriendQuery.InputError.phoneLength(expected: 10, actual: 4).message.isEmpty)
    }

    func testFormatters() {
        XCTAssertEqual(V4AddFriendQuery.formatLocal("5598761234"), "55 9876 1234")
        XCTAssertEqual(V4AddFriendQuery.formatLocal("559"), "55 9")
        XCTAssertEqual(V4AddFriendQuery.formatLocal("5"), "5")
        XCTAssertEqual(V4PhoneFormatter.display("525512349876"), "+52 55 1234 9876")
        XCTAssertEqual(V4PhoneFormatter.display("8613800001111"), "+8613800001111")
        XCTAssertEqual(V4PhoneFormatter.display("+52 55 1234 9876"), "+52 55 1234 9876")
        XCTAssertNil(V4PhoneFormatter.display("  "))
        XCTAssertNil(V4PhoneFormatter.display(nil))

        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "UTC")!
        let now = ISO8601DateFormatter().date(from: "2026-11-20T10:00:00Z")!
        XCTAssertEqual(V4BlockedDate.display("2026-11-12T08:00:00.123Z", now: now, calendar: calendar), "11-12")
        XCTAssertEqual(V4BlockedDate.display("2025-10-28T08:00:00Z", now: now, calendar: calendar), "2025-10-28")
        XCTAssertNil(V4BlockedDate.display("ayer", now: now, calendar: calendar))
        XCTAssertNil(V4BlockedDate.display(nil, now: now, calendar: calendar))
    }

    // MARK: - 好友申请状态

    func testFriendRequestTail() {
        func request(_ incoming: Bool, _ status: FriendRequestStatus) -> FriendRequestInfo {
            FriendRequestInfo(
                id: "r", requester: AuthUser(id: incoming ? "u2" : "me", username: "a"),
                addressee: AuthUser(id: incoming ? "me" : "u2", username: "b"), status: status, isIncoming: incoming
            )
        }
        XCTAssertEqual(V4FriendRequestTail.resolve(request(true, .pending), canWithdraw: true), .respond)
        XCTAssertEqual(V4FriendRequestTail.resolve(request(false, .pending), canWithdraw: true), .waiting(canWithdraw: true))
        XCTAssertEqual(V4FriendRequestTail.resolve(request(false, .pending), canWithdraw: false), .waiting(canWithdraw: false))
        XCTAssertEqual(V4FriendRequestTail.resolve(request(true, .accepted), canWithdraw: true), .status(key: "v4_contacts_request_added", positive: true))
        XCTAssertEqual(V4FriendRequestTail.resolve(request(false, .accepted), canWithdraw: true), .status(key: "contacts_request_status_accepted", positive: true))
        XCTAssertEqual(V4FriendRequestTail.resolve(request(true, .declined), canWithdraw: true), .status(key: "contacts_request_declined", positive: false))
        XCTAssertEqual(V4FriendRequestTail.resolve(request(false, .withdrawn), canWithdraw: true), .status(key: "contacts_request_status_withdrawn", positive: false))
    }

    // MARK: - 黑名单状态

    func testBlockAndUnblockToggleProfileState() async {
        let server = PrivacyServer(lastSeenVisibility: .everyone, phoneVisibility: .everyone, isFriend: false, lastSeenAt: nil)
        let card = UserCardController(
            seed: ContactProfileSeed(userID: "u-ana", username: "525512349876", knownBlocked: true),
            friendAPI: server, relationAPI: server, privacyAPI: server
        )
        XCTAssertTrue(card.isBlocked)
        let unblocked1 = await card.unblock(token: "t")
        XCTAssertTrue(unblocked1)
        XCTAssertFalse(card.isBlocked)
        XCTAssertEqual(card.noticeMessage, RedCodeL10n.string("v4_contacts_unblocked_done"))
        let blocked = await card.block(token: "t")
        XCTAssertTrue(blocked)
        XCTAssertTrue(card.isBlocked)
        let unblocked = await server.unblockedIDs
        XCTAssertEqual(unblocked, ["u-ana"])
    }
}

/// 按 011 契约实现隐私规则的假服务端（`services/user_settings.rs` 的 `visible_to` 与各生效点）：
/// 手机号只在可见时出现在 `/users/{id}`（仅好友）与 `/users/search`；最后在线不可见时给模糊档位；
/// 加我方式“没有人”时好友申请 403 / 40303；关闭“通过手机号找到我”时纯数字关键字搜不到。
/// `legacy = true` 模拟 v3 服务端：`/users/{id}` 404、没有 phone / 档位字段。
actor PrivacyServer: FriendAPIService, FriendRelationAPIService, UserPrivacyAPIService {
    enum Visibility: Int, CaseIterable, Sendable {
        case everyone = 0
        case contacts = 1
        case nobody = 2
    }

    nonisolated let lastSeenVisibility: Visibility
    nonisolated let phoneVisibility: Visibility
    nonisolated let isFriend: Bool
    nonisolated let lastSeenAt: Date?
    nonisolated let legacy: Bool
    nonisolated let acceptsRequests: Bool
    nonisolated let discoverableByPhone: Bool
    private(set) var unblockedIDs: [String] = []

    static let user = AuthUser(id: "u-ana", username: "525512349876", nickname: "Ana López")

    init(
        lastSeenVisibility: Visibility, phoneVisibility: Visibility, isFriend: Bool, lastSeenAt: Date?,
        legacy: Bool = false, acceptsRequests: Bool = true, discoverableByPhone: Bool = true
    ) {
        self.lastSeenVisibility = lastSeenVisibility
        self.phoneVisibility = phoneVisibility
        self.isFriend = isFriend
        self.lastSeenAt = lastSeenAt
        self.legacy = legacy
        self.acceptsRequests = acceptsRequests
        self.discoverableByPhone = discoverableByPhone
    }

    nonisolated func visible(_ visibility: Visibility) -> Bool {
        switch visibility {
        case .everyone: true
        case .contacts: isFriend
        case .nobody: false
        }
    }

    private var visiblePhone: String? {
        legacy || !visible(phoneVisibility) ? nil : Self.user.username
    }

    /// `POST /users/presence` 里对方的那一项（假设同群可见，非好友也会返回）。
    nonisolated func presence(now: Date) -> UserPresence {
        if legacy || visible(lastSeenVisibility) {
            return UserPresence(userID: Self.user.id, online: false, lastSeenAt: lastSeenAt)
        }
        // 服务端 `last_seen_bucket`：3 天内 recently。
        return UserPresence(userID: Self.user.id, online: false, lastSeenAt: nil, lastSeenBucket: "recently")
    }

    /// 资料页控制器加载完成：好友从联系人进入，非好友从搜索结果进入（带搜索结果里的 phone）。
    @MainActor
    func loadedCard(viaSearch: Bool) async -> UserCardController {
        var searchPhone: String?
        if viaSearch {
            searchPhone = try? await searchUsers(keyword: Self.user.username, limit: 20, token: "t").first?.phone
        }
        let card = UserCardController(
            seed: ContactProfileSeed(
                userID: Self.user.id, username: Self.user.username, nickname: Self.user.nickname,
                assumeFriend: !viaSearch, phone: searchPhone
            ),
            friendAPI: self, relationAPI: self, privacyAPI: self
        )
        await card.load(token: "t")
        return card
    }

    // MARK: FriendAPIService

    func searchUsers(keyword: String, limit: Int, token: String) async throws -> [AuthUser] {
        let digits = keyword.filter { !"+ -()".contains($0) }
        let byPhone = !digits.isEmpty && digits.allSatisfy(\.isNumber)
        if byPhone && !discoverableByPhone { return [] }
        guard Self.user.username.contains(keyword) else { return [] }
        let u = Self.user
        return [AuthUser(id: u.id, username: u.username, nickname: u.nickname, phone: visiblePhone)]
    }

    func fetchFriends(token: String) async throws -> [FriendInfo] {
        isFriend ? [FriendInfo(id: "f", user: Self.user)] : []
    }

    func sendFriendRequest(targetUserID: String, message: String?, token: String) async throws -> FriendRequestInfo {
        guard acceptsRequests else {
            throw NetworkFailure(kind: .forbidden, message: "对方的隐私设置不允许添加好友", statusCode: 403, serverCode: 40303)
        }
        return FriendRequestInfo(id: "req", requester: AuthUser(id: "me", username: "me"), addressee: Self.user, status: .pending)
    }

    func fetchFriendRequests(direction: String?, status: String?, token: String) async throws -> [FriendRequestInfo] { [] }

    func respondFriendRequest(requestID: String, action: FriendRequestAction, token: String) async throws -> FriendRequestInfo {
        FriendRequestInfo(id: requestID, requester: Self.user, addressee: AuthUser(id: "me", username: "me"), status: .accepted, isIncoming: true)
    }

    func ensurePrivateChat(friendUserID: String, token: String) async throws -> EnsurePrivateChatResult {
        EnsurePrivateChatResult(roomID: "r", roomName: "n", friendID: friendUserID, friendName: "n")
    }

    func deleteFriend(friendUserID: String, token: String) async throws {}

    // MARK: FriendRelationAPIService

    func fetchUserCard(userID: String, token: String) async throws -> UserCard {
        UserCard(id: userID, nickname: Self.user.nickname, username: Self.user.username, isFriend: isFriend)
    }

    func updateFriendRemark(friendUserID: String, remark: String?, token: String) async throws -> UpdateFriendRemarkResult {
        UpdateFriendRemarkResult(remark: remark)
    }

    func withdrawFriendRequest(requestID: String, token: String) async throws -> FriendRequestInfo {
        FriendRequestInfo(id: requestID, requester: AuthUser(id: "me", username: "me"), addressee: Self.user, status: .withdrawn)
    }

    func blockUser(userID: String, token: String) async throws {}

    // MARK: UserPrivacyAPIService

    func fetchUserDetail(userID: String, token: String) async throws -> AuthUser {
        if legacy { throw NetworkFailure(kind: .notFound, message: "Not Found", statusCode: 404) }
        // `/users/{id}` 只给本人或好友。
        guard isFriend else { throw NetworkFailure(kind: .forbidden, message: "只能查看自己或好友的个人资料", statusCode: 403) }
        let u = Self.user
        return AuthUser(id: u.id, username: u.username, nickname: u.nickname, phone: visiblePhone)
    }

    func unblockUser(userID: String, token: String) async throws {
        unblockedIDs.append(userID)
    }
}
