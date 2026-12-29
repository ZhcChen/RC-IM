import Foundation
import RedCodeNetworking

/// 服务端错误 -> 当前界面语言文案（T051，iOS / macOS 共用；Android 同规则见 `ServerErrorText.kt`）。
///
/// 服务端业务码来源：`api/src/error.rs` `AppError::error_code`（全部错误响应都经它生成，handler 不另造码）。
/// 分两类：
/// - 语义固定的码（`dedicatedKeys`）：一个码只对应一种情况，直接按码本地化，不看服务端文案；
/// - 通用码（40001/40002、40301、40401、40901/40902、42201/42202、50001、501xx–503xx）：同一个码承载多种文案，
///   先查已知文案表（`RedCodeUserText.knownMessages`），再看原文语言是否与界面一致，都不行才用分类提示。
///
/// 原文语言：请求头 `X-App-Lang` 中文界面发 `zh`、其余发 `es`（`ServerMessageLanguage`），所以西语界面收到西语原文、
/// 简体中文界面收到中文原文，可直接显示；其余界面（含繁體中文）显示分类提示，原文可读时附在括号里。
public enum ServerErrorText {
    /// 语义固定的业务码 -> 本地化 key（不含已在 `RedCodeUserText.networkMessage` 前面单独处理的
    /// 40303 / 40305 / 40306 / 40411 与 429）。
    public static let dedicatedKeys: [Int: String] = [
        40003: "error_unauthorized",          // TokenExpired：令牌已过期，请重新登录
        40004: "v4_auth_wrong_credentials",   // InvalidCredentials：用户名或密码错误
        40302: "error_forbidden",             // InsufficientPermission：权限不足
        40304: "v4_groups_join_banned_title", // 邀请链接：被该群封禁
        40410: "error_account_deleted",       // AccountDeleted：账号不存在或已被删除
        40903: "v4_groups_join_member_title", // 邀请链接：已在群内
        41001: "v4_groups_join_expired_title",
        41002: "v4_groups_join_full_title",
        41003: "v4_groups_join_revoked_title",
        41004: "v4_groups_join_dissolved_title",
        42601: "error_upgrade_required",      // ClientUpgradeRequired
        42901: "error_rate_limited",          // RateLimitExceeded
        42902: "error_rate_limited",          // TooManyRequests
    ]

    /// 通用业务码 -> 分类提示 key。
    public static let categoryKeys: [Int: String] = [
        40001: "error_unauthorized",
        40002: "error_unauthorized",
        40301: "error_forbidden",
        40401: "error_not_found",
        40901: "error_conflict",
        40902: "error_conflict",
        42201: "error_invalid_request",
        42202: "error_invalid_request",
        50001: "error_generic",
        50101: "error_server",
        50201: "error_server",
        50301: "error_server",
        50302: "error_server",
    ]

    /// 语义固定的业务码对应的 key；不是这类码返回 nil。
    public static func dedicatedKey(forCode code: Int?) -> String? {
        guard let code else { return nil }
        return dedicatedKeys[code]
    }

    /// 通用码或 HTTP 状态码对应的分类提示 key；都不认识返回 nil（调用方用自己的兜底文案）。
    public static func categoryKey(code: Int?, statusCode: Int) -> String? {
        if let code, let key = categoryKeys[code] { return key }
        switch statusCode {
        case 400, 422: return "error_invalid_request"
        case 401: return "error_unauthorized"
        case 403: return "error_forbidden"
        case 404, 410: return "error_not_found"
        case 409: return "error_conflict"
        case 426: return "error_upgrade_required"
        case 429: return "error_rate_limited"
        case 500...599: return "error_server"
        default: return nil
        }
    }

    /// 服务端原文的语言（启发式）。服务端底稿是中文，`es` 请求头下按对照表译成西语，但约百余处英文字面量
    /// （如 `Room not found`、`Invalid user ID in token`）在任何请求头下都原样返回，不能当成西语直出。
    public enum RawLanguage: Equatable, Sendable {
        case chinese
        case spanish
        case english
        /// 无中文、无西语特征字符，也没命中任一词表（如 `Usuario bloqueado` 这类无重音短句）。
        case unknown
    }

    /// 西语特有字母与标点：出现即判为西语。
    static let spanishMarkers: Set<Character> = [
        "á", "é", "í", "ó", "ú", "ñ", "ü", "¿", "¡", "Á", "É", "Í", "Ó", "Ú", "Ñ", "Ü",
    ]

    /// 英文常见词（含服务端英文错误文案的高频词）；都不是西语单词。与 Android `ServerErrorText.kt` 保持一致。
    static let englishWords: Set<String> = [
        "the", "is", "are", "was", "were", "be", "been", "not", "you", "your", "this", "that", "of", "to", "in",
        "for", "with", "from", "by", "on", "and", "or", "has", "have", "does", "do", "can", "cannot", "must",
        "should", "only", "already", "found", "invalid", "failed", "failure", "missing", "required", "denied",
        "forbidden", "unauthorized", "expired", "unknown", "unsupported", "exceeded", "allowed", "member", "user",
        "room", "group", "message", "file", "token", "request", "bad", "gateway", "internal", "server", "service",
        "unavailable", "too", "many", "please", "try", "again", "rule", "settings", "admin", "invitation", "join",
        "status", "owner", "id", "muted", "banned", "members", "joinable", "approved", "reviewed", "pagination",
        "bounds", "cursor", "key", "object",
    ]

