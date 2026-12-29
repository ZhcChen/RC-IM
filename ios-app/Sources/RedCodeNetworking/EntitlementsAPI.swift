import Foundation
import RedCodeCore

// 014 订阅套餐权益（specs/014-subscription-plans、docs/reference/api/subscriptions.md）：
// `GET /users/me/entitlements` 与 WebSocket `entitlements_update`。iOS 与 macOS 共用。
// 客户端只读 `entitlements` 这一层；没有缓存或读取失败按未开通处理（fail closed）。

/// `msg.send_translation` 档位。
public enum SendTranslationTier: String, Equatable, Comparable, Sendable {
    case off
    case optional
    case forced

    public static func < (lhs: SendTranslationTier, rhs: SendTranslationTier) -> Bool {
        let order: [SendTranslationTier] = [.off, .optional, .forced]
        return order.firstIndex(of: lhs)! < order.firstIndex(of: rhs)!
    }
}

/// 有效套餐。
public struct EntitlementPlan: Codable, Equatable, Sendable {
    public let code: String
    public let name: String
    public let startsAt: Date?
    public let expiresAt: Date?

    public init(code: String, name: String = "", startsAt: Date? = nil, expiresAt: Date? = nil) {
        self.code = code
        self.name = name
        self.startsAt = startsAt
        self.expiresAt = expiresAt
    }

    private enum CodingKeys: String, CodingKey {
        case code, name
        case startsAt = "starts_at"
        case expiresAt = "expires_at"
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        code = try c.decode(String.self, forKey: .code)
        name = ((try? c.decodeIfPresent(String.self, forKey: .name)) ?? nil) ?? ""
        startsAt = ((try? c.decodeIfPresent(String.self, forKey: .startsAt)) ?? nil).flatMap(UserSettingsDate.date(from:))
        expiresAt = ((try? c.decodeIfPresent(String.self, forKey: .expiresAt)) ?? nil).flatMap(UserSettingsDate.date(from:))
    }

    public func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encode(code, forKey: .code)
        try c.encode(name, forKey: .name)
        try c.encodeIfPresent(startsAt.map(UserSettingsDate.string(from:)), forKey: .startsAt)
        try c.encodeIfPresent(expiresAt.map(UserSettingsDate.string(from:)), forKey: .expiresAt)
    }
}

/// 账号有效权益（`GET /users/me/entitlements` 响应体；`entitlements_update.data` 同形）。
public struct AccountEntitlements: Codable, Equatable, Sendable {
    public enum Key {
        public static let sendTranslation = "msg.send_translation"
        public static let sendTranslationDefaultPair = "msg.send_translation.default_pair"
        public static let receiveAutoTranslateDefault = "msg.receive_auto_translate_default"
        public static let translationZh = "i18n.translation_zh"
        public static let viewRecalled = "msg.view_recalled"
        public static let peerHistoryView = "chat.peer_history_view"
        /// 已废弃（2026-12-02）：好友申请处理时间与当日通过人数改为所有用户可用（011 T038），客户端不再读取；
        /// 保留键名只为兼容旧代码与服务端数据。
        public static let requestConversionStats = "contacts.request_conversion_stats"
    }

    public let version: String
    public let values: [String: JSONValue]
    public let plans: [EntitlementPlan]
    /// 最早的到期时间：客户端到这个时间点应重新拉取。
    public let nextChangeAt: Date?

    /// 未开通（默认值）。
    public static let none = AccountEntitlements(version: "", values: [:], plans: [], nextChangeAt: nil)

    public init(version: String = "", values: [String: JSONValue] = [:], plans: [EntitlementPlan] = [], nextChangeAt: Date? = nil) {
        self.version = version
        self.values = values
        self.plans = plans
        self.nextChangeAt = nextChangeAt
    }

    // MARK: 读取（未知或类型不对按默认值）

    public func bool(_ key: String) -> Bool { values[key]?.boolValueStrict ?? false }

    /// 撤回原文可见（撤回、为对方删除）。服务端强制。
    public var viewRecalled: Bool { bool(Key.viewRecalled) }
    /// 对方清空 / 删好友 / 删除聊天不影响本侧；可读 `peer-events`。服务端强制。
    public var peerHistoryView: Bool { bool(Key.peerHistoryView) }
    /// 中文特供能力的任一保留类权益（决定“保留原文”相关界面是否出现）。
    public var retainsDeletedMessages: Bool { viewRecalled || peerHistoryView }
    public var receiveAutoTranslateDefault: Bool { bool(Key.receiveAutoTranslateDefault) }
    public var translationZh: Bool { bool(Key.translationZh) }
    /// 已废弃（011 T038）：界面不再按此权益控制好友申请时间与分组，不要新增读取。
    public var requestConversionStats: Bool { bool(Key.requestConversionStats) }

    public var sendTranslation: SendTranslationTier {
        values[Key.sendTranslation]?.stringValue.flatMap(SendTranslationTier.init(rawValue:)) ?? .off
    }

    /// 发送翻译默认语言对（`{"source","target"}`）；没有时 nil。
    public var sendTranslationDefaultPair: (source: String, target: String)? {
        guard case .object(let object)? = values[Key.sendTranslationDefaultPair],
              let source = object["source"]?.stringValue, let target = object["target"]?.stringValue,
              !source.isEmpty, !target.isEmpty, source != target else { return nil }
        return (source, target)
    }

    /// 自动翻译设置页（019 FR-030）按权益显示：开通了任一翻译相关权益。
    public var showsAutoTranslationSettings: Bool {
        sendTranslation != .off || receiveAutoTranslateDefault || translationZh
    }

