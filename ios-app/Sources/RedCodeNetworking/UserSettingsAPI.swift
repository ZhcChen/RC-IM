import Foundation
import RedCodeCore

// 011 客户端 v4：用户级服务端设置（FR-024～026：隐私、已读回执、通知总开关、发送链接预览）。
// 契约见 specs/011-client-v4/contracts/api-v4.md「用户设置」；路由不带 `/api` 前缀（与其它 `/users/me/*` 一致）。
// 只在 v4 服务端存在：v3 服务端返回 404（`NetworkFailure.isMissingEndpoint`），由调用方隐藏服务端设置项。

/// `GET /users/me/settings` 的完整设置（缺行时服务端返回全部默认值、`updated_at = null`）。
public struct UserSettings: Codable, Equatable, Sendable {
    /// 最后在线 / 手机号可见范围（smallint 0～2）。
    public enum Visibility: Int, CaseIterable, Sendable {
        case everyone = 0
        case contacts = 1
        case nobody = 2
    }

    /// 谁能加我为好友（smallint 0～2）。
    public enum FriendRequestPolicy: Int, CaseIterable, Sendable {
        case everyone = 0
        case friendsOfFriends = 1
        case nobody = 2
    }

    /// 019 FR-034：谁可以拉我进群（smallint 0～2）。
    public enum GroupInvitePolicy: Int, CaseIterable, Sendable {
        case everyone = 0
        case contacts = 1
        case nobody = 2
    }

    public var lastSeenVisibility: Visibility
    public var phoneVisibility: Visibility
    public var friendRequestPolicy: FriendRequestPolicy
    public var discoverableByPhone: Bool
    public var readReceiptsEnabled: Bool
    public var notifyPrivate: Bool
    public var notifyGroup: Bool
    public var notifyShowPreview: Bool
    public var linkPreviewEnabled: Bool
    /// 019 FR-034：谁可以拉我进群。
    public var groupInvitePolicy: GroupInvitePolicy = .everyone
    /// 019 FR-030：接收消息自动翻译（默认开）。
    public var translateReceiveAuto: Bool = true
    /// 019 FR-030：发出翻译时保留原文（默认开）。
    public var translateKeepOriginal: Bool = true
    /// 019 FR-030：翻译为（`zh` / `en` / `es`）；nil 跟随界面语言。
    public var translateTargetLang: String?
    /// 019 FR-030：不翻译的语言（去重，最多 20 个）。
    public var translateSkipLangs: [String] = []
    /// 多端同步以此为准（新者胜）；从未保存过为 nil。
    public var updatedAt: Date?

    /// 服务端默认值（data-model.md）：手机号默认只对联系人可见，其余全开。
    public static let defaults = UserSettings()

    public init(
        lastSeenVisibility: Visibility = .everyone,
        phoneVisibility: Visibility = .contacts,
        friendRequestPolicy: FriendRequestPolicy = .everyone,
        discoverableByPhone: Bool = true,
        readReceiptsEnabled: Bool = true,
        notifyPrivate: Bool = true,
        notifyGroup: Bool = true,
        notifyShowPreview: Bool = true,
        linkPreviewEnabled: Bool = true,
        updatedAt: Date? = nil
    ) {
        self.lastSeenVisibility = lastSeenVisibility
        self.phoneVisibility = phoneVisibility
        self.friendRequestPolicy = friendRequestPolicy
        self.discoverableByPhone = discoverableByPhone
        self.readReceiptsEnabled = readReceiptsEnabled
        self.notifyPrivate = notifyPrivate
        self.notifyGroup = notifyGroup
        self.notifyShowPreview = notifyShowPreview
        self.linkPreviewEnabled = linkPreviewEnabled
        self.updatedAt = updatedAt
    }

    enum CodingKeys: String, CodingKey {
        case lastSeenVisibility = "last_seen_visibility"
        case phoneVisibility = "phone_visibility"
        case friendRequestPolicy = "friend_request_policy"
        case discoverableByPhone = "discoverable_by_phone"
        case readReceiptsEnabled = "read_receipts_enabled"
        case notifyPrivate = "notify_private"
        case notifyGroup = "notify_group"
        case notifyShowPreview = "notify_show_preview"
        case linkPreviewEnabled = "link_preview_enabled"
        case groupInvitePolicy = "group_invite_policy"
        case translateReceiveAuto = "translate_receive_auto"
        case translateKeepOriginal = "translate_keep_original"
        case translateTargetLang = "translate_target_lang"
        case translateSkipLangs = "translate_skip_langs"
        case updatedAt = "updated_at"
    }

