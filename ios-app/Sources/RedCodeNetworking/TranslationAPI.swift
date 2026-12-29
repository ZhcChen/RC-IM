import Foundation
import RedCodeCore

// 批次 B：服务端翻译（POST /translate、GET /translate/status）。
// 对照 Android `data/translation/*` 与 docs/reference/api/translation.md。

public enum TranslationLanguage: String, CaseIterable, Equatable, Sendable {
    case zh
    case en
    case es

    public var code: String { rawValue }

    public init?(code: String) {
        self.init(rawValue: code)
    }

    /// 界面可选的翻译语言（不含中文）：App 不提供中文作为可选语言；`zh` 仅用于识别原文与服务端兼容。
    public static let selectable: [TranslationLanguage] = allCases.filter { $0 != .zh }

    /// 目标语言可选项：默认同 `selectable`；账号有 `i18n.translation_zh` 权益时额外含简体中文（顺序同 `allCases`）。
    /// 权益变化（`entitlements_update`）后用新权益重新取即可。西语固定版账号没有该权益，行为不变。
    public static func targetOptions(entitlements: AccountEntitlements) -> [TranslationLanguage] {
        allCases.filter { $0 != .zh || entitlements.translationZh }
    }
}

/// 服务端单条文本上限（按 Unicode 字符计）。
public let maxTranslationCharacters = 5000

public enum TranslationFailureKind: String, Equatable, Sendable {
    case disabled
    case rateLimited
    case invalidRequest
    case textTooLong
    case e2eeDisabled
    case upstream
    case network
    case timeout
    case signedOut
    case unknown
}

public struct TranslationFailure: Error, Equatable, Sendable {
    public let kind: TranslationFailureKind
    /// 服务端稳定错误码（如 `translation.quota_exceeded`），不含原文。
    public let code: String?
    public let statusCode: Int?

    public init(kind: TranslationFailureKind, code: String? = nil, statusCode: Int? = nil) {
        self.kind = kind
        self.code = code
        self.statusCode = statusCode
    }

    /// 把底层错误归类（对照 Android `toTranslationFailure`）。
    public static func classify(_ error: Error) -> TranslationFailure {
        if let failure = error as? TranslationFailure { return failure }
        if let network = error as? NetworkFailure {
            let serverCode = network.message.hasPrefix("translation.") ? network.message : nil
            switch network.kind {
            case .offline:
                return TranslationFailure(kind: .network)
            case .timeout:
                return TranslationFailure(kind: .timeout)
            case .unauthorized:
                return TranslationFailure(kind: .signedOut, code: serverCode, statusCode: network.statusCode)
            default:
                break
            }
            let kind: TranslationFailureKind
            switch network.statusCode {
            case 401?: kind = .signedOut
            case 429?: kind = .rateLimited
            case 400?: kind = .invalidRequest
            case 409?: kind = serverCode == "translation.e2ee_disabled" ? .e2eeDisabled : .unknown
            case 503?: kind = serverCode == "translation.disabled" ? .disabled : .upstream
            default: kind = .unknown
            }
            return TranslationFailure(kind: kind, code: serverCode, statusCode: network.statusCode)
        }
        if let url = error as? URLError {
            return TranslationFailure(kind: url.code == .timedOut ? .timeout : .network)
        }
        return TranslationFailure(kind: .unknown)
    }
}

public struct TranslationResult: Equatable, Sendable {
    public let text: String
    public let source: TranslationLanguage
    public let target: TranslationLanguage
    public let cached: Bool

    public init(text: String, source: TranslationLanguage, target: TranslationLanguage, cached: Bool = false) {
        self.text = text
        self.source = source
        self.target = target
        self.cached = cached
    }
}

public struct TranslationContextMessage: Codable, Equatable, Sendable {
    public let role: String
    public let text: String

    public init(role: String, text: String) {
        self.role = role
        self.text = text
    }
}

public struct TranslateRequest: Encodable, Equatable, Sendable {
    public let text: String
    public let source: String
    public let target: String
    public let context: [TranslationContextMessage]?

    public init(
        text: String,
        source: String,
        target: String,
        context: [TranslationContextMessage]? = nil
    ) {
        self.text = text
        self.source = source
        self.target = target
        self.context = context?.isEmpty == true ? nil : context
    }
}

