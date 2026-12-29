import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

// 011 T047：iOS 全局搜索分段（聊天 / 联系人与群成员 / @用户名 / 消息）、300ms 防抖边输边搜、过期结果丢弃、9 语文案。

private final class NoSearchStore: MessageSearchStore {
    func rebuildIndex(roomNamesByID: [String: String]) throws {}

    func searchMessages(query: String, roomID: String?, messageType: String?, limit: Int, offset: Int) throws -> LocalMessageSearchResponse {
        LocalMessageSearchResponse(
            results: [], stats: LocalMessageSearchStats(totalResults: 0, searchTimeMilliseconds: 0, query: query), hasMore: false
        )
    }
}

@MainActor
private final class SearchRecorder {
    var messageQueries: [String] = []
    var userKeywords: [String] = []
}

@MainActor
final class GlobalSearchSegmentsTests: XCTestCase {
    private let contacts = [
        ContactSummary(userID: "u-ana", username: "ana_lopez", nickname: "Ana López"),
        ContactSummary(userID: "u-bob", username: "bobby", nickname: "Bob", remark: "Ana 同事"),
        {
            var gone = ContactSummary(userID: "u-gone", username: "ana_gone", nickname: "Ana Old")
            gone.accountDeleted = true
            return gone
        }(),
    ]

    private let chats = [
        ChatSummary(roomID: "p-ana", displayName: "Ana López", roomType: .privateChat, lastMessagePreview: "hola", friendUserID: "u-ana"),
        ChatSummary(roomID: "g-qa", displayName: "Grupo QA", roomType: .group, lastMessagePreview: "ana dijo algo"),
        ChatSummary(roomID: "g-ventas", displayName: "Ventas Anáhuac", roomType: .group),
    ]

    private let members = [
        "g-qa": [
            RoomMember(userID: "u-anabel", username: "5255123", nickname: "Anabel"),
            RoomMember(userID: "u-ana", username: "ana_lopez", nickname: "Ana López"),
            RoomMember(userID: "me", username: "me", nickname: "Ana Yo"),
        ],
    ]

    private func results(query: String, directory: [AuthUser] = [], pending: Bool = false) -> V4GlobalSearchResults {
        V4GlobalSearchResults.make(
            query: query, chats: chats, contacts: contacts, groupMembers: members, directory: directory,
            messages: [], messagesHasMore: false, isPending: pending, messageError: nil,
            currentUserID: "me", remarks: ["u-bob": "Ana 同事"]
        )
    }

    func testSegmentsComposition() {
        let directory = [
            AuthUser(id: "u-ana", username: "ana_lopez", nickname: "Ana López"),
            AuthUser(id: "u-new", username: "ana.mx", nickname: "Ana MX"),
            AuthUser(id: "me", username: "ana_me"),
        ]
        let found = results(query: "ana", directory: directory)

        XCTAssertEqual(found.chats.map(\.hit), [.chat(roomID: "p-ana"), .chat(roomID: "g-ventas")],
                       "聊天段按标题匹配（忽略重音），不按最后一条消息摘要")
        XCTAssertEqual(found.people.map(\.hit), [.person(userID: "u-ana"), .person(userID: "u-bob"), .person(userID: "u-anabel")],
                       "联系人段：好友（备注 / 昵称 / 用户名）→ 群成员；排除自己、已注销与重复")
        XCTAssertEqual(found.people.last?.subtitle, RedCodeL10n.format("v4_gs_member_of", "Grupo QA"), "群成员不显示账号")
        XCTAssertEqual(found.people.first?.subtitle, "@ana_lopez")
        XCTAssertEqual(found.usernames.map(\.hit), [.person(userID: "u-ana"), .person(userID: "u-new")],
                       "@用户名段：服务端结果，排除自己")
        XCTAssertEqual(found.person(userID: "u-ana")?.isFriend, true, "服务端结果里的好友按好友处理（点击打开私聊）")
        XCTAssertEqual(found.person(userID: "u-new")?.isFriend, false)
        XCTAssertEqual(found.count(.chats), 2)
        XCTAssertEqual(found.count(.people), 3)
        XCTAssertEqual(found.count(.usernames), 2)
        XCTAssertFalse(found.isEmpty)
    }

