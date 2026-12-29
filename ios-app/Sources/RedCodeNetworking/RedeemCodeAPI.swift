import Foundation
import RedCodeCore

// 023 兑换码（specs/023-redeem-codes/plan.md“接口合同”）：用户端 `POST /api/redeem-codes/redeem`。iOS 与 macOS 共用。
// 码的规范化与服务端一致：去首尾空白、去掉空格与 `-`、转大写；显示按 4 位分组。服务端以自己的规范化为准。

public enum RedeemCode {
    /// 提交前的规范化：去掉所有空白与 `-`（含全角破折号类常见分隔符），转大写。
    public static func normalize(_ raw: String) -> String {
        let separators: Set<Character> = ["-", "‐", "‑", "‒", "–", "—", "－"]
        return String(raw.filter { !$0.isWhitespace && !separators.contains($0) }).uppercased()
    }

    /// 显示用分组：规范化后每 4 位以 `-` 连接（`ABCDEFGH` → `ABCD-EFGH`）。
    public static func grouped(_ raw: String, size: Int = 4) -> String {
        let code = Array(normalize(raw))
        guard size > 0, code.count > size else { return String(code) }
        return stride(from: 0, to: code.count, by: size)
            .map { String(code[$0..<min($0 + size, code.count)]) }
            .joined(separator: "-")
    }
}

/// 兑换得到的套餐。
public struct RedeemedPlan: Codable, Equatable, Sendable {
    public let code: String
    public let name: String

    public init(code: String, name: String) {
        self.code = code
        self.name = name
    }

    /// 显示名：没有名称时用套餐代码。
    public var displayName: String { name.isEmpty ? code : name }

    private enum CodingKeys: String, CodingKey { case code, name }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        code = ((try? c.decodeIfPresent(String.self, forKey: .code)) ?? nil) ?? ""
        name = ((try? c.decodeIfPresent(String.self, forKey: .name)) ?? nil) ?? ""
    }
}

/// 兑换成功结果。合同写明“项目统一响应信封内的 data”：同时接受裸对象与 `{"data": {...}}`。
public struct RedeemCodeResult: Decodable, Equatable, Sendable {
    public let rewardType: String
    public let plan: RedeemedPlan
    /// 码的时长（天）；nil 表示长期码。
    public let durationDays: Int?
    /// 兑换后的到期时间；长期时为 nil。
    public let expiresAt: Date?
    /// 兑换后是否长期。
    public let permanent: Bool
    /// 是否在已有开通上顺延。
    public let extended: Bool

    public init(
        rewardType: String = "subscription_plan",
        plan: RedeemedPlan,
        durationDays: Int?,
        expiresAt: Date?,
        permanent: Bool,
        extended: Bool
    ) {
        self.rewardType = rewardType
        self.plan = plan
        self.durationDays = durationDays
        self.expiresAt = expiresAt
        self.permanent = permanent
        self.extended = extended
    }

    private enum CodingKeys: String, CodingKey {
        case data
        case rewardType = "reward_type"
        case plan
        case durationDays = "duration_days"
        case expiresAt = "expires_at"
        case permanent
        case extended
    }

    public init(from decoder: Decoder) throws {
        let outer = try decoder.container(keyedBy: CodingKeys.self)
        let c: KeyedDecodingContainer<CodingKeys>
        if !outer.contains(.rewardType), !outer.contains(.plan), outer.contains(.data) {
            c = try outer.nestedContainer(keyedBy: CodingKeys.self, forKey: .data)
        } else {
            c = outer
        }
        rewardType = ((try? c.decodeIfPresent(String.self, forKey: .rewardType)) ?? nil) ?? "subscription_plan"
        plan = try c.decode(RedeemedPlan.self, forKey: .plan)
        durationDays = (try? c.decodeIfPresent(Int.self, forKey: .durationDays)) ?? nil
        expiresAt = ((try? c.decodeIfPresent(String.self, forKey: .expiresAt)) ?? nil).flatMap(UserSettingsDate.date(from:))
        // 缺 `permanent` 时按“没有到期时间即长期”推断。
        permanent = ((try? c.decodeIfPresent(Bool.self, forKey: .permanent)) ?? nil) ?? (expiresAt == nil)
        extended = ((try? c.decodeIfPresent(Bool.self, forKey: .extended)) ?? nil) ?? false
    }
}

