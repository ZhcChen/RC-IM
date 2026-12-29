import Foundation
import RedCodeNetworking

// v4 系统页（011 T031）的纯逻辑：权限引导、空 / 错 / 加载态选择、手机号输入提示。
// 只决定显示什么；请求、权限申请与跳转沿用现有控制器。

// MARK: - 权限引导

/// 需要引导的系统权限（原型 `perm/notify`；相机 / 相册 / 麦克风按同一版式）。
public enum V4PermissionKind: String, CaseIterable, Sendable {
    case notification
    case camera
    case photos
    case microphone

    /// 原型图标名。
    public var icon: String {
        switch self {
        case .notification: "bell"
        case .camera: "camera"
        case .photos: "image"
        case .microphone: "mic"
        }
    }
}

/// 归一后的权限状态（各系统框架的状态枚举在这里收口，便于单测）。
public enum V4PermissionState: Sendable, Equatable {
    /// 还没请求过：可以直接拉起系统授权框。
    case notDetermined
    /// 用户拒绝或受限：只能去系统设置。
    case denied
    /// 已允许（含相册“部分照片”）。
    case authorized

    public init(_ status: NotificationAuthorizationStatus) {
        switch status {
        case .notDetermined: self = .notDetermined
        case .denied: self = .denied
        case .authorized: self = .authorized
        }
    }

    public init(_ status: MicrophonePermissionStatus) {
        switch status {
        case .undetermined: self = .notDetermined
        case .denied: self = .denied
        case .granted: self = .authorized
        }
    }

    /// 相机 / 相册等 AVFoundation、Photos 授权的原始值（0 未决定、1 受限、2 拒绝、3 允许、4 部分允许）。
    public init(systemAuthorizationRawValue raw: Int) {
        switch raw {
        case 0: self = .notDetermined
        case 3, 4: self = .authorized
        default: self = .denied
        }
    }
}

/// 引导页主按钮动作。
public enum V4PermissionAction: Sendable, Equatable {
    /// 拉起系统授权框（原型“去开启”）。
    case request
    /// 打开系统设置（原型“去系统设置”）。
    case openSettings
}

/// 权限引导页的内容（原型 `permView`）：标题、说明、三步说明、主按钮。已允许时不显示引导。
public struct V4PermissionGuide: Sendable, Equatable {
    public let kind: V4PermissionKind
    public let blocked: Bool
    public let titleKey: String
    public let bodyKey: String
    public let stepKeys: [String]
    public let action: V4PermissionAction
    public let actionKey: String

    public static func make(kind: V4PermissionKind, state: V4PermissionState) -> V4PermissionGuide? {
        switch state {
        case .authorized:
            return nil
        case .notDetermined:
            return V4PermissionGuide(
                kind: kind,
                blocked: false,
                titleKey: "v4_perm_\(kind.rawValue)_title",
                bodyKey: "v4_perm_\(kind.rawValue)_body",
                stepKeys: ["v4_perm_step_request_1", "v4_perm_step_request_2", "v4_perm_step_request_3"],
                action: .request,
                actionKey: "v4_perm_enable"
            )
        case .denied:
            return V4PermissionGuide(
                kind: kind,
                blocked: true,
                titleKey: "v4_perm_\(kind.rawValue)_blocked_title",
                bodyKey: "v4_perm_\(kind.rawValue)_blocked_body",
                stepKeys: ["v4_perm_step_settings_1", "v4_perm_\(kind.rawValue)_settings_step", "v4_perm_step_settings_3"],
                action: .openSettings,
                actionKey: "v4_perm_open_settings"
            )
        }
    }
}

// MARK: - 空 / 错 / 加载态

/// 列表类页面的状态选择（三端一致的规则）：
/// - 有内容就显示内容（刷新失败只给轻提示，不把已有内容换成错误页）；
/// - 没有内容时：正在加载 → 加载态；有错误 → 错误态（带重试）；已加载过 → 空态；
/// - 还没开始加载（首次进入、尚未发请求）也显示加载态，避免先闪一下空态。
public enum V4ContentPhase: Equatable, Sendable {
    case loading
    case error(String)
    case empty
    case content

    public static func resolve(isLoading: Bool, hasLoaded: Bool, errorMessage: String?, isEmpty: Bool) -> V4ContentPhase {
        if !isEmpty { return .content }
        if isLoading { return .loading }
        if let errorMessage, !errorMessage.isEmpty { return .error(errorMessage) }
        return hasLoaded ? .empty : .loading
    }
}

// MARK: - 手机号输入

/// 手机号输入框下方的提示（原型 `phoneHint`）：位数够了显示保存后的登录名，不够显示还差几位。
public enum V4PhoneInputHint {
    public static func text(localNumber: String, rule: AccountPhoneRule) -> String {
        if localNumber.isEmpty {
            return RedCodeL10n.format("v4_auth_phone_local_hint", rule.localLength)
        }
        if AccountPhoneInput.isComplete(localNumber, rule: rule) {
            return RedCodeL10n.format("v4_auth_phone_saved_as", AccountPhoneInput.fullAccount(localNumber: localNumber, rule: rule))
        }
        return RedCodeL10n.format("v4_auth_phone_remaining", max(rule.localLength - localNumber.count, 0))
    }
}

// MARK: - 更新

/// 强制更新阻断页的说明文字：有版本号时写明当前与目标版本，否则用通用说明。
public enum V4UpdateCopy {
    public static func forcedBody(currentVersion: String, target: AppVersionInfo?) -> String {
        if let target {
            return RedCodeL10n.format("v4_update_forced_body", currentVersion, target.version)
        }
        return RedCodeL10n.string("update_forced_body")
    }

    /// 更新说明按行拆分（去掉空行与行首的列表符号），原型以列表展示。
    public static func noteLines(_ notes: String?) -> [String] {
        guard let notes else { return [] }
        return notes
            .split(whereSeparator: \.isNewline)
            .map { line in
                var text = line.trimmingCharacters(in: .whitespaces)
                for marker in ["- ", "* ", "• ", "· "] where text.hasPrefix(marker) {
                    text.removeFirst(marker.count)
                }
                return text.trimmingCharacters(in: .whitespaces)
            }
            .filter { !$0.isEmpty }
    }
}