    /// 字段缺失、类型不对或取值越界时取默认值（服务端以后加字段、扩取值不影响读取）。
    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        let fallback = UserSettings.defaults
        lastSeenVisibility = c.settingsInt(.lastSeenVisibility).flatMap(Visibility.init(rawValue:)) ?? fallback.lastSeenVisibility
        phoneVisibility = c.settingsInt(.phoneVisibility).flatMap(Visibility.init(rawValue:)) ?? fallback.phoneVisibility
        friendRequestPolicy = c.settingsInt(.friendRequestPolicy).flatMap(FriendRequestPolicy.init(rawValue:))
            ?? fallback.friendRequestPolicy
        discoverableByPhone = c.settingsBool(.discoverableByPhone) ?? fallback.discoverableByPhone
        readReceiptsEnabled = c.settingsBool(.readReceiptsEnabled) ?? fallback.readReceiptsEnabled
        notifyPrivate = c.settingsBool(.notifyPrivate) ?? fallback.notifyPrivate
        notifyGroup = c.settingsBool(.notifyGroup) ?? fallback.notifyGroup
        notifyShowPreview = c.settingsBool(.notifyShowPreview) ?? fallback.notifyShowPreview
        linkPreviewEnabled = c.settingsBool(.linkPreviewEnabled) ?? fallback.linkPreviewEnabled
        groupInvitePolicy = c.settingsInt(.groupInvitePolicy).flatMap(GroupInvitePolicy.init(rawValue:)) ?? fallback.groupInvitePolicy
        translateReceiveAuto = c.settingsBool(.translateReceiveAuto) ?? fallback.translateReceiveAuto
        translateKeepOriginal = c.settingsBool(.translateKeepOriginal) ?? fallback.translateKeepOriginal
        let target = ((try? c.decodeIfPresent(String.self, forKey: .translateTargetLang)) ?? nil)?
            .trimmingCharacters(in: .whitespacesAndNewlines)
        translateTargetLang = (target?.isEmpty ?? true) ? nil : target
        translateSkipLangs = ((try? c.decodeIfPresent([String].self, forKey: .translateSkipLangs)) ?? nil) ?? []
        updatedAt = c.settingsDate(.updatedAt)
    }

    public func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encode(lastSeenVisibility.rawValue, forKey: .lastSeenVisibility)
        try c.encode(phoneVisibility.rawValue, forKey: .phoneVisibility)
        try c.encode(friendRequestPolicy.rawValue, forKey: .friendRequestPolicy)
        try c.encode(discoverableByPhone, forKey: .discoverableByPhone)
        try c.encode(readReceiptsEnabled, forKey: .readReceiptsEnabled)
        try c.encode(notifyPrivate, forKey: .notifyPrivate)
        try c.encode(notifyGroup, forKey: .notifyGroup)
        try c.encode(notifyShowPreview, forKey: .notifyShowPreview)
        try c.encode(linkPreviewEnabled, forKey: .linkPreviewEnabled)
        try c.encode(groupInvitePolicy.rawValue, forKey: .groupInvitePolicy)
        try c.encode(translateReceiveAuto, forKey: .translateReceiveAuto)
        try c.encode(translateKeepOriginal, forKey: .translateKeepOriginal)
        try c.encodeIfPresent(translateTargetLang, forKey: .translateTargetLang)
        try c.encode(translateSkipLangs, forKey: .translateSkipLangs)
        try c.encodeIfPresent(updatedAt.map(UserSettingsDate.string(from:)), forKey: .updatedAt)
    }

    /// 本地先套用一次部分更新（乐观更新），未提及的字段不变。
    public func applying(_ patch: UserSettingsPatch) -> UserSettings {
        var next = self
        if let value = patch.lastSeenVisibility { next.lastSeenVisibility = value }
        if let value = patch.phoneVisibility { next.phoneVisibility = value }
        if let value = patch.friendRequestPolicy { next.friendRequestPolicy = value }
        if let value = patch.discoverableByPhone { next.discoverableByPhone = value }
        if let value = patch.readReceiptsEnabled { next.readReceiptsEnabled = value }
        if let value = patch.notifyPrivate { next.notifyPrivate = value }
        if let value = patch.notifyGroup { next.notifyGroup = value }
        if let value = patch.notifyShowPreview { next.notifyShowPreview = value }
        if let value = patch.linkPreviewEnabled { next.linkPreviewEnabled = value }
        if let value = patch.groupInvitePolicy { next.groupInvitePolicy = value }
        if let value = patch.translateReceiveAuto { next.translateReceiveAuto = value }
        if let value = patch.translateKeepOriginal { next.translateKeepOriginal = value }
        if let value = patch.translateTargetLang { next.translateTargetLang = value }
        if let value = patch.translateSkipLangs { next.translateSkipLangs = value }
        return next
    }
}