/// 兑换失败原因（按合同错误码区分；界面按此显示本地化提示）。
public enum RedeemCodeFailure: Equatable, Sendable {
    /// 40430 兑换码不存在。
    case notFound
    /// 40930 未到开始时间（响应可能带 `starts_at`）。
    case notStarted(startsAt: Date?)
    /// 41031 已过有效期。
    case expired
    /// 41032 次数已用完。
    case exhausted
    /// 41033 已作废。
    case voided
    /// 40931 本账号已兑换过该码。
    case alreadyRedeemed
    /// 40932 已长期拥有该套餐。
    case alreadyPermanent
    /// 40933 套餐不可用。
    case planUnavailable
    /// 42901 限流（`Retry-After` 秒数）。
    case rateLimited(retryAfter: Int?)
    /// 42201 格式不合法（空或超长）。
    case invalidFormat
    /// 服务端没有兑换接口（未上线：404 无业务码 / 405）。
    case unsupported
    /// 网络不可用或超时。
    case network
    /// 其他错误（含未知业务码）。
    case unknown(serverCode: Int?)

    public enum Code {
        public static let notFound = 40430
        public static let notStarted = 40930
        public static let alreadyRedeemed = 40931
        public static let alreadyPermanent = 40932
        public static let planUnavailable = 40933
        public static let expired = 41031
        public static let exhausted = 41032
        public static let voided = 41033
        public static let rateLimited = 42901
        public static let invalidFormat = 42201
    }

    public init(_ error: Error) {
        guard let failure = error as? NetworkFailure else {
            self = .unknown(serverCode: nil)
            return
        }
        switch failure.serverCode {
        case Code.notFound: self = .notFound
        case Code.notStarted: self = .notStarted(startsAt: Self.startsAt(in: failure.errorPayload))
        case Code.alreadyRedeemed: self = .alreadyRedeemed
        case Code.alreadyPermanent: self = .alreadyPermanent
        case Code.planUnavailable: self = .planUnavailable
        case Code.expired: self = .expired
        case Code.exhausted: self = .exhausted
        case Code.voided: self = .voided
        case Code.rateLimited: self = .rateLimited(retryAfter: failure.retryAfterSeconds)
        case Code.invalidFormat: self = .invalidFormat
        case let other?:
            self = failure.statusCode == 429 ? .rateLimited(retryAfter: failure.retryAfterSeconds) : .unknown(serverCode: other)
        case nil:
            if failure.statusCode == 429 {
                self = .rateLimited(retryAfter: failure.retryAfterSeconds)
            } else if failure.isMissingEndpoint {
                self = .unsupported
            } else if failure.kind == .offline || failure.kind == .timeout {
                self = .network
            } else {
                self = .unknown(serverCode: nil)
            }
        }
    }

    /// 40930 的开始时间：顶层 `starts_at`，或 `details` / `data` 对象里的 `starts_at`。
    static func startsAt(in payload: JSONValue?) -> Date? {
        guard case .object(let object)? = payload else { return nil }
        var candidates: [JSONValue?] = [object["starts_at"]]
        for key in ["details", "data"] {
            if case .object(let nested)? = object[key] { candidates.append(nested["starts_at"]) }
        }
        for candidate in candidates {
            if let text = candidate?.stringValue, let date = UserSettingsDate.date(from: text) { return date }
        }
        return nil
    }
}

public enum RedeemCodeEndpoint: Sendable {
    public static let redeem = APIEndpoint(method: .post, path: "/api/redeem-codes/redeem")
}

public protocol RedeemCodeAPIService: Sendable {
    /// 兑换。`code` 由实现规范化后提交；失败抛出 `NetworkFailure`（用 `RedeemCodeFailure(_:)` 映射）。
    func redeem(code: String, token: String) async throws -> RedeemCodeResult
}

struct RedeemCodeRequest: Encodable, Sendable {
    let code: String
}

public struct RedeemCodeAPIClient: RedeemCodeAPIService {
    private let apiClient: APIClient

    public init(apiClient: APIClient) {
        self.apiClient = apiClient
    }

    public init(environment: RedCodeEnvironment) {
        self.apiClient = APIClient(environment: environment)
    }

    public func redeem(code: String, token: String) async throws -> RedeemCodeResult {
        try await apiClient.post(
            RedeemCodeEndpoint.redeem,
            body: RedeemCodeRequest(code: RedeemCode.normalize(code)),
            bearerToken: token,
            as: RedeemCodeResult.self
        )
    }
}
