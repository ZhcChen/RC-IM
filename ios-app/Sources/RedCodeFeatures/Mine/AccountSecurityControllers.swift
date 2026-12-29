import Foundation
import Combine
import RedCodeCore
import RedCodeNetworking

// 登录设备 / 登录记录 / 黑名单 / 注销账号 的状态机，对照 Android
// `LoginDevicesViewModel` / `LoginHistoryViewModel` / `BlockedUsersViewModel` / `DeactivateViewModel`。
// 当前会话通过闭包注入（便于测试），文案走 `L10nMine`。

/// 当前登录会话读取闭包：返回 nil 表示未登录。
public typealias MineSessionProvider = @MainActor @Sendable () -> AuthSession?

private func mineErrorText(_ error: Error, fallbackKey: String) -> String {
    RedCodeUserText.message(for: error, fallbackKey: fallbackKey)
}

// MARK: - 时间文案

/// Android `formatActivityTime`：刚刚 / N 分钟前 / N 小时前 / 昨天 / `MM-dd HH:mm`。
public enum MineActivityTime {
    public static func parse(_ value: String) -> Date? {
        let withFraction = ISO8601DateFormatter()
        withFraction.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        if let date = withFraction.date(from: value) { return date }
        let plain = ISO8601DateFormatter()
        plain.formatOptions = [.withInternetDateTime]
        return plain.date(from: value)
    }

    public static func format(
        _ value: String,
        now: Date = Date(),
        timeZone: TimeZone = .current,
        language: AppLanguage? = nil
    ) -> String {
        guard let date = parse(value) else { return value }
        let seconds = Int(now.timeIntervalSince(date))
        switch seconds {
        case ..<60:
            return RedCodeL10n.string("mine_time_just_now", language: language)
        case ..<3_600:
            return RedCodeL10n.format("mine_time_minutes_ago", seconds / 60, language: language)
        case ..<86_400:
            return RedCodeL10n.format("mine_time_hours_ago", seconds / 3_600, language: language)
        case ..<172_800:
            return RedCodeL10n.string("mine_time_yesterday", language: language)
        default:
            let formatter = DateFormatter()
            formatter.locale = Locale(identifier: "en_US_POSIX")
            formatter.timeZone = timeZone
            formatter.dateFormat = "MM-dd HH:mm"
            return formatter.string(from: date)
        }
    }
}

// MARK: - 登录设备

@MainActor
public final class LoginDevicesController: ObservableObject {
    @Published public private(set) var isLoading = false
    @Published public private(set) var devices: [AuthDeviceInfo] = []
    @Published public private(set) var operatingDeviceID: String?
    @Published public private(set) var errorMessage: String?
    @Published public private(set) var successMessage: String?

    private let api: any AccountSecurityAPIService
    private let currentSession: MineSessionProvider

    public init(api: any AccountSecurityAPIService, currentSession: @escaping MineSessionProvider) {
        self.api = api
        self.currentSession = currentSession
    }

    public var activeDevices: [AuthDeviceInfo] {
        devices.filter(\.isActive)
    }

    public func refresh() async {
        guard let session = currentSession() else {
            errorMessage = RedCodeL10n.string("mine_not_signed_in")
            return
        }
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }
        do {
            devices = try await api.listAuthDevices(token: session.token)
        } catch {
            errorMessage = mineErrorText(error, fallbackKey: "mine_devices_load_failed")
        }
    }

    public func revoke(deviceID: String) async {
        guard operatingDeviceID == nil,
              let device = activeDevices.first(where: { $0.deviceID == deviceID }),
              !device.isCurrent,
              let session = currentSession() else {
            return
        }
        operatingDeviceID = deviceID
        errorMessage = nil
        successMessage = nil
        defer { operatingDeviceID = nil }
        do {
            try await api.revokeAuthDevice(token: session.token, deviceID: deviceID)
            devices.removeAll { $0.deviceID == deviceID }
            successMessage = RedCodeL10n.string("mine_devices_revoked_ok")
        } catch {
            errorMessage = mineErrorText(error, fallbackKey: "mine_devices_revoke_failed")
        }
    }

    public func dismissSuccess() {
        successMessage = nil
    }
}

// MARK: - 登录记录

@MainActor
public final class LoginHistoryController: ObservableObject {
    @Published public private(set) var isLoading = false
    @Published public private(set) var records: [LoginHistoryRecord] = []
    @Published public private(set) var errorMessage: String?

    private let api: any AccountSecurityAPIService
    private let currentSession: MineSessionProvider

    public init(api: any AccountSecurityAPIService, currentSession: @escaping MineSessionProvider) {
        self.api = api
        self.currentSession = currentSession
    }

    public func refresh() async {
        guard let session = currentSession() else {
            errorMessage = RedCodeL10n.string("mine_not_signed_in")
            return
        }
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }
        do {
            records = try await api.loginHistory(token: session.token, userID: session.user.id, limit: 50)
        } catch {
            errorMessage = mineErrorText(error, fallbackKey: "mine_history_load_failed")
        }
    }
}

/// 登录记录行的展示文案（Android `LoginHistoryRecord.deviceLabel/meta/timeLabel`）。
public enum LoginHistoryPresentation {
    public static func deviceLabel(_ record: LoginHistoryRecord, language: AppLanguage? = nil) -> String {
        if let name = record.deviceName { return name }
        switch record.platform?.lowercased() {
        case "android": return RedCodeL10n.string("mine_history_platform_android", language: language)
        case "ios": return RedCodeL10n.string("mine_history_platform_ios", language: language)
        case "macos": return RedCodeL10n.string("mine_history_platform_macos", language: language)
        case "web": return RedCodeL10n.string("mine_history_platform_web", language: language)
        default: return RedCodeL10n.string("mine_history_platform_unknown", language: language)
        }
    }

