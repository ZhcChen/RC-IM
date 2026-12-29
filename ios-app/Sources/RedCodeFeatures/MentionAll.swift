import Foundation
import RedCodeNetworking

/// 群聊「@所有人」记号检测，规则与服务端 `api/src/services/push.rs` 的
/// `scan_mention_tokens` / `is_mention_all_token` 保持一致。
public enum MentionAll {
    /// 转小写后视为 @所有人 的 token 集合。
    public static let tokens: Set<String> = [
        "all", "everyone", "here",
        "全体", "全员", "所有人", "全体成员", "全体人员",
    ]

    /// 正文中是否含有 @所有人 记号。
    public static func contains(in text: String) -> Bool {
        !ranges(in: text).isEmpty
    }

    /// 正文中所有 @所有人 记号（含 `@`）的范围，用于气泡高亮。
    /// `extraTokens`（已转小写）里的 token 同样算命中：用来高亮「@我」（本人 username / nickname）。
    public static func ranges(in text: String, extraTokens: Set<String> = []) -> [Range<String.Index>] {
        scan(text).filter { isHighlighted($0.token, extraTokens: extraTokens) }.map(\.range)
    }

    /// 024：正文里所有合法 `@token`（含 `@` 的范围 + 小写 token），按出现顺序；气泡里按它把 @名字 对应到群成员。
    public static func scannedMentions(in text: String) -> [(range: Range<String.Index>, token: String)] {
        scan(text).map { (range: $0.range, token: $0.token) }
    }

    /// 与服务端 `scan_mention_tokens` 逐条对应的扫描结果：规整后的 token（小写、不含 `@`）按出现顺序。
    public static func scannedTokens(in text: String) -> [String] {
        scan(text).map(\.token)
    }

    /// 扫描所有合法 `@token`（含 `@` 的范围 + 小写 token）。按 Unicode scalar 逐个判定，与 Rust 的 `char` 一致。
    private static func scan(_ text: String) -> [(range: Range<String.Index>, token: String)] {
        var result: [(range: Range<String.Index>, token: String)] = []
        let scalars = text.unicodeScalars
        var index = scalars.startIndex
        while index < scalars.endIndex {
            guard scalars[index] == "@" else {
                index = scalars.index(after: index)
                continue
            }
            let afterAt = scalars.index(after: index)
            let tokenEnd = tokenEndIndex(in: text, from: afterAt)
            if isValidMentionStart(in: text, at: index), tokenEnd > afterAt {
                result.append((index..<tokenEnd, String(scalars[afterAt..<tokenEnd]).lowercased()))
            }
            // token 内不会再出现 `@`，直接跳到 token 末尾。
            index = tokenEnd > afterAt ? tokenEnd : afterAt
        }
        return result
    }

    /// 输入框建议：文本末尾存在一个尚未完成的 `@xxx` 前缀（`xxx` 为空或是某个 @所有人
    /// token 的前缀）时，返回该前缀（含 `@`）的范围；否则返回 nil。
    public static func pendingPrefixRange(in text: String) -> Range<String.Index>? {
        guard let at = text.unicodeScalars.lastIndex(of: "@") else { return nil }
        let afterAt = text.unicodeScalars.index(after: at)
        guard tokenEndIndex(in: text, from: afterAt) == text.endIndex,
              isValidMentionStart(in: text, at: at) else {
            return nil
        }
        let partial = String(text.unicodeScalars[afterAt...]).lowercased()
        guard partial.isEmpty || tokens.contains(where: { $0.hasPrefix(partial) }) else {
            return nil
        }
        return at..<text.endIndex
    }

    /// 用完整记号替换末尾的 `@xxx` 前缀，并补一个空格；没有可替换前缀时返回原文。
    public static func completing(_ text: String, languageCode: String? = nil) -> String {
        guard let range = pendingPrefixRange(in: text) else { return text }
        var result = text
        result.replaceSubrange(range, with: insertionText(languageCode: languageCode))
        return result
    }

    /// 插入文本：中文界面（简体、繁体同形）用「@所有人 」，其他语言用「@all 」（011 T052 审计 L4：繁中原来插 `@all`）。
    public static func insertionText(languageCode: String? = nil) -> String {
        let code = languageCode ?? RedCodeL10n.effectiveLanguage.languageTag
        return code.lowercased().hasPrefix("zh") ? "@所有人 " : "@all "
    }

    /// 把正文按「是否为 @所有人 记号」切成连续片段，用于气泡高亮（拼接后与原文逐字相同）。
    public static func segments(in text: String) -> [(text: String, isMention: Bool)] {
        var result: [(text: String, isMention: Bool)] = []
        var cursor = text.startIndex
        for range in ranges(in: text) {
            if cursor < range.lowerBound { result.append((String(text[cursor..<range.lowerBound]), false)) }
            result.append((String(text[range]), true))
            cursor = range.upperBound
        }
        if cursor < text.endIndex { result.append((String(text[cursor...]), false)) }
        return result
    }

    /// 会话列表预览：群聊有未读且预览含记号时才标注。
    public static func shouldMarkInList(roomType: ChatType, unreadCount: Int, preview: String) -> Bool {
        roomType == .group && unreadCount > 0 && contains(in: preview)
    }

    // MARK: - 扫描细节

    private static func isHighlighted(_ token: String, extraTokens: Set<String>) -> Bool {
        tokens.contains(token) || extraTokens.contains(token)
    }

    /// 与服务端 `is_mention_char` 逐个 Unicode scalar 对齐（Rust `char`）：
    /// ASCII 只认字母、数字、`_`、`-`；非 ASCII 认 Alphabetic（含天城文元音符号等组合标记）或数字类（Nd / Nl / No）。
    /// 天城文 virama（U+094D）、变音组合符 U+0301、keycap U+20E3 都不是，服务端会在那里切断。
    /// 不能按 `Character`（字形簇）判定，否则簇内后续 scalar 会被首个 scalar 带进 token。
    static func isTokenScalar(_ scalar: Unicode.Scalar) -> Bool {
        if scalar.isASCII {
            switch scalar.value {
            case 0x30...0x39, 0x41...0x5A, 0x61...0x7A, 0x5F, 0x2D: return true
            default: return false
            }
        }
        if scalar.properties.isAlphabetic { return true }
        switch scalar.properties.generalCategory {
        case .decimalNumber, .letterNumber, .otherNumber: return true
        default: return false
        }
    }

    /// `start` 之后连续 token scalar 的结束位置（索引可能落在字形簇中间，仅用于按 scalar 切分）。
    static func tokenEndIndex(in text: String, from start: String.Index) -> String.Index {
        let scalars = text.unicodeScalars
        var end = start
        while end < scalars.endIndex, isTokenScalar(scalars[end]) {
            end = scalars.index(after: end)
        }
        return end
    }

    /// `@` 前一个 scalar 是 ASCII 字母数字或 `_ . + -` 时不算（邮箱等）。
    static func isValidMentionStart(in text: String, at index: String.Index) -> Bool {
        let scalars = text.unicodeScalars
        guard index > scalars.startIndex else { return true }
        let previous = scalars[scalars.index(before: index)]
        guard previous.isASCII else { return true }
        switch previous.value {
        case 0x30...0x39, 0x41...0x5A, 0x61...0x7A, 0x5F, 0x2E, 0x2B, 0x2D: return false
        default: return true
        }
    }
}