    func testAtPrefixSearchesUsernames() {
        let found = results(query: "@bobby")
        XCTAssertEqual(found.people.map(\.hit), [.person(userID: "u-bob")], "@ 前缀按用户名匹配好友")
        XCTAssertTrue(found.chats.isEmpty)
        XCTAssertEqual(ChatSearchSections.directoryKeyword("  @@bobby "), "bobby")
    }

    func testEmptyQueryAndNoMatch() {
        XCTAssertTrue(results(query: "").isEmpty)
        let none = results(query: "zzz")
        XCTAssertTrue(none.isEmpty)
        XCTAssertTrue(results(query: "zzz", pending: true).isPending, "消息 / 用户名搜索未完成时不显示“没有找到结果”")
    }

    // MARK: 防抖与过期结果（共享 GlobalSearchModel）

    private func makeModel(_ recorder: SearchRecorder, userDelay: [String: UInt64] = [:]) -> GlobalSearchModel {
        GlobalSearchModel(
            messages: MessageSearchController(localSearchStore: NoSearchStore()),
            debounce: 50_000_000,
            searchMessages: { recorder.messageQueries.append($0) },
            searchUsers: { keyword in
                recorder.userKeywords.append(keyword)
                if let delay = userDelay[keyword] { try await Task.sleep(nanoseconds: delay) }
                return [AuthUser(id: "id-\(keyword)", username: keyword)]
            }
        )
    }

    func testTypingDebouncesToLastQuery() async {
        XCTAssertEqual(GlobalSearchModel.debounceNanoseconds, 300_000_000, "边输边搜：停顿 300ms")
        let recorder = SearchRecorder()
        let model = makeModel(recorder)
        model.update(query: "a")
        model.update(query: "an")
        model.update(query: "ana")
        await model.waitForPending()

        XCTAssertEqual(recorder.messageQueries, ["ana"], "连续输入只搜最后一次")
        XCTAssertEqual(recorder.userKeywords, ["ana"])
        XCTAssertEqual(model.activeQuery, "ana")
        XCTAssertEqual(model.directoryUsers.map(\.username), ["ana"])
    }

    func testStaleUserResultsAreDiscarded() async throws {
        let recorder = SearchRecorder()
        let model = makeModel(recorder, userDelay: ["old": 400_000_000])
        model.update(query: "old")
        try await Task.sleep(nanoseconds: 120_000_000)
        XCTAssertEqual(recorder.userKeywords, ["old"], "旧关键词的请求已发出")
        model.update(query: "new")
        await model.waitForPending()
        try await Task.sleep(nanoseconds: 450_000_000)

        XCTAssertEqual(model.activeQuery, "new")
        XCTAssertEqual(model.directoryUsers.map(\.username), ["new"], "旧请求晚到不覆盖新结果")
        model.update(query: "")
        XCTAssertEqual(model.activeQuery, "")
        XCTAssertTrue(model.directoryUsers.isEmpty, "清空关键词立即清空结果")
    }

    // MARK: 文案

    func testNewStringsLocalizedInNineLanguages() {
        let keys = [
            "v4_gs_title", "v4_gs_placeholder", "v4_gs_seg_chats", "v4_gs_seg_people", "v4_gs_seg_usernames",
            "v4_gs_seg_messages", "v4_gs_blank_title", "v4_gs_blank_text", "v4_gs_none_title", "v4_gs_none_text",
            "v4_gs_empty_chats", "v4_gs_empty_people", "v4_gs_empty_usernames", "v4_gs_empty_messages",
            "v4_gs_seg_empty_text", "v4_gs_member_of",
        ]
        XCTAssertEqual(AppLanguage.allCases.count, 9)
        for key in keys {
            for language in AppLanguage.allCases {
                XCTAssertNotEqual(RedCodeL10n.string(key, language: language), key, "\(key) \(language)")
            }
        }
        XCTAssertEqual(RedCodeL10n.string("v4_gs_seg_usernames", language: .simplifiedChinese), "@用户名")
        XCTAssertEqual(RedCodeL10n.format("v4_gs_none_text", "x", language: .spanish), "No hay nada relacionado con «x». Prueba con otra palabra.")
        for segment in V4GlobalSearchSegment.allCases {
            XCTAssertFalse(segment.title.hasPrefix("v4_gs_"), "\(segment)")
            XCTAssertFalse(segment.emptyTitle.hasPrefix("v4_gs_"), "\(segment)")
        }
    }
}
