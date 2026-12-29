import XCTest
@testable import RedCodeFeatures
import RedCodeNetworking

/// D13 群聊 @成员：候选筛选、插入格式、高亮匹配、私聊不触发、键盘选择。
final class GroupMentionTests: XCTestCase {
    private let me = "me"

    private func member(_ id: String, _ username: String, _ nickname: String? = nil, role: String = "member") -> RoomMember {
        RoomMember(userID: id, username: username, nickname: nickname, role: role)
    }

    private var roster: [RoomMember] {
        [
            member("me", "myself", "我自己", role: "owner"),
            member("u1", "alice", "Alice Wong"),
            member("u2", "bob_li", "李波"),
            member("u3", "carol", nil),
            member("u4", "dave", "Alicia"),
        ]
    }

    // MARK: 候选筛选

    func testEmptyKeywordListsEveryoneExceptSelfInOrder() {
        let result = GroupMention.candidates(members: roster, keyword: "", currentUserID: me)
        XCTAssertEqual(result.map(\.member.userID), ["u1", "u2", "u3", "u4"])
    }

    func testFiltersByNicknameOrUsernameCaseInsensitive() {
        XCTAssertEqual(GroupMention.candidates(members: roster, keyword: "ALI", currentUserID: me).map(\.member.userID), ["u1", "u4"])
        XCTAssertEqual(GroupMention.candidates(members: roster, keyword: "李", currentUserID: me).map(\.member.userID), ["u2"])
        XCTAssertEqual(GroupMention.candidates(members: roster, keyword: "bob", currentUserID: me).map(\.member.userID), ["u2"])
        XCTAssertTrue(GroupMention.candidates(members: roster, keyword: "zzz", currentUserID: me).isEmpty)
    }

    func testPrefixMatchesRankBeforeContainsMatches() {
        let members = [member("a", "xbob"), member("b", "bobby"), member("c", "zed", "my bob")]
        let result = GroupMention.candidates(members: members, keyword: "bob", currentUserID: me)
        XCTAssertEqual(result.map(\.member.userID), ["b", "a", "c"])
    }

    func testExcludesSelfAndLimitsCount() {
        let many = (0..<80).map { member("id\($0)", "user\($0)") } + [member("me", "user_me")]
        let result = GroupMention.candidates(members: many, keyword: "user", currentUserID: me)
        XCTAssertEqual(result.count, GroupMention.maxCandidates)
        XCTAssertFalse(result.contains { $0.member.userID == me })
        XCTAssertEqual(GroupMention.candidates(members: many, keyword: "", currentUserID: me, limit: 3).count, 3)
    }

    func testMembersWithoutServerRecognizableTokenAreSkipped() {
        // username 置空（成员资料受限）且昵称含空格：服务端无法按 @ 识别，不进候选。
        let hidden = member("h1", "", "Zhang San")
        // username 置空但昵称是单个 token：用昵称。
        let nicknameOnly = member("h2", "", "小明")
        // username 含服务端不当作 token 字符的符号（点号）：不能插入。
        let dotted = member("h3", "a.b", nil)
        let result = GroupMention.candidates(members: [hidden, nicknameOnly, dotted], keyword: "", currentUserID: me)
        XCTAssertEqual(result.map(\.member.userID), ["h2"])
        XCTAssertEqual(result.first?.token, "小明")
    }

    func testCandidateTitleAndSubtitle() throws {
        let candidates = GroupMention.candidates(members: roster, keyword: "alice", currentUserID: me)
        let first = try XCTUnwrap(candidates.first)
        XCTAssertEqual(first.title, "Alice Wong")
        XCTAssertEqual(first.subtitle, "@alice")
        let noNick = try XCTUnwrap(GroupMention.candidates(members: roster, keyword: "carol", currentUserID: me).first)
        XCTAssertEqual(noNick.title, "carol")
    }

    // MARK: 触发与私聊

    func testPendingQueryFollowsServerTokenRules() throws {
        XCTAssertNil(GroupMention.pendingQuery(in: "hello"))
        XCTAssertNil(GroupMention.pendingQuery(in: "@alice 你好"), "已有空格，@ 已结束")
        XCTAssertNil(GroupMention.pendingQuery(in: "me@alice"), "邮箱样式不算")
        XCTAssertNil(GroupMention.pendingQuery(in: "x.@al"))
        let bare = try XCTUnwrap(GroupMention.pendingQuery(in: "hi @"))
        XCTAssertEqual(bare.keyword, "")
        let partial = "你好@Ali"
        let query = try XCTUnwrap(GroupMention.pendingQuery(in: partial))
        XCTAssertEqual(query.keyword, "ali")
        XCTAssertEqual(String(partial[query.range]), "@Ali")
    }

