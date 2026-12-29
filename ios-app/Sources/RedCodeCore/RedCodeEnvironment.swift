import Foundation

public enum RedCodeEnvironmentKind: String, CaseIterable, Equatable, Sendable {
    case development
    case test
    case release
}

public struct RedCodeEnvironment: Equatable, Sendable {
    public static let apiBaseURLConfigKey = "REDCODE_API_BASE_URL"
    public static let webSocketURLConfigKey = "REDCODE_WS_URL"

    public let kind: RedCodeEnvironmentKind
    public let apiBaseURL: URL
    public let webSocketURL: URL
    /// 组合根注入的额外 HTTP 请求头（018 T036：桌面端编译版本头 `X-App-Edition` / `X-App-Lang`），由共享
    /// `APIClient` 在默认头之后写入（同名覆盖默认值）。默认为空（iOS 不设置，请求头与之前一致）。
    public private(set) var additionalHTTPHeaders: [String: String] = [:]
    /// 组合根注入的访问令牌恢复入口（018 T091）：共享 `APIClient` 收到 401 时经它刷新令牌并重试一次。
    /// 默认为 nil（不刷新，行为与引入前一致）。相等比较按实例身份。
    public private(set) var accessTokenRecovery: AccessTokenRecovery?

    public init(
        kind: RedCodeEnvironmentKind,
        apiBaseURL: URL,
        webSocketURL: URL
    ) throws {
        guard ["http", "https"].contains(apiBaseURL.scheme?.lowercased()) else {
            throw RedCodeError.configuration("API base URL must use http or https")
        }

        guard ["ws", "wss"].contains(webSocketURL.scheme?.lowercased()) else {
            throw RedCodeError.configuration("WebSocket URL must use ws or wss")
        }

        self.kind = kind
        self.apiBaseURL = apiBaseURL
        self.webSocketURL = webSocketURL
    }

    /// 返回带额外请求头的副本（同名覆盖）。
    public func addingHTTPHeaders(_ headers: [String: String]) -> RedCodeEnvironment {
        var copy = self
        copy.additionalHTTPHeaders.merge(headers) { _, new in new }
        return copy
    }

    /// 返回挂上访问令牌恢复入口的副本（018 T091）。
    public func withAccessTokenRecovery(_ recovery: AccessTokenRecovery?) -> RedCodeEnvironment {
        var copy = self
        copy.accessTokenRecovery = recovery
        return copy
    }

    public static func == (lhs: RedCodeEnvironment, rhs: RedCodeEnvironment) -> Bool {
        lhs.kind == rhs.kind
            && lhs.apiBaseURL == rhs.apiBaseURL
            && lhs.webSocketURL == rhs.webSocketURL
            && lhs.additionalHTTPHeaders == rhs.additionalHTTPHeaders
            && lhs.accessTokenRecovery === rhs.accessTokenRecovery
    }

    public static func simulatorDevelopment() -> RedCodeEnvironment {
        try! RedCodeEnvironment(
            kind: .development,
            apiBaseURL: URL(string: "http://127.0.0.1:8010")!,
            webSocketURL: URL(string: "ws://127.0.0.1:8010/ws")!
        )
    }

    public static func configuredDevelopment(
        processEnvironment: [String: String] = ProcessInfo.processInfo.environment,
        infoDictionary: [String: Any] = Bundle.main.infoDictionary ?? [:]
    ) throws -> RedCodeEnvironment {
        let fallback = simulatorDevelopment()
        let apiValue = firstConfigValue(
            keys: [apiBaseURLConfigKey, "API_BASE_URL"],
            processEnvironment: processEnvironment,
            infoDictionary: infoDictionary
        )
        let wsValue = firstConfigValue(
            keys: [webSocketURLConfigKey, "WS_URL"],
            processEnvironment: processEnvironment,
            infoDictionary: infoDictionary
        )

        guard apiValue != nil || wsValue != nil else {
            return fallback
        }
        guard apiValue != nil, wsValue != nil else {
            throw RedCodeError.configuration("API and WebSocket base URLs must be configured together")
        }

        guard let apiURL = URL(string: apiValue!) else {
            throw RedCodeError.configuration("API base URL is invalid")
        }
        guard let wsURL = URL(string: wsValue!) else {
            throw RedCodeError.configuration("WebSocket URL is invalid")
        }

        return try RedCodeEnvironment(
            kind: .development,
            apiBaseURL: apiURL,
            webSocketURL: wsURL
        )
    }

    private static func firstConfigValue(
        keys: [String],
        processEnvironment: [String: String],
        infoDictionary: [String: Any]
    ) -> String? {
        for key in keys {
            if let value = processEnvironment[key]?.trimmingCharacters(in: .whitespacesAndNewlines),
               !value.isEmpty {
                return value
            }
        }
        for key in keys {
            if let value = infoDictionary[key] as? String {
                let trimmed = value.trimmingCharacters(in: .whitespacesAndNewlines)
                if !trimmed.isEmpty {
                    return trimmed
                }
            }
        }
        return nil
    }
}
