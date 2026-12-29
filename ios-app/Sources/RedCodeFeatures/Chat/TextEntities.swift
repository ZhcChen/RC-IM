import Foundation

/// 消息正文里可点击的片段（url / email / phone / card）。
///
/// 规则与样例的唯一来源是仓库 `config/client/text-entities.json`，参考实现
/// `config/client/text-entities.reference.py`；三端（Android / iOS / 桌面）逐条对齐。
/// 只在本地识别，不把正文发给任何服务端；E2EE 消息解密后同样走这里。
public struct TextEntity: Equatable, Sendable {
    public enum Kind: String, CaseIterable, Sendable {
        case url, email, phone, card
    }

    public let kind: Kind
    /// 原文片段（与正文逐字相同）。
    public let text: String
    /// 片段在正文中的 UTF-16 范围。
    public let range: NSRange

    public init(kind: Kind, text: String, range: NSRange) {
        self.kind = kind
        self.text = text
        self.range = range
    }

    /// url 片段的可打开地址：`www.` 开头补 `https://`；只放行 http/https。
    public var webURL: URL? {
        guard kind == .url else { return nil }
        let lower = text.lowercased()
        let raw = lower.hasPrefix("www.") ? "https://" + text : text
        guard let url = URL(string: raw) ?? URL(string: raw.addingPercentEncoding(withAllowedCharacters: .urlFragmentAllowed) ?? ""),
              let scheme = url.scheme?.lowercased(), scheme == "http" || scheme == "https" else {
            return nil
        }
        return url
    }

    /// 写进 AttributedString `.link` 的地址：url 用真实 http/https 地址，其余类型用自定义 scheme，
    /// 由气泡的 `OpenURLAction` 拦截后弹出操作面板，不会交给系统打开。
    public var linkURL: URL? {
        if kind == .url { return webURL }
        var components = URLComponents()
        components.scheme = TextEntityLink.scheme
        components.host = kind.rawValue
        components.queryItems = [URLQueryItem(name: "v", value: text)]
        return components.url
    }
}

/// 自定义 `redcode-entity://<type>?v=<值>` 链接的编解码。
public enum TextEntityLink {
    public static let scheme = "redcode-entity"

    /// 解析非 url 片段的自定义链接；不是本 scheme 或类型未知时返回 nil。
    public static func parse(_ url: URL) -> (kind: TextEntity.Kind, value: String)? {
        guard url.scheme?.lowercased() == scheme,
              let components = URLComponents(url: url, resolvingAgainstBaseURL: false),
              let host = components.host, let kind = TextEntity.Kind(rawValue: host.lowercased()), kind != .url,
              let value = components.queryItems?.first(where: { $0.name == "v" })?.value, !value.isEmpty else {
            return nil
        }
        return (kind, value)
    }

    /// 拨打用的号码：只保留数字与开头的 `+`。
    public static func dialable(_ phone: String) -> String {
        var result = ""
        for (index, character) in phone.enumerated() {
            if character == "+" && index == 0 { result.append(character) }
            if let digit = character.wholeNumberValue, character.isASCII { result.append(String(digit)) }
        }
        return result
    }
}

