import Foundation
import RedCodeNetworking

/// 群聊 @成员（D13）：输入框候选、插入格式与「@我」高亮的纯逻辑。
///
/// 服务端（`api/src/services/push.rs` 的 `scan_mention_tokens` / `parse_mentions_from_content`）从正文扫描 `@token`：
/// token 由 ASCII 字母数字、`_`、`-` 和非 ASCII 字母数字组成，遇到空格或其他符号即结束，转小写后与成员的
/// username 或 nickname 逐个比对。因此：
/// - 插入的永远是 `@username `（username 必然满足 token 字符集）；昵称可能带空格，服务端识别不了，不用它做插入；
/// - username 为空（群成员资料受限时服务端置空）时，只在昵称整体满足 token 字符集的情况下用昵称；都不满足的成员
///   不进候选，避免插入一个服务端认不出的 @；
/// - 候选只针对群聊，调用方对私聊不调用（`suggestions` 的 `isGroup` 为 false 时返回 nil）。
public enum GroupMention {
    /// 候选列表最多展示的成员数（成员列表已在聊天页加载，这里只限制渲染量，大群靠继续输入筛选）。
    public static let maxCandidates = 30

    /// 一个可 @ 的成员候选。
    public struct Candidate: Equatable, Identifiable, Sendable {
        public let member: RoomMember
        /// 插入正文的 token（不含 `@`）。
        public let token: String
        public var id: String { member.userID }

        /// 候选行主名：昵称，没有昵称用账号。
        public var title: String {
            let nickname = member.nickname?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
            if !nickname.isEmpty { return nickname }
            return member.username.isEmpty ? token : member.username
        }

        /// 候选行副标题：`@token`（与实际插入一致）。
        public var subtitle: String { "@\(token)" }
    }

    public enum Row: Equatable, Identifiable, Sendable {
        case all
        case member(Candidate)

        public var id: String {
            switch self {
            case .all: return "mention-all"
            case .member(let candidate): return candidate.id
            }
        }
    }

    /// 输入框当前的 @ 候选：`range` 是正文末尾待替换的 `@xxx`，`rows` 非空。
    public struct Suggestions: Equatable, Sendable {
        public let range: Range<String.Index>
        public let keyword: String
        public let rows: [Row]
    }

    // MARK: - 候选

    /// 文本末尾存在未完成的 `@xxx` 时返回其范围与关键字（小写，不含 `@`）；规则与服务端切分一致
    /// （`@` 前是邮箱常见字符不算，关键字只含 token 字符，遇到空格即结束）。
    public static func pendingQuery(in text: String) -> (range: Range<String.Index>, keyword: String)? {
        let scalars = text.unicodeScalars
        guard let at = scalars.lastIndex(of: "@") else { return nil }
        let afterAt = scalars.index(after: at)
        guard MentionAll.tokenEndIndex(in: text, from: afterAt) == text.endIndex,
              MentionAll.isValidMentionStart(in: text, at: at) else {
            return nil
        }
        return (at..<text.endIndex, String(scalars[afterAt...]).lowercased())
    }

    /// 成员能被服务端识别的 token；识别不了返回 nil。
    public static func token(for member: RoomMember) -> String? {
        let username = member.username.trimmingCharacters(in: .whitespacesAndNewlines)
        if isTokenSafe(username) { return username }
        let nickname = member.nickname?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        return isTokenSafe(nickname) ? nickname : nil
    }

    /// 整个字符串的每个 Unicode scalar 都是 token 字符（服务端不会在中途截断）。
    static func isTokenSafe(_ value: String) -> Bool {
        !value.isEmpty && value.unicodeScalars.allSatisfy { MentionAll.isTokenScalar($0) }
    }

    /// 预先算好的成员索引：每个成员的小写 username / nickname 与可插入 token 只在成员列表变化时计算一次，
    /// 输入时只做字符串比较（大群里每次按键不再重复规整全部成员）。
    public struct Roster: Equatable, Sendable {
        struct Entry: Equatable, Sendable {
            let candidate: Candidate
            let username: String
            let nickname: String
        }

        let entries: [Entry]

        public init(members: [RoomMember]) {
            entries = members.compactMap { member in
                guard let token = GroupMention.token(for: member) else { return nil }
                return Entry(
                    candidate: Candidate(member: member, token: token),
                    username: member.username.lowercased(),
                    nickname: (member.nickname ?? "").lowercased()
                )
            }
        }

        public static let empty = Roster(members: [])
    }

    /// 按关键字筛选成员：不含自己，昵称或用户名包含关键字（忽略大小写）；前缀匹配排在包含匹配之前，同级保持原顺序。
    /// 前缀命中已够 `limit` 个时提前结束。
    public static func candidates(
        roster: Roster,
        keyword: String,
        currentUserID: String,
        limit: Int = maxCandidates
    ) -> [Candidate] {
        let cap = max(0, limit)
        let needle = keyword.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        var prefixHits: [Candidate] = []
        var containsHits: [Candidate] = []
        for entry in roster.entries where entry.candidate.member.userID != currentUserID {
            if needle.isEmpty || entry.username.hasPrefix(needle) || entry.nickname.hasPrefix(needle) {
                prefixHits.append(entry.candidate)
                if prefixHits.count >= cap { break }
            } else if containsHits.count < cap, entry.username.contains(needle) || entry.nickname.contains(needle) {
                containsHits.append(entry.candidate)
            }
        }
        return Array((prefixHits + containsHits).prefix(cap))
    }

    public static func candidates(
        members: [RoomMember],
        keyword: String,
        currentUserID: String,
        limit: Int = maxCandidates
    ) -> [Candidate] {
        candidates(roster: Roster(members: members), keyword: keyword, currentUserID: currentUserID, limit: limit)
    }

