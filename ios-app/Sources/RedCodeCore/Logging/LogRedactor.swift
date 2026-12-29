import Foundation

/// 日志脱敏：任何写进本地日志的自由文本都先经过这里（规则与桌面端 `log_redactor.dart` 一致）。
///
/// 记录点本身只写 ID 与状态（不传正文、token、密码），这一层是兜底：异常信息、
/// 服务端错误文案、系统库报错里可能夹带 URL 签名、token、手机号或邮箱。
///
/// - URL 去掉 query 与 fragment（签名下载地址的签名都在 query 里），路径里的 ID 段模板化；
/// - JWT、`Bearer xxx`、`token=`/`password=`/`code=` 一类键值对的值替换为 `<redacted>`；带前缀的令牌键
///   （`qr_token=`、`fcm_token=`、`pushToken=`、`deviceToken:` 等，以 token / password / secret 结尾）同样处理；
/// - 个人二维码 `redcode-im://u/<token>` 与网页落地地址 `/u/<token>` 的令牌替换（019 T044）；
/// - 邮箱替换为 `<email>`，手机号（中国大陆 11 位、`+` 开头的国际号码、拉美 10 位，可带空格 / 横线分组）替换为 `<phone>`；
/// - 单条消息超过 `maxMessageLength` 截断。
public enum LogRedactor {
    /// 单条日志消息的最大字符数（不含时间戳等前缀）。
    public static let maxMessageLength = 4000

    private static func regex(_ pattern: String, caseInsensitive: Bool = false) -> NSRegularExpression {
        // 模式是编译期常量，构造失败属于编程错误。
        try! NSRegularExpression(pattern: pattern, options: caseInsensitive ? [.caseInsensitive] : [])
    }

