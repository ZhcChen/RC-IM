import Foundation
import RedCodeCore

// 登录设备 / 登录记录 / 黑名单 / 注销账号。
// 路径与字段对照 api/src/routes.rs 与 Android `data/auth/AuthAPIEndpoint.kt`、`data/blocked/`。

public enum AccountSecurityAPIEndpoint: Sendable {
    public static let authDevices = APIEndpoint(method: .get, path: "/auth/devices")
    /// 注销账号：Android `AuthAPIEndpoint.deactivate` 即 `DELETE /users/me`。
    public static let deactivate = APIEndpoint(method: .delete, path: "/users/me")
    public static let blockedBase = "/users/blocked"

    public static func revokeAuthDevice(deviceID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/auth/devices/\(deviceID)/revoke")
    }

    public static func loginHistory(userID: String, limit: Int = 50) -> APIEndpoint {
        APIEndpoint(
            method: .get,
            path: "/users/\(userID)/activity/login-history",
            queryItems: [URLQueryItem(name: "limit", value: String(max(1, limit)))]
        )
    }

    public static func blockedUsers(limit: Int = 50) -> APIEndpoint {
        APIEndpoint(
            method: .get,
            path: blockedBase,
            queryItems: [URLQueryItem(name: "limit", value: String(min(100, max(1, limit))))]
        )
    }

    /// 分页读取黑名单（v3 / v4 服务端均支持 `offset`）。
    public static func blockedUsers(limit: Int, offset: Int) -> APIEndpoint {
        APIEndpoint(
            method: .get,
            path: blockedBase,
            queryItems: [
                URLQueryItem(name: "limit", value: String(min(100, max(1, limit)))),
                URLQueryItem(name: "offset", value: String(max(0, offset))),
            ]
        )
    }

    public static func unblock(userID: String) -> APIEndpoint {
        APIEndpoint(method: .delete, path: "\(blockedBase)/\(userID)")
    }
}

/// `GET /auth/devices` 的单项（服务端 camelCase）。
public struct AuthDeviceInfo: Codable, Equatable, Sendable, Identifiable {
    public let deviceID: String
    public let deviceName: String
    public let platform: String
    public let lastSeenAt: String?
    public let createdAt: String?
    public let revokedAt: String?
    public let isCurrent: Bool

    public var id: String { deviceID }
    public var isActive: Bool { revokedAt == nil }

    public init(
        deviceID: String,
        deviceName: String = "",
        platform: String = "",
        lastSeenAt: String? = nil,
        createdAt: String? = nil,
        revokedAt: String? = nil,
        isCurrent: Bool = false
    ) {
        self.deviceID = deviceID
        self.deviceName = deviceName
        self.platform = platform
        self.lastSeenAt = lastSeenAt
        self.createdAt = createdAt
        self.revokedAt = revokedAt
        self.isCurrent = isCurrent
    }

    private enum CodingKeys: String, CodingKey {
        case deviceID = "deviceId"
        case deviceName
        case platform
        case lastSeenAt
        case createdAt
        case revokedAt
        case isCurrent
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        deviceID = try container.decode(String.self, forKey: .deviceID)
        deviceName = try container.decodeIfPresent(String.self, forKey: .deviceName) ?? ""
        platform = try container.decodeIfPresent(String.self, forKey: .platform) ?? ""
        lastSeenAt = try container.decodeIfPresent(String.self, forKey: .lastSeenAt)
        createdAt = try container.decodeIfPresent(String.self, forKey: .createdAt)
        revokedAt = try container.decodeIfPresent(String.self, forKey: .revokedAt)
        isCurrent = try container.decodeIfPresent(Bool.self, forKey: .isCurrent) ?? false
    }
}

/// `GET /users/{id}/activity/login-history` 的单项（服务端 snake_case）。
public struct LoginHistoryRecord: Codable, Equatable, Sendable, Identifiable {
    public let id: String
    public let ipAddress: String
    public let userAgent: String?
    public let loginMethod: String
    public let loginAt: String?
    public let logoutAt: String?
    public let success: Bool
    public let failureReason: String?
    public let deviceInfo: JSONValue?
    public let locationInfo: JSONValue?

    public init(
        id: String,
        ipAddress: String = "",
        userAgent: String? = nil,
        loginMethod: String = "",
        loginAt: String? = nil,
        logoutAt: String? = nil,
        success: Bool = true,
        failureReason: String? = nil,
        deviceInfo: JSONValue? = nil,
        locationInfo: JSONValue? = nil
    ) {
        self.id = id
        self.ipAddress = ipAddress
        self.userAgent = userAgent
        self.loginMethod = loginMethod
        self.loginAt = loginAt
        self.logoutAt = logoutAt
        self.success = success
        self.failureReason = failureReason
        self.deviceInfo = deviceInfo
        self.locationInfo = locationInfo
    }

    private enum CodingKeys: String, CodingKey {
        case id
        case ipAddress = "ip_address"
        case userAgent = "user_agent"
        case loginMethod = "login_method"
        case loginAt = "login_at"
        case logoutAt = "logout_at"
        case success
        case failureReason = "failure_reason"
        case deviceInfo = "device_info"
        case locationInfo = "location_info"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        id = try container.decode(String.self, forKey: .id)
        ipAddress = try container.decodeIfPresent(String.self, forKey: .ipAddress) ?? ""
        userAgent = try container.decodeIfPresent(String.self, forKey: .userAgent)
        loginMethod = try container.decodeIfPresent(String.self, forKey: .loginMethod) ?? ""
        loginAt = try container.decodeIfPresent(String.self, forKey: .loginAt)
        logoutAt = try container.decodeIfPresent(String.self, forKey: .logoutAt)
        success = try container.decodeIfPresent(Bool.self, forKey: .success) ?? true
        failureReason = try container.decodeIfPresent(String.self, forKey: .failureReason)
        deviceInfo = try container.decodeIfPresent(JSONValue.self, forKey: .deviceInfo)
        locationInfo = try container.decodeIfPresent(JSONValue.self, forKey: .locationInfo)
    }

