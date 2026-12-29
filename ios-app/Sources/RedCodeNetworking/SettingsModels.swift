import Foundation

public struct MessageRuntimeSettings: Codable, Equatable, Sendable {
    public let serverStorageMode: String
    public let contentAuditMode: String
    public let updatedAt: String?
    public let updatedBy: String?

    public init(
        serverStorageMode: String = "persist",
        contentAuditMode: String = "plaintext",
        updatedAt: String? = nil,
        updatedBy: String? = nil
    ) {
        self.serverStorageMode = serverStorageMode.isEmpty ? "persist" : serverStorageMode
        self.contentAuditMode = contentAuditMode.isEmpty ? "plaintext" : contentAuditMode
        self.updatedAt = updatedAt
        self.updatedBy = updatedBy
    }

    public static let defaults = MessageRuntimeSettings()

    public var isRelayOnly: Bool {
        serverStorageMode == "relay_only"
    }

    public var isE2EE: Bool {
        contentAuditMode == "e2ee"
    }

    private enum CodingKeys: String, CodingKey {
        case serverStorageMode = "server_storage_mode"
        case contentAuditMode = "content_audit_mode"
        case updatedAt = "updated_at"
        case updatedBy = "updated_by"
    }
}

/// 注册账号的手机号规则（`GET /settings/general` 的 `account_phone_rule`）：后台开启后才下发。
/// 服务端把账号规范化为「区号 + 本地号码」的纯数字，例如墨西哥 `52` + 10 位。
public struct AccountPhoneRule: Codable, Equatable, Sendable {
    /// 区号，只含数字，不带 `+`。
    public let countryCode: String
    /// 本地号码位数。
    public let localLength: Int

    public init(countryCode: String, localLength: Int) {
        self.countryCode = countryCode
        self.localLength = localLength
    }

    /// 区号必须是纯数字、位数为正，否则视为未下发（保持普通账号输入）。
    public var isUsable: Bool {
        !countryCode.isEmpty && countryCode.allSatisfy(\.isASCIIDigit) && localLength > 0
    }

    private enum CodingKeys: String, CodingKey {
        case countryCode = "country_code"
        case localLength = "local_length"
    }
}

private extension Character {
    var isASCIIDigit: Bool { ("0"..."9").contains(self) }
}

public struct GeneralSettings: Codable, Equatable, Sendable {
    public let appName: String
    public let messageRuntime: MessageRuntimeSettings
    /// 是否允许申请人撤回自己发出的好友申请；旧服务端不返回该字段，按允许处理。
    public let friendRequestWithdrawEnabled: Bool
    /// 注册账号手机号规则；未生效或字段格式不对时为 nil。
    public let accountPhoneRule: AccountPhoneRule?
    /// 后台开关「群成员资料仅群主/管理员可见」（`group_member_profile_admin_only`）；旧服务端缺省或非布尔值按关闭处理。
    public let groupMemberProfileAdminOnly: Bool
    /// 后台开关「设置页我的订阅/兑换码入口按渠道启停」（`subscription_entry_channels`）；
    /// 未返回或格式非法时为 `nil`，客户端默认隐藏入口直至接口显式启用对应渠道。
    public let subscriptionEntryChannels: [String: Bool]?

    public init(
        appName: String = "",
        messageRuntime: MessageRuntimeSettings = .defaults,
        friendRequestWithdrawEnabled: Bool = true,
        accountPhoneRule: AccountPhoneRule? = nil,
        groupMemberProfileAdminOnly: Bool = false,
        subscriptionEntryChannels: [String: Bool]? = nil
    ) {
        self.appName = appName
        self.messageRuntime = messageRuntime
        self.friendRequestWithdrawEnabled = friendRequestWithdrawEnabled
        self.accountPhoneRule = accountPhoneRule
        self.groupMemberProfileAdminOnly = groupMemberProfileAdminOnly
        self.subscriptionEntryChannels = subscriptionEntryChannels
    }

    /// 仅替换应用名，其余字段保持不变。
    public func replacingAppName(_ appName: String) -> GeneralSettings {
        GeneralSettings(
            appName: appName, messageRuntime: messageRuntime,
            friendRequestWithdrawEnabled: friendRequestWithdrawEnabled,
            accountPhoneRule: accountPhoneRule, groupMemberProfileAdminOnly: groupMemberProfileAdminOnly,
            subscriptionEntryChannels: subscriptionEntryChannels
        )
    }

    /// 仅替换“允许撤回好友申请”，其余字段保持不变。
    public func replacingFriendRequestWithdrawEnabled(_ enabled: Bool) -> GeneralSettings {
        GeneralSettings(
            appName: appName, messageRuntime: messageRuntime,
            friendRequestWithdrawEnabled: enabled,
            accountPhoneRule: accountPhoneRule, groupMemberProfileAdminOnly: groupMemberProfileAdminOnly,
            subscriptionEntryChannels: subscriptionEntryChannels
        )
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        appName = try container.decode(String.self, forKey: .appName)
        messageRuntime = try container.decode(MessageRuntimeSettings.self, forKey: .messageRuntime)
        friendRequestWithdrawEnabled =
            try container.decodeIfPresent(Bool.self, forKey: .friendRequestWithdrawEnabled) ?? true
        // 规则字段解析失败不影响其它设置，按未生效处理。
        let rule = try? container.decodeIfPresent(AccountPhoneRule.self, forKey: .accountPhoneRule)
        accountPhoneRule = (rule ?? nil).flatMap { $0.isUsable ? $0 : nil }
        // 开关字段类型不对时不影响其它设置，按关闭处理（标准 IM 行为）。
        groupMemberProfileAdminOnly =
            ((try? container.decodeIfPresent(Bool.self, forKey: .groupMemberProfileAdminOnly)) ?? nil) ?? false
        subscriptionEntryChannels =
            (try? container.decodeIfPresent([String: Bool].self, forKey: .subscriptionEntryChannels)) ?? nil
    }