    func testPrivateChatNeverTriggersSuggestions() {
        let result = GroupMention.suggestions(text: "@", members: roster, currentUserID: me, isGroup: false, canMentionAll: true)
        XCTAssertNil(result)
    }

    func testGroupSuggestionsIncludeAllRowOnlyWhenPermittedAndKeywordFits() throws {
        let manager = try XCTUnwrap(
            GroupMention.suggestions(text: "@", members: roster, currentUserID: me, isGroup: true, canMentionAll: true)
        )
        XCTAssertEqual(manager.rows.first, .all)
        XCTAssertEqual(manager.rows.count, 5)

        let plain = try XCTUnwrap(
            GroupMention.suggestions(text: "@", members: roster, currentUserID: me, isGroup: true, canMentionAll: false)
        )
        XCTAssertFalse(plain.rows.contains(.all))

        let filtered = try XCTUnwrap(
            GroupMention.suggestions(text: "@al", members: roster, currentUserID: me, isGroup: true, canMentionAll: true)
        )
        XCTAssertTrue(filtered.rows.contains(.all), "al 是 all 的前缀")
        let bobOnly = try XCTUnwrap(
            GroupMention.suggestions(text: "@bob", members: roster, currentUserID: me, isGroup: true, canMentionAll: true)
        )
        XCTAssertFalse(bobOnly.rows.contains(.all))

        XCTAssertNil(GroupMention.suggestions(text: "@zzz", members: roster, currentUserID: me, isGroup: true, canMentionAll: false))
        XCTAssertNil(GroupMention.suggestions(text: "没有艾特", members: roster, currentUserID: me, isGroup: true, canMentionAll: true))
    }

    // MARK: 插入格式

    func testInsertsAtUsernameWithTrailingSpace() throws {
        let text = "你好 @Ali"
        let suggestions = try XCTUnwrap(
            GroupMention.suggestions(text: text, members: roster, currentUserID: me, isGroup: true, canMentionAll: false)
        )
        guard case let .member(candidate) = suggestions.rows[0] else { return XCTFail("expected member row") }
        XCTAssertEqual(candidate.member.userID, "u1")
        XCTAssertEqual(GroupMention.apply(.member(candidate), to: text, suggestions: suggestions), "你好 @alice ")
    }

    func testInsertedTextYieldsExactlyTheUsernameTokenPerServerRules() throws {
        // 期望值来自服务端口径向量表（见下），不用 Swift 自己的切分器验证自己：
        // 插入的 `@bob_li ` 按 Rust scan_mention_tokens 推算是 ["bob_li"]。
        let suggestions = try XCTUnwrap(
            GroupMention.suggestions(text: "@李", members: roster, currentUserID: me, isGroup: true, canMentionAll: false)
        )
        guard case let .member(candidate) = suggestions.rows[0] else { return XCTFail("expected member row") }
        let text = GroupMention.apply(.member(candidate), to: "@李", suggestions: suggestions)
        XCTAssertEqual(text, "@bob_li ")
        XCTAssertEqual(Self.serverTokens["@bob_li "], ["bob_li"])
        XCTAssertEqual(MentionAll.scannedTokens(in: text), Self.serverTokens["@bob_li "])
    }

    // MARK: 服务端口径向量

    /// 输入 -> 期望 token 序列。逐条按 `api/src/services/push.rs` 推算：
    /// `scan_mention_tokens` 逐个 Rust `char` 扫描，`is_mention_char` = ASCII 字母数字 / `_` / `-`，
    /// 或非 ASCII 的 `char::is_alphanumeric`（Alphabetic 或 Nd/Nl/No）；`@` 前是 ASCII 字母数字或 `_ . + -` 时跳过；
    /// token 转小写。天城文 virama U+094D、组合重音 U+0301、VS16 U+FE0F、keycap U+20E3 都不是 token 字符。
    /// 与 Android `MentionAllTest` 的口径一致（`@नमस्ते` 只到 `नमस`，`हिंदी` / `कमल` / `तेज१२` 整体）。
    static let serverTokens: [String: [String]] = [
        "hi @alice": ["alice"],
        "@Alice_01-x": ["alice_01-x"],
        "@bob_li ": ["bob_li"],
        "@李波 你好": ["李波"],
        "你好@bob": ["bob"],
        "(@a)": ["a"],
        "@bob，你好": ["bob"],
        "@Zhang San": ["zhang"],
        // 天城文：virama 切断，元音符号与数字不切断。
        "@\u{0928}\u{092E}\u{0938}\u{094D}\u{0924}\u{0947}": ["\u{0928}\u{092E}\u{0938}"],
        "@\u{0939}\u{093F}\u{0902}\u{0926}\u{0940}": ["\u{0939}\u{093F}\u{0902}\u{0926}\u{0940}"],
        "@\u{0915}\u{092E}\u{0932}": ["\u{0915}\u{092E}\u{0932}"],
        "@\u{0924}\u{0947}\u{091C}\u{0967}\u{0968}": ["\u{0924}\u{0947}\u{091C}\u{0967}\u{0968}"],
        // e + 组合重音：重音不是 Alphabetic，token 止于 e（Character 级判定会把整簇算进去）。
        "@e\u{0301}x": ["e"],
        // keycap：1 + VS16 + U+20E3，只剩 1。
        "@1\u{FE0F}\u{20E3}": ["1"],
        // 全角字母是 Alphabetic，小写后仍是全角。
        "@\u{FF21}\u{FF42}\u{FF23}": ["\u{FF41}\u{FF42}\u{FF43}"],
        // İ（U+0130）小写为 i + U+0307（Rust to_lowercase 同）；U+0307 不是 token 字符，但这里它来自小写化，token 整体是 "i̇x"。
        "@\u{0130}x": ["i\u{0307}x"],
        // 邮箱与其他不算 @ 的场景。
        "me@alice.com": [],
        "a@b@c": [],
        "x.@a": [],
        "+@a": [],
        "-@a": [],
        "@": [],
        "@ a": [],
        "@@a": ["a"],
        "@a@b": ["a"],
        "@alice @Bob": ["alice", "bob"],
    ]