    /// `device_info.device_name`（Android `BackendLoginHistoryRecord.toDomain`）。
    public var deviceName: String? { Self.string(in: deviceInfo, key: "device_name") }
    /// `device_info.platform`。
    public var platform: String? { Self.string(in: deviceInfo, key: "platform") }
    /// `location_info.city`，缺失时取 `region`。
    public var locationCity: String? {
        Self.string(in: locationInfo, key: "city") ?? Self.string(in: locationInfo, key: "region")
    }

    private static func string(in value: JSONValue?, key: String) -> String? {
        guard case .object(let object)? = value, let text = object[key]?.stringValue else { return nil }
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? nil : trimmed
    }
}

/// `GET /users/blocked` 的单项（服务端 camelCase）。
public struct BlockedUserInfo: Codable, Equatable, Sendable, Identifiable {
    public let userID: String
    public let username: String
    public let nickname: String?
    public let avatarURL: String?
    public let signature: String?
    public let blockedAt: String?

    public var id: String { userID }

    public var displayName: String {
        if let nickname = nickname?.trimmingCharacters(in: .whitespacesAndNewlines), !nickname.isEmpty {
            return nickname
        }
        return username
    }

    public init(
        userID: String,
        username: String,
        nickname: String? = nil,
        avatarURL: String? = nil,
        signature: String? = nil,
        blockedAt: String? = nil
    ) {
        self.userID = userID
        self.username = username
        self.nickname = nickname
        self.avatarURL = avatarURL
        self.signature = signature
        self.blockedAt = blockedAt
    }

    private enum CodingKeys: String, CodingKey {
        case userID = "userId"
        case username
        case nickname
        case avatarURL = "avatarUrl"
        case signature
        case blockedAt
    }
}

struct ListBlockedUsersResponse: Decodable, Sendable {
    let items: [BlockedUserInfo]
    let total: Int?
}

struct AccountActionResponse: Decodable, Sendable {
    let success: Bool
    let message: String?
}

public protocol AccountSecurityAPIService: Sendable {
    func listAuthDevices(token: String) async throws -> [AuthDeviceInfo]
    func revokeAuthDevice(token: String, deviceID: String) async throws
    func loginHistory(token: String, userID: String, limit: Int) async throws -> [LoginHistoryRecord]
    func listBlockedUsers(token: String, limit: Int) async throws -> [BlockedUserInfo]
    func unblockUser(token: String, userID: String) async throws
    /// 返回服务端提示语（可能为空）。
    func deactivateAccount(token: String) async throws -> String
}

public struct AccountSecurityAPIClient: AccountSecurityAPIService {
    private let apiClient: APIClient

    public init(apiClient: APIClient) {
        self.apiClient = apiClient
    }

    public init(environment: RedCodeEnvironment) {
        self.apiClient = APIClient(environment: environment)
    }

    public func listAuthDevices(token: String) async throws -> [AuthDeviceInfo] {
        try await apiClient.get(
            AccountSecurityAPIEndpoint.authDevices,
            bearerToken: token,
            as: [AuthDeviceInfo].self
        )
    }

    public func revokeAuthDevice(token: String, deviceID: String) async throws {
        let response = try await apiClient.post(
            AccountSecurityAPIEndpoint.revokeAuthDevice(deviceID: deviceID),
            bearerToken: token,
            as: AccountActionResponse.self
        )
        guard response.success else {
            throw NetworkFailure(kind: .server, message: response.message.nonEmpty ?? "设备撤销失败")
        }
    }

    public func loginHistory(token: String, userID: String, limit: Int = 50) async throws -> [LoginHistoryRecord] {
        try await apiClient.get(
            AccountSecurityAPIEndpoint.loginHistory(userID: userID, limit: limit),
            bearerToken: token,
            as: [LoginHistoryRecord].self
        )
    }

    public func listBlockedUsers(token: String, limit: Int = 50) async throws -> [BlockedUserInfo] {
        try await apiClient.get(
            AccountSecurityAPIEndpoint.blockedUsers(limit: limit),
            bearerToken: token,
            as: ListBlockedUsersResponse.self
        ).items
    }

    public func unblockUser(token: String, userID: String) async throws {
        try await apiClient.deleteNoResponse(
            AccountSecurityAPIEndpoint.unblock(userID: userID),
            bearerToken: token
        )
    }

    public func deactivateAccount(token: String) async throws -> String {
        let response = try await apiClient.delete(
            AccountSecurityAPIEndpoint.deactivate,
            bearerToken: token,
            as: AccountActionResponse.self
        )
        guard response.success else {
            throw NetworkFailure(kind: .server, message: response.message.nonEmpty ?? "注销失败")
        }
        return response.message ?? ""
    }
}

private extension Optional where Wrapped == String {
    var nonEmpty: String? {
        guard let value = self?.trimmingCharacters(in: .whitespacesAndNewlines), !value.isEmpty else { return nil }
        return value
    }
}