/// 识别器：纯函数，按 `text-entities.json` 的规则实现。
public enum TextEntities {
    // 正则与参考实现逐字一致（ICU 与 Python re 对这些写法语义相同）。
    private static let urlPattern = try! NSRegularExpression(
        pattern: #"(?i)(?:https?://|www\.)[^\s<>"'，。！？、】）]+"#
    )
    private static let urlPrefix = try! NSRegularExpression(pattern: #"(?i)^(?:https?://|www\.)"#)
    private static let emailPattern = try! NSRegularExpression(
        pattern: #"[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}"#
    )
    private static let cardPattern = try! NSRegularExpression(
        pattern: #"(?<![A-Za-z0-9/@])\d{4}(?:[ -]?\d{4}){3}(?:[ -]?\d{1,3})?(?![A-Za-z0-9/@])"#
    )
    private static let phoneIntlPattern = try! NSRegularExpression(
        pattern: #"(?<![A-Za-z0-9/@])\+\d{1,3}(?:[ -]?\d){7,14}(?![A-Za-z0-9/@])"#
    )
    private static let phoneMXPattern = try! NSRegularExpression(
        pattern: #"(?<![A-Za-z0-9/@])(?:52[ -]?)?(?:1[ -]?)?\d{2,3}[ -]?\d{3,4}[ -]?\d{4}(?![A-Za-z0-9/@])"#
    )

    /// 按出现位置排序的片段；优先级 url > email > card > phone，区间互不重叠。
    public static func find(in text: String) -> [TextEntity] {
        let ns = text as NSString
        let whole = NSRange(location: 0, length: ns.length)
        var taken: [NSRange] = []
        var result: [TextEntity] = []

        func isFree(_ range: NSRange) -> Bool {
            taken.allSatisfy { NSMaxRange(range) <= $0.location || range.location >= NSMaxRange($0) }
        }
        func add(_ kind: TextEntity.Kind, _ range: NSRange) {
            taken.append(range)
            result.append(TextEntity(kind: kind, text: ns.substring(with: range), range: range))
        }

        for match in urlPattern.matches(in: text, range: whole) {
            let trimmed = trimURL(ns.substring(with: match.range))
            let trimmedNS = trimmed as NSString
            guard urlPrefix.firstMatch(in: trimmed, range: NSRange(location: 0, length: trimmedNS.length)) != nil else {
                continue
            }
            // 前一个字符不能是字母数字（避免 abcwww.）。
            if match.range.location > 0, isAlphanumeric(beforeUTF16Offset: match.range.location, in: ns) {
                continue
            }
            add(.url, NSRange(location: match.range.location, length: trimmedNS.length))
        }
        for match in emailPattern.matches(in: text, range: whole) where isFree(match.range) {
            add(.email, match.range)
        }
        for match in cardPattern.matches(in: text, range: whole) {
            let digits = digitValues(ns.substring(with: match.range))
            if (16...19).contains(digits.count), luhn(digits), isFree(match.range) {
                add(.card, match.range)
            }
        }
        for match in phoneIntlPattern.matches(in: text, range: whole) {
            let digits = digitValues(ns.substring(with: match.range))
            if (8...15).contains(digits.count), isFree(match.range) {
                add(.phone, match.range)
            }
        }
        for match in phoneMXPattern.matches(in: text, range: whole) {
            let digits = digitValues(ns.substring(with: match.range))
            let startsWith52 = digits.count >= 2 && digits[0] == 5 && digits[1] == 2
            if (digits.count == 10 || (startsWith52 && (digits.count == 12 || digits.count == 13))), isFree(match.range) {
                add(.phone, match.range)
            }
        }
        return result.sorted { $0.range.location < $1.range.location }
    }

    /// 去掉链接结尾的标点与不成对的右括号（对照参考实现 `trim_url`）。
    static func trimURL(_ value: String) -> String {
        var url = value
        let trailing: Set<Character> = [".", ",", ";", ":", "!", "?"]
        func dropTrailingPunctuation() {
            while let last = url.last, trailing.contains(last) { url.removeLast() }
        }
        dropTrailingPunctuation()
        for (open, close) in [(Character("("), Character(")")), (Character("["), Character("]"))] {
            while url.last == close, url.filter({ $0 == close }).count > url.filter({ $0 == open }).count {
                url.removeLast()
            }
            dropTrailingPunctuation()
        }
        return url
    }

    static func luhn(_ digits: [Int]) -> Bool {
        var sum = 0
        for (index, value) in digits.reversed().enumerated() {
            var n = value
            if index % 2 == 1 {
                n *= 2
                if n > 9 { n -= 9 }
            }
            sum += n
        }
        return sum % 10 == 0
    }

    private static func digitValues(_ value: String) -> [Int] {
        value.compactMap { character in
            character.isNumber ? character.wholeNumberValue : nil
        }
    }

    private static func isAlphanumeric(beforeUTF16Offset offset: Int, in ns: NSString) -> Bool {
        let range = ns.rangeOfComposedCharacterSequence(at: offset - 1)
        guard let character = ns.substring(with: range).first else { return false }
        return character.isLetter || character.isNumber
    }
}