public struct TranslateResponse: Decodable, Equatable, Sendable {
    public let text: String
    public let source: String
    public let target: String
    public let provider: String
    public let cached: Bool

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        text = try container.decode(String.self, forKey: .text)
        source = try container.decodeIfPresent(String.self, forKey: .source) ?? ""
        target = try container.decodeIfPresent(String.self, forKey: .target) ?? ""
        provider = try container.decodeIfPresent(String.self, forKey: .provider) ?? ""
        cached = try container.decodeIfPresent(Bool.self, forKey: .cached) ?? false
    }

    private enum CodingKeys: String, CodingKey { case text, source, target, provider, cached }
}

public struct TranslationStatusResponse: Decodable, Equatable, Sendable {
    public let available: Bool
    public let provider: String

    public init(available: Bool, provider: String = "") {
        self.available = available
        self.provider = provider
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        available = try container.decodeIfPresent(Bool.self, forKey: .available) ?? false
        provider = try container.decodeIfPresent(String.self, forKey: .provider) ?? ""
    }

    private enum CodingKeys: String, CodingKey { case available, provider }
}

public enum TranslationEndpoint: Sendable {
    public static let translate = APIEndpoint(method: .post, path: "/translate")
    public static let status = APIEndpoint(method: .get, path: "/translate/status")
}

public protocol TranslationAPIService: Sendable {
    func fetchStatus(token: String) async throws -> TranslationStatusResponse
    func translate(text: String, source: String, target: String, token: String) async throws -> TranslateResponse
    func translate(
        text: String,
        source: String,
        target: String,
        context: [TranslationContextMessage],
        token: String
    ) async throws -> TranslateResponse
}

public extension TranslationAPIService {
    func translate(
        text: String,
        source: String,
        target: String,
        context: [TranslationContextMessage],
        token: String
    ) async throws -> TranslateResponse {
        try await translate(text: text, source: source, target: target, token: token)
    }
}

public struct TranslationAPIClient: TranslationAPIService {
    private let apiClient: APIClient

    public init(apiClient: APIClient) {
        self.apiClient = apiClient
    }

    public init(environment: RedCodeEnvironment) {
        self.apiClient = APIClient(environment: environment)
    }

    public func fetchStatus(token: String) async throws -> TranslationStatusResponse {
        try await apiClient.get(TranslationEndpoint.status, bearerToken: token, as: TranslationStatusResponse.self)
    }

    public func translate(text: String, source: String, target: String, token: String) async throws -> TranslateResponse {
        try await translate(text: text, source: source, target: target, context: [], token: token)
    }

    public func translate(
        text: String,
        source: String,
        target: String,
        context: [TranslationContextMessage],
        token: String
    ) async throws -> TranslateResponse {
        try await apiClient.post(
            TranslationEndpoint.translate,
            body: TranslateRequest(text: text, source: source, target: target, context: context),
            bearerToken: token,
            as: TranslateResponse.self
        )
    }
}

// MARK: - 文本判断（对照 Android TranslationText.kt）

public enum TranslationText {
    private static let informationSource: UInt32 = 0x2139

    /// 只有表情、数字、标点的文本没有语言可翻译。ℹ（U+2139）单独出现不算文字。
    public static func hasTranslatableText(_ text: String) -> Bool {
        text.unicodeScalars.contains { $0.properties.isAlphabetic && $0.value != informationSource && isLetter($0) }
    }

    private static func isLetter(_ scalar: Unicode.Scalar) -> Bool {
        switch scalar.properties.generalCategory {
        case .uppercaseLetter, .lowercaseLetter, .titlecaseLetter, .modifierLetter, .otherLetter:
            true
        default:
            false
        }
    }