    /// 西语常见虚词；与英文词表无交集。
    static let spanishWords: Set<String> = [
        "el", "la", "los", "las", "de", "del", "que", "no", "se", "es", "en", "un", "una", "por", "para", "con",
        "su", "sus", "al", "ya", "son", "este", "esta", "puede", "debe", "sin", "y", "o", "lo", "le", "les",
    ]

    /// 判断原文语言：含中日韩字符为中文；含西语特征字符为西语；否则比较两个词表的命中数
    /// （平局判西语，都没命中为 unknown）。
    public static func rawLanguage(_ raw: String) -> RawLanguage {
        if RedCodeUserText.containsCJK(raw) { return .chinese }
        if raw.contains(where: { spanishMarkers.contains($0) }) { return .spanish }
        let words = raw.lowercased().split(whereSeparator: { !$0.isLetter }).map(String.init)
        let english = words.filter { englishWords.contains($0) }.count
        let spanish = words.filter { spanishWords.contains($0) }.count
        if english > spanish { return .english }
        if spanish > 0 { return .spanish }
        return .unknown
    }

    /// 原文超过这个长度不展示（服务端正常提示都是短句，过长的多半是内部错误或响应体）。
    public static let maxDisplayableLength = 120

    /// 内部细节特征：源码文件、路径、Rust 路径、Java 堆栈、地址，以及存储 / 数据库 / 网络底层错误关键词。
    /// 与 Android `ServerErrorText.internalDetailPatterns` 保持一致。
    static let internalDetailPatterns: [NSRegularExpression] = [
        #"\b[\w-]+\.(rs|swift|kt|java|go|py|js|ts|php|rb)\b"#,
        #"(^|[\s(=:'"])(/[\w.@-]+){2,}"#,
        #"[A-Za-z]:\\"#,
        #"::"#,
        #"\bat [\w$.]+\("#,
        #"0x[0-9a-fA-F]{6,}"#,
        #"panicked|backtrace|traceback|exception|stack ?trace|sqlx|postgres|redis|dispatch failure|error sending request|connection refused|os error|io error"#,
    ].compactMap { try? NSRegularExpression(pattern: $0, options: [.caseInsensitive]) }

    /// 原文能否展示给用户（直出或附注）：非空短句，不含标记 / JSON 字符、换行与内部细节特征。
    public static func isDisplayableRaw(_ raw: String) -> Bool {
        guard !raw.isEmpty, raw.count <= maxDisplayableLength else { return false }
        if raw.contains(where: { "<>{}\t".contains($0) || $0.isNewline }) { return false }
        let range = NSRange(raw.startIndex..., in: raw)
        return !internalDetailPatterns.contains { $0.firstMatch(in: raw, range: range) != nil }
    }

    /// 5xx 或 5xxxx 业务码：原文多为内部错误（存储、缓存、第三方 SDK 原始错误），一律不直出也不附注。
    public static func isServerFault(code: Int?, statusCode: Int) -> Bool {
        statusCode >= 500 || (code ?? 0) >= 50000
    }

    /// 原文是否与界面同语言（可直接显示）：西语界面 + 西语（或无法判断、但非英文非中文）原文；
    /// 简体中文界面 + 中文原文；英文界面 + 英文原文。西语界面永远不直出英文。
    public static func rawMatchesLanguage(_ raw: String, language: AppLanguage) -> Bool {
        let rawLanguage = rawLanguage(raw)
        switch language {
        case .spanish: return rawLanguage == .spanish || rawLanguage == .unknown
        case .simplifiedChinese: return rawLanguage == .chinese
        case .english: return rawLanguage == .english
        default: return false
        }
    }

    /// 原文能否附在分类提示后：中文原文只给中文界面（繁體读得懂简体）；英文原文不给西语界面
    /// （西语界面只有西语）；西语原文所有界面都附。
    public static func rawUsableAsDetail(_ raw: String, language: AppLanguage) -> Bool {
        switch rawLanguage(raw) {
        case .chinese: language.isChinese
        case .english: language != .spanish
        case .spanish, .unknown: true
        }
    }

    /// 服务端错误（已排除语义固定的码与已知文案）-> 用户文案。
    /// - Parameters:
    ///   - raw: 服务端 JSON 错误体的 `message`（已去首尾空白）；`HTTP 404` 这类客户端占位视为没有原文。
    ///     5xx、过长或带内部细节特征的原文同样视为没有原文。
    ///   - fallback: 码与状态码都不认识时的兜底（调用方给的、已本地化的场景文案）。
    public static func message(
        raw: String,
        code: Int?,
        statusCode: Int,
        language: AppLanguage,
        fallback: String
    ) -> String {
        let hasRaw = !raw.hasPrefix("HTTP ")
            && !isServerFault(code: code, statusCode: statusCode)
            && isDisplayableRaw(raw)
        if hasRaw, rawMatchesLanguage(raw, language: language) { return raw }
        let summary = categoryKey(code: code, statusCode: statusCode)
            .map { RedCodeL10n.string($0, language: language) } ?? fallback
        guard hasRaw, raw != summary, rawUsableAsDetail(raw, language: language) else { return summary }
        return String(
            format: RedCodeL10n.string("error_with_server_detail", language: language),
            locale: language.locale,
            trimmingTerminalPunctuation(summary),
            raw
        )
    }

    /// 分类提示后面要接括号原文：去掉末尾句号，避免“。（…）”“. (…)”。
    static func trimmingTerminalPunctuation(_ text: String) -> String {
        var result = text
        while let last = result.last, ".。!！।".contains(last) { result.removeLast() }
        return result
    }
}