    public var isEmpty: Bool { plans.isEmpty && !values.values.contains { $0.boolValueStrict == true } }

    // MARK: Codable

    private enum CodingKeys: String, CodingKey {
        case version
        case values = "entitlements"
        case plans
        case nextChangeAt = "next_change_at"
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        version = ((try? c.decodeIfPresent(String.self, forKey: .version)) ?? nil) ?? ""
        values = ((try? c.decodeIfPresent([String: JSONValue].self, forKey: .values)) ?? nil) ?? [:]
        plans = c.decodeLossyArrayIfPresentGaps(EntitlementPlan.self, forKey: .plans) ?? []
        nextChangeAt = ((try? c.decodeIfPresent(String.self, forKey: .nextChangeAt)) ?? nil).flatMap(UserSettingsDate.date(from:))
    }

    public func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encode(version, forKey: .version)
        try c.encode(values, forKey: .values)
        try c.encode(plans, forKey: .plans)
        try c.encodeIfPresent(nextChangeAt.map(UserSettingsDate.string(from:)), forKey: .nextChangeAt)
    }

    public static func == (lhs: AccountEntitlements, rhs: AccountEntitlements) -> Bool {
        lhs.version == rhs.version && lhs.values == rhs.values && lhs.plans == rhs.plans && lhs.nextChangeAt == rhs.nextChangeAt
    }
}

/// WebSocket `entitlements_update`：`reason`（granted / renewed / updated / revoked）、`plan_code`、`data`（完整权益）。
public struct EntitlementsUpdateEvent: Equatable, Sendable {
    public let reason: String
    public let planCode: String
    public let entitlements: AccountEntitlements

    public init(reason: String, planCode: String, entitlements: AccountEntitlements) {
        self.reason = reason
        self.planCode = planCode
        self.entitlements = entitlements
    }

    public init?(event: WebSocketServerEvent) {
        guard event.type == "entitlements_update", let data = event["data"] else { return nil }
        guard case .object = data,
              let bytes = try? JSONEncoder().encode(data),
              let decoded = try? JSONDecoder().decode(AccountEntitlements.self, from: bytes) else { return nil }
        reason = event.stringValue(for: "reason") ?? ""
        planCode = event.stringValue(for: "plan_code") ?? ""
        entitlements = decoded
    }
}

public enum EntitlementsEndpoint: Sendable {
    public static let me = APIEndpoint(method: .get, path: "/users/me/entitlements")
}

public protocol EntitlementsAPIService: Sendable {
    func fetchEntitlements(token: String) async throws -> AccountEntitlements
}

public struct EntitlementsAPIClient: EntitlementsAPIService {
    private let apiClient: APIClient

    public init(apiClient: APIClient) {
        self.apiClient = apiClient
    }

    public init(environment: RedCodeEnvironment) {
        self.apiClient = APIClient(environment: environment)
    }

    public func fetchEntitlements(token: String) async throws -> AccountEntitlements {
        try await apiClient.get(EntitlementsEndpoint.me, bearerToken: token, as: AccountEntitlements.self)
    }
}

extension JSONValue {
    /// 只认 JSON 布尔（不把 "true" 字符串当布尔）。
    var boolValueStrict: Bool? {
        if case .bool(let value) = self { return value }
        return nil
    }
}

// MARK: - 建群结果（019 FR-034）

/// `POST /rooms` 建群的完整结果：直接加入、改发邀请与被拒绝的成员。
public struct CreateGroupResult: Decodable, Equatable, Sendable {
    public let room: RoomInfo
    public let addedUserIDs: [String]
    public let invitedUserIDs: [String]
    public let rejectedUserIDs: [String]

    public init(room: RoomInfo, addedUserIDs: [String] = [], invitedUserIDs: [String] = [], rejectedUserIDs: [String] = []) {
        self.room = room
        self.addedUserIDs = addedUserIDs
        self.invitedUserIDs = invitedUserIDs
        self.rejectedUserIDs = rejectedUserIDs
    }

    private enum CodingKeys: String, CodingKey {
        case room
        case addedUserIDs = "added_user_ids"
        case invitedUserIDs = "invited_user_ids"
        case rejectedUserIDs = "rejected_user_ids"
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        room = try c.decode(RoomInfo.self, forKey: .room)
        addedUserIDs = ((try? c.decodeIfPresent([String].self, forKey: .addedUserIDs)) ?? nil) ?? []
        invitedUserIDs = ((try? c.decodeIfPresent([String].self, forKey: .invitedUserIDs)) ?? nil) ?? []
        rejectedUserIDs = ((try? c.decodeIfPresent([String].self, forKey: .rejectedUserIDs)) ?? nil) ?? []
    }
}

/// 建群并取回拉人结果（旧协议 `RoomAPIService.createGroup` 只返回房间，保持不变）。
public protocol GroupCreationAPIService: Sendable {
    func createGroupWithResult(name: String, description: String?, memberIDs: [String], token: String) async throws -> CreateGroupResult
}

extension RoomAPIClient: GroupCreationAPIService {
    public func createGroupWithResult(
        name: String,
        description: String?,
        memberIDs: [String],
        token: String
    ) async throws -> CreateGroupResult {
        try await apiClient.post(
            RoomAPIEndpoint.rooms,
            body: CreateGroupRoomRequest(name: name, description: description, memberIDs: memberIDs),
            bearerToken: token,
            as: CreateGroupResult.self
        )
    }
}