    func testServerScannerVectors() {
        for (input, expected) in Self.serverTokens {
            XCTAssertEqual(MentionAll.scannedTokens(in: input), expected, "input: \(input.debugDescription)")
        }
    }

    func testTokenSafetyFollowsServerCuts() {
        XCTAssertTrue(GroupMention.isTokenSafe("bob_li"))
        XCTAssertTrue(GroupMention.isTokenSafe("\u{0939}\u{093F}\u{0902}\u{0926}\u{0940}"))
        XCTAssertFalse(GroupMention.isTokenSafe("\u{0928}\u{092E}\u{0938}\u{094D}\u{0924}\u{0947}"), "virama 会被服务端切断")
        XCTAssertFalse(GroupMention.isTokenSafe("e\u{0301}"), "组合重音会被服务端切断")
        XCTAssertFalse(GroupMention.isTokenSafe("1\u{FE0F}\u{20E3}"))
        XCTAssertFalse(GroupMention.isTokenSafe("a b"))
        XCTAssertFalse(GroupMention.isTokenSafe(""))
    }

    func testNicknameCutByServerIsNotACandidate() {
        let cut = member("c1", "", "\u{0928}\u{092E}\u{0938}\u{094D}\u{0924}\u{0947}")
        let ok = member("c2", "", "\u{0915}\u{092E}\u{0932}")
        let result = GroupMention.candidates(members: [cut, ok], keyword: "", currentUserID: me)
        XCTAssertEqual(result.map(\.member.userID), ["c2"])
    }

    func testPendingQueryUsesScalarCuts() throws {
        // 光标前是 virama 之后的字符：服务端 token 在 virama 处已结束，所以不再是“进行中的 @”。
        XCTAssertNil(GroupMention.pendingQuery(in: "@\u{0928}\u{092E}\u{0938}\u{094D}\u{0924}"))
        let ok = "@\u{0915}\u{092E}\u{0932}"
        XCTAssertEqual(GroupMention.pendingQuery(in: ok)?.keyword, "\u{0915}\u{092E}\u{0932}")
    }

    // MARK: 回车与候选互斥

    func testReturnConfirmsSelectedCandidateInsteadOfSending() {
        let roster = GroupMention.Roster(members: roster)
        let confirmed = GroupMention.textAfterReturn(
            text: "hi @al", roster: roster, currentUserID: me, isGroup: true, canMentionAll: false,
            selection: 0, dismissedText: nil
        )
        XCTAssertEqual(confirmed, "hi @alice ")
        let second = GroupMention.textAfterReturn(
            text: "hi @al", roster: roster, currentUserID: me, isGroup: true, canMentionAll: false,
            selection: 1, dismissedText: nil
        )
        XCTAssertEqual(second, "hi @dave ", "第二项是昵称 Alicia 的 dave")
        // 选中下标越界时夹在范围内。
        XCTAssertEqual(
            GroupMention.textAfterReturn(
                text: "hi @al", roster: roster, currentUserID: me, isGroup: true, canMentionAll: false,
                selection: 99, dismissedText: nil
            ),
            "hi @dave "
        )
    }

