import Foundation
import RedCodeCore

// 在线状态查询：POST /users/presence，请求 {"user_ids": [...]}（单次最多 200 个），
// 响应 {"presence": [{"user_id", "online", "last_seen_at"}]}；无权查看的 id 不出现在结果中。

public enum PresenceAPIEndpoint: Sendable {
    public static let query = APIEndpoint(method: .post, path: "/users/presence")
    /// 服务端单次查询上限；调用方超出时自行分批。
    public static let maxUserIDsPerRequest = 200
}

/// 单个用户的在线状态快照。
public struct UserPresence: Decodable, Equatable, Sendable {
    public let userID: String
    public let online: Bool
    public let lastSeenAt: Date?
    /// 对方隐藏最后在线时间时（011 FR-024）服务端给的模糊档位：`recently` / `within_week` / `within_month` / `long_ago`；
    /// 可见或旧服务端时为 nil。
    public let lastSeenBucket: String?

    public init(userID: String, online: Bool, lastSeenAt: Date? = nil, lastSeenBucket: String? = nil) {
        self.userID = userID
        self.online = online
        self.lastSeenAt = lastSeenAt
        self.lastSeenBucket = lastSeenBucket
    }

    private enum CodingKeys: String, CodingKey {
        case userID = "user_id"
        case online
        case lastSeenAt = "last_seen_at"
        case lastSeenBucket = "last_seen_bucket"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        userID = try container.decode(String.self, forKey: .userID)
        online = try container.decodeIfPresent(Bool.self, forKey: .online) ?? false
        lastSeenAt = PresenceDateParser.parse(try container.decodeIfPresent(String.self, forKey: .lastSeenAt))
        lastSeenBucket = (try? container.decodeIfPresent(String.self, forKey: .lastSeenBucket))?
            .trimmingCharacters(in: .whitespacesAndNewlines)
            .lowercased()
            .nilIfBlank
    }
}

public struct PresenceQueryRequest: Encodable, Equatable, Sendable {
    public let userIDs: [String]

    public init(userIDs: [String]) {
        self.userIDs = userIDs
    }

    private enum CodingKeys: String, CodingKey {
        case userIDs = "user_ids"
    }
}

/// 兼容顶层 `presence` 与统一响应壳 `data.presence` 两种形态。
public struct PresenceQueryResponse: Decodable, Equatable, Sendable {
    public let presence: [UserPresence]

    public init(presence: [UserPresence]) {
        self.presence = presence
    }

    private enum CodingKeys: String, CodingKey {
        case presence
        case data
    }

    private struct Wrapped: Decodable {
        let presence: [UserPresence]?
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        if let direct = try container.decodeIfPresent([UserPresence].self, forKey: .presence) {
            presence = direct
        } else if let wrapped = try container.decodeIfPresent(Wrapped.self, forKey: .data) {
            presence = wrapped.presence ?? []
        } else {
            presence = []
        }
    }
}

public protocol PresenceAPIService: Sendable {
    /// 查询一批用户（调用方保证不超过 `PresenceAPIEndpoint.maxUserIDsPerRequest`）。
    func fetchPresence(userIDs: [String], token: String) async throws -> [UserPresence]
}

public struct PresenceAPIClient: PresenceAPIService {
    private let apiClient: APIClient

    public init(apiClient: APIClient) {
        self.apiClient = apiClient
    }

    public init(environment: RedCodeEnvironment) {
        self.apiClient = APIClient(environment: environment)
    }

    public func fetchPresence(userIDs: [String], token: String) async throws -> [UserPresence] {
        guard !userIDs.isEmpty else {
            return []
        }
        let response = try await apiClient.post(
            PresenceAPIEndpoint.query,
            body: PresenceQueryRequest(userIDs: userIDs),
            bearerToken: token,
            as: PresenceQueryResponse.self
        )
        return response.presence
    }
}

private enum PresenceDateParser {
    static func parse(_ value: String?) -> Date? {
        guard let value, !value.isEmpty else {
            return nil
        }
        let fractional = ISO8601DateFormatter()
        fractional.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        if let date = fractional.date(from: value) {
            return date
        }
        let plain = ISO8601DateFormatter()
        plain.formatOptions = [.withInternetDateTime]
        return plain.date(from: value)
    }
}

private extension String {
    var nilIfBlank: String? { isEmpty ? nil : self }
}
