import Foundation

public enum NetworkFailureKind: String, Equatable, Sendable {
    case offline
    case timeout
    case cancelled
    case unauthorized
    case forbidden
    case notFound
    case server
    case decoding
    case invalidResponse
    /// 服务端要求升级客户端（HTTP 426 / `code = 42601`，011 FR-052）；提示界面由后续 UI 任务接入。
    case upgradeRequired
    case unknown
}

public struct NetworkFailure: Error, Equatable, Sendable {
    public let kind: NetworkFailureKind
    public let message: String
    public let statusCode: Int?
    /// 服务端错误体里的业务错误码（`{"code": 40305, ...}`）；没有或无法解析时为 nil。
    public let serverCode: Int?
    /// 限流响应头 `Retry-After`（秒；HTTP 日期按当前时间换算）；没有时为 nil（023 兑换码 42901）。
    /// 不参与相等比较（保持既有比较语义）。
    public let retryAfterSeconds: Int?
    /// 错误体的 JSON 对象（附加字段，如 40930 的 `starts_at`）；非 JSON 时为 nil。不参与相等比较。
    public let errorPayload: JSONValue?

    /// 「群成员资料仅群主/管理员可见」命中：资料卡/用户详情/好友申请被拒（HTTP 403，`code: 40305`）。
    public static let memberProfileRestrictedCode = 40305

    /// 对方的隐私设置“加我方式”不允许添加好友：`POST /friends/requests` 返回 HTTP 403、`code: 40303`（011 FR-024）。
    public static let friendRequestPolicyRejectedCode = 40303

    /// 账号不存在或已删除：登录返回 HTTP 404、`code: 40410`（`api/src/error.rs` `ACCOUNT_DELETED_CODE`）。
    public static let accountDeletedCode = 40410

    public init(
        kind: NetworkFailureKind,
        message: String,
        statusCode: Int? = nil,
        serverCode: Int? = nil,
        retryAfterSeconds: Int? = nil,
        errorPayload: JSONValue? = nil
    ) {
        self.kind = kind
        self.message = message
        self.statusCode = statusCode
        self.serverCode = serverCode
        self.retryAfterSeconds = retryAfterSeconds
        self.errorPayload = errorPayload
    }

    public static func == (lhs: NetworkFailure, rhs: NetworkFailure) -> Bool {
        lhs.kind == rhs.kind && lhs.message == rhs.message && lhs.statusCode == rhs.statusCode && lhs.serverCode == rhs.serverCode
    }

    /// 服务端以错误码 40305 拒绝查看/添加同群普通成员。
    public var isMemberProfileRestricted: Bool {
        serverCode == Self.memberProfileRestrictedCode
    }

    /// 服务端以错误码 40303 拒绝好友申请（对方不接受好友申请）。
    public var isFriendRequestPolicyRejected: Bool {
        serverCode == Self.friendRequestPolicyRejectedCode
    }

    public var isUserRecoverable: Bool {
        switch kind {
        case .offline, .timeout, .server, .unknown:
            true
        case .cancelled, .unauthorized, .forbidden, .notFound, .decoding, .invalidResponse, .upgradeRequired:
            false
        }
    }

    public var recoverySuggestion: String? {
        switch kind {
        case .offline:
            "检查网络连接后重试"
        case .timeout:
            "网络超时，请稍后重试"
        case .server:
            "服务暂时不可用，请稍后重试"
        case .unknown:
            "请稍后重试"
        case .cancelled, .unauthorized, .forbidden, .notFound, .decoding, .invalidResponse, .upgradeRequired:
            nil
        }
    }

    /// 服务端「客户端版本过低」错误码（与 HTTP 426 一起返回）。
    public static let clientUpgradeRequiredCode = 42601
    public static let upgradeRequiredStatusCode = 426

    /// 是否为「客户端版本过低，需要升级」。
    public var isClientUpgradeRequired: Bool { kind == .upgradeRequired }

    /// - Parameter serverCode: 响应体里的业务错误码 `code`；等于 42601 时即使状态码不是 426 也按需要升级处理，
    ///   其它值（如 40305）原样保留在 `serverCode` 供业务判定。
    public static func http(
        statusCode: Int,
        message: String,
        serverCode: Int? = nil,
        retryAfterSeconds: Int? = nil,
        errorPayload: JSONValue? = nil
    ) -> NetworkFailure {
        let kind: NetworkFailureKind = serverCode == clientUpgradeRequiredCode
            ? .upgradeRequired
            : kind(forHTTPStatusCode: statusCode)
        return NetworkFailure(
            kind: kind,
            message: message,
            statusCode: statusCode,
            serverCode: serverCode,
            retryAfterSeconds: retryAfterSeconds,
            errorPayload: errorPayload
        )
    }

    /// 解析 `Retry-After`：非负整数秒，或 HTTP 日期（换算为距 `now` 的秒数，向上取整，不小于 0）。
    public static func retryAfterSeconds(header: String?, now: Date = Date()) -> Int? {
        guard let text = header?.trimmingCharacters(in: .whitespaces), !text.isEmpty else { return nil }
        if let seconds = Int(text) { return seconds >= 0 ? seconds : nil }
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.timeZone = TimeZone(identifier: "GMT")
        formatter.dateFormat = "EEE, dd MMM yyyy HH:mm:ss zzz"
        guard let date = formatter.date(from: text) else { return nil }
        return max(0, Int(date.timeIntervalSince(now).rounded(.up)))
    }

    /// 对象存储直传 / 下载失败的 `message`：只保留状态码占位（`HTTP n`）。
    /// 响应体是 COS / S3 的 XML 或网关 HTML，含存储桶、签名等内部细节，不能当成服务端原文展示（T051 审查 F2）。
    public static func objectStorageMessage(statusCode: Int) -> String {
        "HTTP \(statusCode)"
    }

    public static func transport(_ error: Error) -> NetworkFailure {
        if let failure = error as? NetworkFailure {
            return failure
        }
        guard let urlError = error as? URLError else {
            return NetworkFailure(kind: .unknown, message: error.localizedDescription)
        }

        switch urlError.code {
        case .notConnectedToInternet, .networkConnectionLost, .cannotFindHost, .cannotConnectToHost:
            return NetworkFailure(kind: .offline, message: urlError.localizedDescription)
        case .timedOut:
            return NetworkFailure(kind: .timeout, message: urlError.localizedDescription)
        case .cancelled:
            return NetworkFailure(kind: .cancelled, message: urlError.localizedDescription)
        default:
            return NetworkFailure(kind: .unknown, message: urlError.localizedDescription)
        }
    }

    private static func kind(forHTTPStatusCode statusCode: Int) -> NetworkFailureKind {
        switch statusCode {
        case 401:
            .unauthorized
        case 403:
            .forbidden
        case 404:
            .notFound
        case upgradeRequiredStatusCode:
            .upgradeRequired
        case 500...599:
            .server
        default:
            .unknown
        }
    }
}

extension NetworkFailure: LocalizedError {
    public var errorDescription: String? {
        message
    }
}