    public static func meta(_ record: LoginHistoryRecord, language: AppLanguage? = nil) -> String {
        let location = record.locationCity ?? record.ipAddress
        let detail = record.failureReason?.trimmingCharacters(in: .whitespacesAndNewlines).nonEmptyValue
            ?? RedCodeL10n.string("mine_history_success", language: language)
        return "\(location) · \(method(record.loginMethod, language: language)) · \(detail)"
    }

    public static func method(_ raw: String, language: AppLanguage? = nil) -> String {
        switch raw.lowercased() {
        case "password": return RedCodeL10n.string("mine_history_method_password", language: language)
        case "sms": return RedCodeL10n.string("mine_history_method_sms", language: language)
        case "qr": return RedCodeL10n.string("mine_history_method_qr", language: language)
        case "websocket": return RedCodeL10n.string("mine_history_method_websocket", language: language)
        case "refresh": return RedCodeL10n.string("mine_history_method_refresh", language: language)
        default:
            return raw.isEmpty ? RedCodeL10n.string("mine_history_method_unknown", language: language) : raw
        }
    }

    public static func timeLabel(_ record: LoginHistoryRecord, now: Date = Date(), language: AppLanguage? = nil) -> String {
        guard let loginAt = record.loginAt else {
            return RedCodeL10n.string("mine_history_time_unknown", language: language)
        }
        return MineActivityTime.format(loginAt, now: now, language: language)
    }

    /// 设备平台展示名（Android `platformLabel`）。
    public static func platformLabel(_ platform: String, language: AppLanguage? = nil) -> String {
        switch platform.lowercased() {
        case "android": return "Android"
        case "ios": return "iOS"
        case "web": return RedCodeL10n.string("mine_platform_web", language: language)
        case "windows": return "Windows"
        case "macos": return "macOS"
        case "linux": return "Linux"
        default:
            return platform.isEmpty ? RedCodeL10n.string("mine_platform_unknown", language: language) : platform
        }
    }
}

private extension String {
    var nonEmptyValue: String? { isEmpty ? nil : self }
}

// MARK: - 黑名单

@MainActor
public final class BlockedUsersController: ObservableObject {
    @Published public private(set) var isLoading = false
    @Published public private(set) var users: [BlockedUserInfo] = []
    @Published public private(set) var operatingUserID: String?
    @Published public private(set) var errorMessage: String?
    @Published public private(set) var successMessage: String?

    private let api: any AccountSecurityAPIService
    private let currentSession: MineSessionProvider

    public init(api: any AccountSecurityAPIService, currentSession: @escaping MineSessionProvider) {
        self.api = api
        self.currentSession = currentSession
    }

    public func refresh() async {
        guard let session = currentSession() else {
            errorMessage = RedCodeL10n.string("mine_not_signed_in")
            return
        }
        isLoading = true
        errorMessage = nil
        successMessage = nil
        defer { isLoading = false }
        do {
            users = try await api.listBlockedUsers(token: session.token, limit: 50)
        } catch {
            errorMessage = mineErrorText(error, fallbackKey: "mine_blocked_load_failed")
        }
    }

    public func unblock(userID: String) async {
        guard operatingUserID == nil,
              users.contains(where: { $0.userID == userID }),
              let session = currentSession() else {
            return
        }
        operatingUserID = userID
        errorMessage = nil
        successMessage = nil
        defer { operatingUserID = nil }
        do {
            try await api.unblockUser(token: session.token, userID: userID)
            users.removeAll { $0.userID == userID }
            successMessage = RedCodeL10n.string("mine_blocked_unblocked")
        } catch {
            errorMessage = mineErrorText(error, fallbackKey: "mine_blocked_unblock_failed")
        }
    }
}

// MARK: - 注销账号

@MainActor
public final class DeactivateAccountController: ObservableObject {
    @Published public private(set) var confirmation = ""
    @Published public private(set) var agreed = false
    @Published public private(set) var isSubmitting = false
    @Published public private(set) var errorMessage: String?
    @Published public private(set) var isSuccess = false

    public static let maxConfirmationLength = 20

    private let api: any AccountSecurityAPIService
    private let currentSession: MineSessionProvider
    private let language: AppLanguage?

    public init(
        api: any AccountSecurityAPIService,
        currentSession: @escaping MineSessionProvider,
        language: AppLanguage? = nil
    ) {
        self.api = api
        self.currentSession = currentSession
        self.language = language
    }

    /// 需要用户逐字输入的确认短语（随界面语言本地化）。
    public var confirmationPhrase: String {
        RedCodeL10n.string("mine_deactivate_phrase", language: language)
    }

    public var canSubmit: Bool {
        confirmation == confirmationPhrase && agreed && !isSubmitting
    }

    public func setConfirmation(_ value: String) {
        guard value.count <= Self.maxConfirmationLength else { return }
        confirmation = value
        errorMessage = nil
        isSuccess = false
    }

    public func setAgreed(_ value: Bool) {
        agreed = value
        errorMessage = nil
        isSuccess = false
    }

    public func submit() async {
        guard canSubmit else { return }
        guard let session = currentSession() else {
            errorMessage = RedCodeL10n.string("mine_not_signed_in")
            return
        }
        isSubmitting = true
        errorMessage = nil
        defer { isSubmitting = false }
        do {
            _ = try await api.deactivateAccount(token: session.token)
            confirmation = ""
            agreed = false
            isSuccess = true
        } catch {
            errorMessage = mineErrorText(error, fallbackKey: "mine_deactivate_failed")
        }
    }
}