    private static let url = regex(#"\b(?:https?|wss?|file)://[^\s"'<>]+"#, caseInsensitive: true)
    private static let jwt = regex(#"\beyJ[A-Za-z0-9_-]{5,}\.[A-Za-z0-9_-]{5,}\.[A-Za-z0-9_-]+"#)
    private static let bearer = regex(#"\b(Bearer|Basic)\s+[A-Za-z0-9._~+/=-]+"#, caseInsensitive: true)
    /// `key=value`、`key: value`、`"key":"value"`；键名不区分大小写。以 token / password / secret 等结尾的带前缀键
    /// （`qr_token`、`fcm_token`、`pushToken`、`apnsDeviceToken`）也算；`code` / `sign` 只认完整键名（避免误伤 `status_code`）。
    private static let secretPair = regex(
        #"((?<![A-Za-z0-9_])"?(?:[A-Za-z0-9_-]*(?:token|password|passwd|pwd|secret|authorization|cookie|signature|captcha|verification_?code|verify_?code|sms_?code|otp)|sign|code)"?\s*[:=]\s*)("[^"]*"|'[^']*'|[^\s,&;}\]]+)"#,
        caseInsensitive: true
    )
    /// 个人二维码令牌：`redcode-im://u/<token>`（自定义 scheme 不经过 URL 规则）。
    private static let qrToken = regex(#"\bredcode-im://u/[^\s"'<>?#]+"#, caseInsensitive: true)
    private static let email = regex(#"[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)*\.[A-Za-z]{2,}"#)
    /// 中国大陆手机号（可带 +86 / 86 前缀，可按 3-4-4 用空格 / 横线分组）与 `+` 开头的国际号码（可分组，至少 8 位数字）；
    /// 不按“任意 7 位以上数字”匹配，避免误伤字节数、毫秒数。
    private static let phone = regex(
        #"(?<![\w.\-+])(?:(?:\+?86[\s-]?)?1[3-9]\d(?:[\s-]?\d{4}){2}|\+\d{1,4}(?:[\s-]?\d{1,4}){2,6})(?![\w.\-])"#
    )
    /// 拉美 10 位手机号（墨西哥、哥伦比亚等，首位 2～9）：整串 10 位，或 2-4-4 / 3-3-4 分组。前面是 `=`、`:` 的
    /// 带键数值（`bytes=2147483648`）不算；首位为 1 的 10 位数（秒级时间戳）不算。
    private static let latinAmericanPhone = regex(
        #"(?<![\w.\-+=:])(?:[2-9]\d{9}|[2-9]\d[\s-]\d{4}[\s-]\d{4}|[2-9]\d{2}[\s-]\d{3}[\s-]\d{4})(?![\w.\-])"#
    )
    private static let uuid = regex(#"^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"#)
    private static let digits = regex(#"^\d+$"#)
    private static let longToken = regex(#"^[A-Za-z0-9_\-]{20,}$"#)

    /// 脱敏任意自由文本。
    public static func redact(_ input: String) -> String {
        guard !input.isEmpty else { return input }
        var text = replace(qrToken, in: input) { _ in "redcode-im://u/<redacted>" }
        text = replace(url, in: text) { match in urlForLog(match[0]) }
        text = replace(jwt, in: text) { _ in "<jwt>" }
        text = replace(bearer, in: text) { match in "\(match[1]) <redacted>" }
        text = replace(secretPair, in: text) { match in "\(match[1])<redacted>" }
        text = replace(email, in: text) { _ in "<email>" }
        text = replace(phone, in: text) { match in
            // 国际号码分组写法至少 8 位数字才算（`+1 23` 之类不是号码）。
            match[0].filter(\.isNumber).count >= 8 ? "<phone>" : match[0]
        }
        text = replace(latinAmericanPhone, in: text) { _ in "<phone>" }
        if text.count > maxMessageLength {
            text = String(text.prefix(maxMessageLength)) + "…(truncated)"
        }
        return text
    }

    /// URL 只保留 scheme、主机、端口与模板化后的路径；有 query/fragment 时以 `?…` 标出。
    public static func urlForLog(_ raw: String) -> String {
        guard let components = URLComponents(string: raw), let scheme = components.scheme, components.host != nil else {
            if let cut = raw.firstIndex(where: { $0 == "?" || $0 == "#" }) {
                return String(raw[..<cut]) + "?…"
            }
            return raw
        }
        let hadQuery = components.percentEncodedQuery != nil || components.percentEncodedFragment != nil
        let port = components.port.map { ":\($0)" } ?? ""
        let path = pathTemplate(components.percentEncodedPath)
        return "\(scheme)://\(components.host ?? "")\(port)\(path)\(hadQuery ? "?…" : "")"
    }

    /// 接口路径模板：去掉 query，把 ID 段替换成 `:id`。
    ///
    /// `rooms/1f0e…/messages?before=…` → `rooms/:id/messages`。
    public static func pathTemplate(_ path: String) -> String {
        var value = path
        if let cut = value.firstIndex(where: { $0 == "?" || $0 == "#" }) {
            value = String(value[..<cut])
        }
        let segments = value.split(separator: "/", omittingEmptySubsequences: false).map(String.init)
        return segments.enumerated()
            .map { index, segment in
                // 个人二维码网页落地地址 `/u/<token>`：令牌不论长短都替换。
                if index > 0, segments[index - 1] == "u", !segment.isEmpty { return ":token" }
                return looksLikeID(segment) ? ":id" : segment
            }
            .joined(separator: "/")
    }

    static func looksLikeID(_ segment: String) -> Bool {
        guard !segment.isEmpty else { return false }
        if matches(uuid, segment) || matches(digits, segment) { return true }
        // 长随机串（对象存储 key、哈希）：至少同时含字母和数字才算，避免把长单词当 ID。
        return matches(longToken, segment)
            && segment.contains(where: \.isNumber)
            && segment.contains(where: { $0.isASCII && $0.isLetter })
    }

    private static func matches(_ regex: NSRegularExpression, _ text: String) -> Bool {
        regex.firstMatch(in: text, range: NSRange(text.startIndex..., in: text)) != nil
    }

    /// 逐个匹配替换；`transform` 收到的数组是各捕获组（0 为整体，未参与的组为空串）。
    private static func replace(_ regex: NSRegularExpression, in text: String, transform: ([String]) -> String) -> String {
        let ns = text as NSString
        let results = regex.matches(in: text, range: NSRange(location: 0, length: ns.length))
        guard !results.isEmpty else { return text }
        var output = ""
        var cursor = 0
        for result in results {
            output += ns.substring(with: NSRange(location: cursor, length: result.range.location - cursor))
            let groups = (0..<result.numberOfRanges).map { index -> String in
                let range = result.range(at: index)
                return range.location == NSNotFound ? "" : ns.substring(with: range)
            }
            output += transform(groups)
            cursor = result.range.location + result.range.length
        }
        output += ns.substring(from: cursor)
        return output
    }
}