    func testReturnFallsThroughToSendWhenNoSuggestions() {
        let roster = GroupMention.Roster(members: roster)
        func resolve(_ text: String, group: Bool = true, dismissed: String? = nil) -> String? {
            GroupMention.textAfterReturn(
                text: text, roster: roster, currentUserID: me, isGroup: group, canMentionAll: false,
                selection: 0, dismissedText: dismissed
            )
        }
        XCTAssertNil(resolve("普通消息"), "没有 @ 前缀：回车发送")
        XCTAssertNil(resolve("@zzz"), "无匹配：回车发送")
        XCTAssertNil(resolve("@al", group: false), "私聊：回车发送")
        XCTAssertNil(resolve("@al", dismissed: "@al"), "已被 Esc / 点空白关闭：回车发送")
        XCTAssertEqual(resolve("@al", dismissed: "@a"), "@alice ", "继续输入后关闭状态失效")
    }

    func testReturnOnAllRowUsesLocalizedInsertion() {
        let roster = GroupMention.Roster(members: roster)
        XCTAssertEqual(
            GroupMention.textAfterReturn(
                text: "@", roster: roster, currentUserID: me, isGroup: true, canMentionAll: true,
                selection: 0, dismissedText: nil, languageCode: "en"
            ),
            "@all "
        )
    }

    // MARK: 索引与提前结束

    func testRosterMatchesDirectFilteringAndStopsAtLimit() {
        let many = (0..<500).map { member("id\($0)", "user\($0)", "Nick \($0)") }
        let roster = GroupMention.Roster(members: many)
        let viaRoster = GroupMention.candidates(roster: roster, keyword: "user1", currentUserID: me, limit: 5)
        XCTAssertEqual(viaRoster.map(\.member.userID), ["id1", "id10", "id11", "id12", "id13"])
        XCTAssertEqual(
            GroupMention.candidates(roster: roster, keyword: "nick 4", currentUserID: me).map(\.member.userID),
            GroupMention.candidates(members: many, keyword: "nick 4", currentUserID: me).map(\.member.userID)
        )
    }

    func testAllRowKeepsLocalizedInsertion() throws {
        let suggestions = try XCTUnwrap(
            GroupMention.suggestions(text: "各位 @", members: roster, currentUserID: me, isGroup: true, canMentionAll: true)
        )
        XCTAssertEqual(GroupMention.apply(.all, to: "各位 @", suggestions: suggestions, languageCode: "zh-Hans"), "各位 @所有人 ")
        XCTAssertEqual(GroupMention.apply(.all, to: "各位 @", suggestions: suggestions, languageCode: "en"), "各位 @all ")
    }

    // MARK: 高亮

    func testSelfKeysNormalizeLikeServer() {
        XCTAssertEqual(GroupMention.selfKeys(username: " Alice ", nickname: "@小王"), ["alice", "小王"])
        XCTAssertEqual(GroupMention.selfKeys(username: "bob", nickname: nil), ["bob"])
        XCTAssertTrue(GroupMention.selfKeys(username: "", nickname: "  ").isEmpty)
    }

    func testHighlightsMentionsOfMeAndAllButNotOthers() {
        let keys = GroupMention.selfKeys(username: "alice", nickname: "小王")
        let text = "@alice 看下，@Bob 也看，@小王 @所有人 ok @ALICE"
        let hits = GroupMention.highlightRanges(in: text, selfKeys: keys).map { String(text[$0]) }
        XCTAssertEqual(hits, ["@alice", "@小王", "@所有人", "@ALICE"])
    }

    func testHighlightRejectsEmailsAndPartialTokens() {
        let keys = GroupMention.selfKeys(username: "alice", nickname: nil)
        XCTAssertTrue(GroupMention.highlightRanges(in: "mail me@alice.com", selfKeys: keys).isEmpty)
        XCTAssertTrue(GroupMention.highlightRanges(in: "@alice2 @alic", selfKeys: keys).isEmpty)
        XCTAssertEqual(GroupMention.highlightRanges(in: "@alice，你好", selfKeys: keys).count, 1, "全角逗号结束 token")
    }

    func testNoSelfKeysStillHighlightsMentionAll() {
        let text = "@all 和 @alice"
        XCTAssertEqual(GroupMention.highlightRanges(in: text, selfKeys: []).map { String(text[$0]) }, ["@all"])
    }

    // MARK: 键盘选择

    func testMovedSelectionWrapsAround() {
        XCTAssertEqual(GroupMention.movedSelection(from: 0, delta: 1, count: 3), 1)
        XCTAssertEqual(GroupMention.movedSelection(from: 2, delta: 1, count: 3), 0)
        XCTAssertEqual(GroupMention.movedSelection(from: 0, delta: -1, count: 3), 2)
        XCTAssertEqual(GroupMention.movedSelection(from: 5, delta: 1, count: 0), 0)
    }
}