    private enum CodingKeys: String, CodingKey {
        case appName = "app_name"
        case messageRuntime = "message_runtime"
        case friendRequestWithdrawEnabled = "friend_request_withdraw_enabled"
        case accountPhoneRule = "account_phone_rule"
        case groupMemberProfileAdminOnly = "group_member_profile_admin_only"
        case subscriptionEntryChannels = "subscription_entry_channels"
    }
}

public struct DocumentContent: Codable, Equatable, Sendable {
    public let title: String
    public let content: String
    public let updatedAt: String?

    public init(title: String, content: String, updatedAt: String? = nil) {
        self.title = title
        self.content = content
        self.updatedAt = updatedAt
    }

    private enum CodingKeys: String, CodingKey {
        case title
        case content
        case updatedAt = "updated_at"
    }
}

public struct SubmitFeedbackRequest: Codable, Equatable, Sendable {
    public let content: String
    public let contact: String?

    public init(content: String, contact: String? = nil) throws {
        let trimmedContent = content.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmedContent.isEmpty else {
            throw NetworkFailure(kind: .unknown, message: "反馈内容不能为空")
        }
        self.content = trimmedContent
        self.contact = contact?.trimmingCharacters(in: .whitespacesAndNewlines).nilIfEmpty
    }
}

public struct SubmitFeedbackResponse: Codable, Equatable, Sendable {
    public let success: Bool
    public let message: String

    public init(success: Bool, message: String) {
        self.success = success
        self.message = message
    }
}

public struct AppVersionInfo: Codable, Equatable, Sendable {
    public let id: String
    public let platform: String
    public let version: String
    public let buildNumber: Int
    public let channel: String
    public let downloadKey: String
    public let downloadURL: String?
    public let appStoreURL: String?
    public let fileSize: Int?
    public let checksum: String?
    public let signature: String?
    public let releaseNotes: String?
    public let mandatory: Bool
    public let isActive: Bool
    public let createdAt: String?
    public let updatedAt: String?
    public let releasedAt: String?

    public init(
        id: String,
        platform: String,
        version: String,
        buildNumber: Int,
        channel: String,
        downloadKey: String,
        downloadURL: String? = nil,
        appStoreURL: String? = nil,
        fileSize: Int? = nil,
        checksum: String? = nil,
        signature: String? = nil,
        releaseNotes: String? = nil,
        mandatory: Bool = false,
        isActive: Bool = false,
        createdAt: String? = nil,
        updatedAt: String? = nil,
        releasedAt: String? = nil
    ) {
        self.id = id
        self.platform = platform
        self.version = version
        self.buildNumber = buildNumber
        self.channel = channel
        self.downloadKey = downloadKey
        self.downloadURL = downloadURL
        self.appStoreURL = appStoreURL
        self.fileSize = fileSize
        self.checksum = checksum
        self.signature = signature
        self.releaseNotes = releaseNotes
        self.mandatory = mandatory
        self.isActive = isActive
        self.createdAt = createdAt
        self.updatedAt = updatedAt
        self.releasedAt = releasedAt
    }

    private enum CodingKeys: String, CodingKey {
        case id
        case platform
        case version
        case buildNumber = "build_number"
        case channel
        case downloadKey = "download_key"
        case downloadURL = "download_url"
        case appStoreURL = "app_store_url"
        case fileSize = "file_size"
        case checksum
        case signature
        case releaseNotes = "release_notes"
        case mandatory
        case isActive = "is_active"
        case createdAt = "created_at"
        case updatedAt = "updated_at"
        case releasedAt = "released_at"
    }
}

public struct VersionCheckResult: Codable, Equatable, Sendable {
    public let hasUpdate: Bool
    public let currentVersion: String?
    public let latest: AppVersionInfo?

    public init(
        hasUpdate: Bool,
        currentVersion: String? = nil,
        latest: AppVersionInfo? = nil
    ) {
        self.hasUpdate = hasUpdate
        self.currentVersion = currentVersion
        self.latest = latest
    }

    private enum CodingKeys: String, CodingKey {
        case hasUpdate = "has_update"
        case currentVersion = "current_version"
        case latest = "version"
    }
}

public struct VersionDownloadURLResponse: Codable, Equatable, Sendable {
    public let success: Bool
    public let message: String
    public let version: AppVersionInfo?
    public let downloadURL: String?

    public init(
        success: Bool,
        message: String,
        version: AppVersionInfo? = nil,
        downloadURL: String? = nil
    ) {
        self.success = success
        self.message = message
        self.version = version
        self.downloadURL = downloadURL
    }

    private enum CodingKeys: String, CodingKey {
        case success
        case message
        case version
        case downloadURL = "download_url"
    }
}

private extension String {
    var nilIfEmpty: String? {
        isEmpty ? nil : self
    }
}