    /// 输入框候选：仅群聊；`canMentionAll` 且关键字是某个 @所有人 token 的前缀（含空关键字）时首行为 @所有人。
    public static func suggestions(
        text: String,
        roster: Roster,
        currentUserID: String,
        isGroup: Bool,
        canMentionAll: Bool
    ) -> Suggestions? {
        guard isGroup, let query = pendingQuery(in: text) else { return nil }
        var rows: [Row] = []
        if canMentionAll, query.keyword.isEmpty || MentionAll.tokens.contains(where: { $0.hasPrefix(query.keyword) }) {
            rows.append(.all)
        }
        rows += candidates(roster: roster, keyword: query.keyword, currentUserID: currentUserID).map(Row.member)
        guard !rows.isEmpty else { return nil }
        return Suggestions(range: query.range, keyword: query.keyword, rows: rows)
    }

    public static func suggestions(
        text: String,
        members: [RoomMember],
        currentUserID: String,
        isGroup: Bool,
        canMentionAll: Bool
    ) -> Suggestions? {
        suggestions(text: text, roster: Roster(members: members), currentUserID: currentUserID, isGroup: isGroup, canMentionAll: canMentionAll)
    }

    /// 回车键的去向：候选显示（群聊、未被关闭、有匹配）时回车只确认当前选中行，返回确认后的新文本；
    /// 返回 nil 表示没有候选，调用方按原逻辑发送。不依赖缓存的候选状态，按当前文本现算
    /// （硬件回车会先瞬间写入换行再撤回，缓存可能还没跟上）。
    public static func textAfterReturn(
        text: String,
        roster: Roster,
        currentUserID: String,
        isGroup: Bool,
        canMentionAll: Bool,
        selection: Int,
        dismissedText: String?,
        languageCode: String? = nil
    ) -> String? {
        guard dismissedText != text,
              let suggestions = suggestions(
                  text: text, roster: roster, currentUserID: currentUserID, isGroup: isGroup, canMentionAll: canMentionAll
              ) else { return nil }
        let index = min(max(selection, 0), suggestions.rows.count - 1)
        return apply(suggestions.rows[index], to: text, suggestions: suggestions, languageCode: languageCode)
    }

    // MARK: - 插入

    /// 把末尾的 `@xxx` 换成 `@token `（结尾带一个空格）。
    public static func inserting(_ candidate: Candidate, into text: String, replacing range: Range<String.Index>) -> String {
        var result = text
        result.replaceSubrange(range, with: "@\(candidate.token) ")
        return result
    }

    /// 选中某行后的新文本：成员插 `@username `，所有人沿用 `MentionAll` 的本地化插入。
    public static func apply(_ row: Row, to text: String, suggestions: Suggestions, languageCode: String? = nil) -> String {
        switch row {
        case .all:
            var result = text
            result.replaceSubrange(suggestions.range, with: MentionAll.insertionText(languageCode: languageCode))
            return result
        case .member(let candidate):
            return inserting(candidate, into: text, replacing: suggestions.range)
        }
    }

    // MARK: - 键盘选择（iPad 外接键盘上下键）

    /// 上下键移动选中行，首尾循环；没有候选返回 0。
    public static func movedSelection(from current: Int, delta: Int, count: Int) -> Int {
        guard count > 0 else { return 0 }
        return ((current + delta) % count + count) % count
    }

    // MARK: - 气泡里的 @名字 → 群成员（024 FR-009）

    /// 把正文里的 `@token`（小写、不含 `@`）对应到被 @ 的群成员 ID；对应不到返回 nil（无动作）。
    ///
    /// 与服务端同一口径：token 与成员 username 或 nickname 不区分大小写整体相等，且该成员在消息的 `mentioned_user_ids` 里；
    /// 受限成员 username 为空串时只按昵称。@所有人记号、不在名单里（已退群 / 名单没加载）的成员不对应。
    /// 先按账号、再按昵称；同一 token 对应到多位成员（昵称重名）时无法确定指谁，不对应。
    public static func memberUserID(
        forToken token: String,
        mentionedUserIDs: [String],
        members: [RoomMember]
    ) -> String? {
        let key = token.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        guard !key.isEmpty, !MentionAll.tokens.contains(key), !mentionedUserIDs.isEmpty else { return nil }
        let mentioned = Set(mentionedUserIDs)
        let candidates = members.filter { mentioned.contains($0.userID) }
        let byAccount = candidates.filter {
            let username = $0.username.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
            return !username.isEmpty && username == key
        }
        if let first = byAccount.first { return first.userID }
        let byNickname = candidates.filter {
            ($0.nickname?.trimmingCharacters(in: .whitespacesAndNewlines).lowercased() ?? "") == key
        }
        return byNickname.count == 1 ? byNickname[0].userID : nil
    }

    // MARK: - 「@我」高亮

    /// 服务端用来匹配本人的 token 集合：username、nickname 规整后（去首尾空白与 `@`、转小写）的非空值。
    public static func selfKeys(username: String?, nickname: String?) -> Set<String> {
        Set([username, nickname].compactMap { raw -> String? in
            guard let raw else { return nil }
            let key = raw.trimmingCharacters(in: .whitespacesAndNewlines).trimmingCharacters(in: CharacterSet(charactersIn: "@")).lowercased()
            return key.isEmpty ? nil : key
        })
    }

    /// 正文里需要高亮的范围：@所有人，以及 @本人（username 或 nickname）。他人的 @ 不高亮。
    public static func highlightRanges(in text: String, selfKeys: Set<String>) -> [Range<String.Index>] {
        MentionAll.ranges(in: text, extraTokens: selfKeys)
    }
}