/// `PATCH /users/me/settings` 的请求体：只编码非 nil 字段（服务端拒绝未知字段，至少要有一个字段）。
public struct UserSettingsPatch: Encodable, Equatable, Sendable {
    public var lastSeenVisibility: UserSettings.Visibility?
    public var phoneVisibility: UserSettings.Visibility?
    public var friendRequestPolicy: UserSettings.FriendRequestPolicy?
    public var discoverableByPhone: Bool?
    public var readReceiptsEnabled: Bool?
    public var notifyPrivate: Bool?
    public var notifyGroup: Bool?
    public var notifyShowPreview: Bool?
    public var linkPreviewEnabled: Bool?
    /// 019 FR-034。
    public var groupInvitePolicy: UserSettings.GroupInvitePolicy?
    /// 019 FR-030 翻译设置。
    public var translateReceiveAuto: Bool?
    public var translateKeepOriginal: Bool?
    /// `.some(nil)` 表示清除（跟随界面语言）；nil 表示不改。
    public var translateTargetLang: String??
    public var translateSkipLangs: [String]?

    public init(
        lastSeenVisibility: UserSettings.Visibility? = nil,
        phoneVisibility: UserSettings.Visibility? = nil,
        friendRequestPolicy: UserSettings.FriendRequestPolicy? = nil,
        discoverableByPhone: Bool? = nil,
        readReceiptsEnabled: Bool? = nil,
        notifyPrivate: Bool? = nil,
        notifyGroup: Bool? = nil,
        notifyShowPreview: Bool? = nil,
        linkPreviewEnabled: Bool? = nil,
        groupInvitePolicy: UserSettings.GroupInvitePolicy? = nil,
        translateReceiveAuto: Bool? = nil,
        translateKeepOriginal: Bool? = nil,
        translateTargetLang: String?? = nil,
        translateSkipLangs: [String]? = nil
    ) {
        self.groupInvitePolicy = groupInvitePolicy
        self.translateReceiveAuto = translateReceiveAuto
        self.translateKeepOriginal = translateKeepOriginal
        self.translateTargetLang = translateTargetLang
        self.translateSkipLangs = translateSkipLangs
        self.lastSeenVisibility = lastSeenVisibility
        self.phoneVisibility = phoneVisibility
        self.friendRequestPolicy = friendRequestPolicy
        self.discoverableByPhone = discoverableByPhone
        self.readReceiptsEnabled = readReceiptsEnabled
        self.notifyPrivate = notifyPrivate
        self.notifyGroup = notifyGroup
        self.notifyShowPreview = notifyShowPreview
        self.linkPreviewEnabled = linkPreviewEnabled
    }

    public var isEmpty: Bool { self == UserSettingsPatch() }

    public static func == (lhs: UserSettingsPatch, rhs: UserSettingsPatch) -> Bool {
        lhs.lastSeenVisibility == rhs.lastSeenVisibility
            && lhs.phoneVisibility == rhs.phoneVisibility
            && lhs.friendRequestPolicy == rhs.friendRequestPolicy
            && lhs.discoverableByPhone == rhs.discoverableByPhone
            && lhs.readReceiptsEnabled == rhs.readReceiptsEnabled
            && lhs.notifyPrivate == rhs.notifyPrivate
            && lhs.notifyGroup == rhs.notifyGroup
            && lhs.notifyShowPreview == rhs.notifyShowPreview
            && lhs.linkPreviewEnabled == rhs.linkPreviewEnabled
            && lhs.groupInvitePolicy == rhs.groupInvitePolicy
            && lhs.translateReceiveAuto == rhs.translateReceiveAuto
            && lhs.translateKeepOriginal == rhs.translateKeepOriginal
            && lhs.translateTargetLang == rhs.translateTargetLang
            && lhs.translateSkipLangs == rhs.translateSkipLangs
    }

    public func encode(to encoder: Encoder) throws {
        typealias Keys = UserSettings.CodingKeys
        var c = encoder.container(keyedBy: Keys.self)
        try c.encodeIfPresent(lastSeenVisibility?.rawValue, forKey: .lastSeenVisibility)
        try c.encodeIfPresent(phoneVisibility?.rawValue, forKey: .phoneVisibility)
        try c.encodeIfPresent(friendRequestPolicy?.rawValue, forKey: .friendRequestPolicy)
        try c.encodeIfPresent(discoverableByPhone, forKey: .discoverableByPhone)
        try c.encodeIfPresent(readReceiptsEnabled, forKey: .readReceiptsEnabled)
        try c.encodeIfPresent(notifyPrivate, forKey: .notifyPrivate)
        try c.encodeIfPresent(notifyGroup, forKey: .notifyGroup)
        try c.encodeIfPresent(notifyShowPreview, forKey: .notifyShowPreview)
        try c.encodeIfPresent(linkPreviewEnabled, forKey: .linkPreviewEnabled)
        try c.encodeIfPresent(groupInvitePolicy?.rawValue, forKey: .groupInvitePolicy)
        try c.encodeIfPresent(translateReceiveAuto, forKey: .translateReceiveAuto)
        try c.encodeIfPresent(translateKeepOriginal, forKey: .translateKeepOriginal)
        if let target = translateTargetLang {
            // `.some(nil)` 编码为 null：清除“翻译为”，跟随界面语言。
            try c.encode(target, forKey: .translateTargetLang)
        }
        try c.encodeIfPresent(translateSkipLangs, forKey: .translateSkipLangs)
    }
}