    // 优先级：1 链接、2 邮箱、3 @提及；链接只取 ASCII 字符，不吞后面的汉字。
    private static let protectedSpans: NSRegularExpression? = try? NSRegularExpression(
        pattern: "((?:https?://|ftp://|www\\.)[A-Za-z0-9\\-._~:/?#\\[\\]@!$&()*+,;=%]+)"
            + "|([A-Za-z0-9._%+\\-]+@[A-Za-z0-9\\-]+(?:\\.[A-Za-z0-9\\-]+)*\\.[A-Za-z]{2,})"
            + "|(@[^\\s@<>\"'“”‘’，。！？、；：,!?;:()（）\\[\\]【】]+)"
    )
    private static let urlTail = try? NSRegularExpression(pattern: "[.,;:!?)\\]}'\">]+$")
    private static let mentionTail = try? NSRegularExpression(pattern: "[.\\-]+$")

    private static func stripping(_ text: String, _ regex: NSRegularExpression?) -> String {
        guard let regex else { return text }
        return regex.stringByReplacingMatches(
            in: text,
            range: NSRange(text.startIndex..., in: text),
            withTemplate: ""
        )
    }

    /// 文本只由链接、邮箱、@提及组成（没有其他文字）时返回 true。
    public static func isOnlyProtectedSpans(_ text: String) -> Bool {
        guard let protectedSpans else { return false }
        let ns = text as NSString
        var plain = ""
        var last = 0
        var found = false
        for match in protectedSpans.matches(in: text, range: NSRange(location: 0, length: ns.length)) {
            var span = ns.substring(with: match.range)
            if match.range(at: 1).location != NSNotFound {
                span = stripping(span, urlTail)
            } else if match.range(at: 3).location != NSNotFound {
                span = stripping(span, mentionTail)
            }
            if span.isEmpty { continue }
            found = true
            plain += ns.substring(with: NSRange(location: last, length: match.range.location - last))
            last = match.range.location + (span as NSString).length
        }
        plain += ns.substring(from: last)
        return found && !hasTranslatableText(plain)
    }

    private static let spanishMarks = try? NSRegularExpression(pattern: "[áéíóúñü¿¡]", options: [.caseInsensitive])
    // 只收录英语里几乎不会出现的西语常用词；与英语重合的词（no/me/a）一律不收。
    private static let spanishWords: Set<String> = [
        "hola", "que", "qué", "como", "cómo", "para", "por", "gracias", "quiero", "estoy", "estas", "estás",
        "esta", "está", "muy", "pero", "donde", "dónde", "buenos", "buenas", "amigo", "amiga", "tal", "con",
        "una", "los", "las", "del", "hoy", "mañana", "bien", "tengo", "puedo", "necesito", "favor", "adiós",
    ]

    private static func looksSpanish(_ text: String) -> Bool {
        if let spanishMarks,
           spanishMarks.firstMatch(in: text, range: NSRange(text.startIndex..., in: text)) != nil {
            return true
        }
        let words = text.lowercased().split(whereSeparator: { !$0.unicodeScalars.contains(where: isLetter) })
            .map(String.init)
        return Set(words.filter { spanishWords.contains($0) }).count >= 2
    }

    /// 轻量识别原文语言：含汉字为中文，含西语重音/倒问号或至少两个西语常用词为西语，否则英语。
    public static func guessLanguage(_ text: String) -> TranslationLanguage {
        for scalar in text.unicodeScalars where (0x4E00...0x9FFF).contains(scalar.value)
            || (0x3400...0x4DBF).contains(scalar.value) || (0x20000...0x2A6DF).contains(scalar.value)
            || (0xF900...0xFAFF).contains(scalar.value) {
            return .zh
        }
        return looksSpanish(text) ? .es : .en
    }

    /// 默认目标语言：界面为西语时译成西语；界面为中文且账号有 `i18n.translation_zh` 权益时译成中文；
    /// 其余界面语言译成英语；与原文相同时改选另一种（避免默认就是“不用翻译”）。
    public static func defaultTarget(
        uiLanguageTag: String,
        source: TranslationLanguage,
        translationZhAllowed: Bool = false
    ) -> TranslationLanguage {
        let tag = uiLanguageTag.lowercased()
        let preferred: TranslationLanguage
        if tag.hasPrefix("es") {
            preferred = .es
        } else if tag.hasPrefix("zh"), translationZhAllowed {
            preferred = .zh
        } else {
            preferred = .en
        }
        if preferred != source { return preferred }
        switch source {
        case .en: return .es
        case .es: return .en
        case .zh: return .en
        }
    }
}