/// `POST /users/me/settings/notifications/reset` 的响应：完整设置 + 被恢复的会话数。
public struct UserSettingsResetResult: Decodable, Equatable, Sendable {
    public let settings: UserSettings
    public let roomsReset: Int

    public init(settings: UserSettings, roomsReset: Int) {
        self.settings = settings
        self.roomsReset = roomsReset
    }

    private enum CodingKeys: String, CodingKey { case roomsReset = "rooms_reset" }

    public init(from decoder: Decoder) throws {
        settings = try UserSettings(from: decoder)
        let c = try decoder.container(keyedBy: CodingKeys.self)
        roomsReset = c.settingsInt(.roomsReset) ?? 0
    }
}

/// WebSocket `user_settings_update`：平铺全部字段 + `room_notifications_reset`。
public struct UserSettingsUpdateEvent: Equatable, Sendable {
    public let settings: UserSettings
    /// 同时把本人全部会话的通知设置恢复为默认（客户端应刷新会话列表）。
    public let roomNotificationsReset: Bool

    public init(settings: UserSettings, roomNotificationsReset: Bool) {
        self.settings = settings
        self.roomNotificationsReset = roomNotificationsReset
    }

    /// 从事件字段解码；不是该事件时返回 nil。
    public init?(event: WebSocketServerEvent) {
        guard event.type == "user_settings_update",
              let data = try? JSONEncoder().encode(event.fields),
              let settings = try? JSONDecoder().decode(UserSettings.self, from: data) else { return nil }
        self.settings = settings
        roomNotificationsReset = event.boolValue(for: "room_notifications_reset") ?? false
    }
}

public enum UserSettingsEndpoint: Sendable {
    public static let settings = APIEndpoint(method: .get, path: "/users/me/settings")
    public static let update = APIEndpoint(method: .patch, path: "/users/me/settings")
    public static let resetNotifications = APIEndpoint(method: .post, path: "/users/me/settings/notifications/reset")
}

public protocol UserSettingsAPIService: Sendable {
    func fetchUserSettings(token: String) async throws -> UserSettings
    func updateUserSettings(_ patch: UserSettingsPatch, token: String) async throws -> UserSettings
    func resetNotificationSettings(token: String) async throws -> UserSettingsResetResult
}

public struct UserSettingsAPIClient: UserSettingsAPIService {
    private let apiClient: APIClient

    public init(apiClient: APIClient) {
        self.apiClient = apiClient
    }

    public init(environment: RedCodeEnvironment) {
        self.apiClient = APIClient(environment: environment)
    }

    public func fetchUserSettings(token: String) async throws -> UserSettings {
        try await apiClient.get(UserSettingsEndpoint.settings, bearerToken: token, as: UserSettings.self)
    }

    public func updateUserSettings(_ patch: UserSettingsPatch, token: String) async throws -> UserSettings {
        try await apiClient.patch(UserSettingsEndpoint.update, body: patch, bearerToken: token, as: UserSettings.self)
    }

    public func resetNotificationSettings(token: String) async throws -> UserSettingsResetResult {
        try await apiClient.post(UserSettingsEndpoint.resetNotifications, bearerToken: token, as: UserSettingsResetResult.self)
    }
}

/// RFC 3339 时间读写（带或不带小数秒）。
enum UserSettingsDate {
    static func date(from text: String) -> Date? {
        let fractional = ISO8601DateFormatter()
        fractional.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        if let date = fractional.date(from: text) { return date }
        let plain = ISO8601DateFormatter()
        plain.formatOptions = [.withInternetDateTime]
        return plain.date(from: text)
    }

    static func string(from date: Date) -> String {
        let formatter = ISO8601DateFormatter()
        formatter.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        return formatter.string(from: date)
    }
}

private extension KeyedDecodingContainer {
    func settingsInt(_ key: Key) -> Int? {
        if let value = try? decodeIfPresent(Int.self, forKey: key) { return value }
        if let value = try? decodeIfPresent(String.self, forKey: key) { return Int(value) }
        return nil
    }

    func settingsBool(_ key: Key) -> Bool? {
        (try? decodeIfPresent(Bool.self, forKey: key)) ?? nil
    }

    func settingsDate(_ key: Key) -> Date? {
        guard let text = (try? decodeIfPresent(String.self, forKey: key)) ?? nil, !text.isEmpty else { return nil }
        return UserSettingsDate.date(from: text)
    }
}
