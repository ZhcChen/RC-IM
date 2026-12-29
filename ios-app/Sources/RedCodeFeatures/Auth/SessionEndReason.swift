import Foundation
import RedCodeCore
import RedCodeNetworking

/// 会话被动结束（非用户手动退出）的原因（018 T091），登录页据此说明为什么回到了登录页。
///
/// 依据服务端实际返回（`api/src/handlers/auth.rs` `refresh_token`、`services/refresh_tokens.rs`、
/// `services/account_status.rs`；接口契约不变，v3 / v4 服务端相同）：
/// - 刷新令牌缺失：`.sessionExpired`；
/// - 刷新返回 401（`40002`“刷新令牌已过期”）：令牌过期、设备被撤销（其他设备踢下线 / 设备管理移除）、改密码撤销，
///   服务端不区分，统一 `.sessionRevoked`；
/// - 刷新返回 403（`40301`“账户已被封禁”）：`.banned`；
/// - 刷新返回 404（`40401` 用户不存在或已被删除 / `40410`）：`.accountDeleted`；
/// - 原请求 401 的文案是“用户不存在或已被删除”（已删除账号的旧令牌，`account_status.rs`）而刷新随后被拒：`.accountDeleted`。
public enum SessionEndReason: String, Equatable, Sendable, CaseIterable {
    case sessionExpired
    case sessionRevoked
    case banned
    case accountDeleted

    /// 提示标题（简短）。
    public var title: String {
        switch self {
        case .sessionExpired: RedCodeL10n.string("auth_session_expired_title")
        case .sessionRevoked: RedCodeL10n.string("auth_session_revoked_title")
        case .banned: RedCodeL10n.string("auth_account_banned_title")
        case .accountDeleted: RedCodeL10n.string("auth_account_deleted_title")
        }
    }

    /// 提示说明。
    public var detail: String {
        switch self {
        case .sessionExpired: RedCodeL10n.string("auth_session_expired_body")
        case .sessionRevoked: RedCodeL10n.string("auth_session_revoked_body")
        case .banned: RedCodeL10n.string("auth_account_banned_session_body")
        case .accountDeleted: RedCodeL10n.string("auth_account_deleted_session_body")
        }
    }

    /// 单行提示（标题 + 说明），用于只有一行文案的提示条（iOS 登录页）。
    public var message: String {
        RedCodeL10n.format("auth_notice_format", title, detail)
    }

    /// 刷新接口被拒 → 原因；暂时失败（离线、超时、5xx、其它状态码）返回 nil。
    public static func fromRefreshFailure(_ failure: NetworkFailure) -> SessionEndReason? {
        if failure.serverCode == NetworkFailure.accountDeletedCode { return .accountDeleted }
        switch failure.statusCode {
        case 401: return .sessionRevoked
        case 403: return .banned
        case 404: return .accountDeleted
        default: return nil
        }
    }

    /// 原请求 401 携带的线索：已删除账号的旧令牌返回“用户不存在或已被删除”（中文或西语，`X-App-Lang` 决定）。
    public static func hint(from rejection: AccessTokenRejection) -> SessionEndReason? {
        if rejection.serverCode == NetworkFailure.accountDeletedCode { return .accountDeleted }
        guard let message = rejection.message?.trimmingCharacters(in: .whitespacesAndNewlines) else { return nil }
        return deletedAccountMessages.contains(message) ? .accountDeleted : nil
    }

    /// 合并刷新结果与原请求线索：封禁 / 删除以刷新结果为准；刷新只说“令牌失效”时采用更具体的线索。
    static func resolve(refresh: SessionEndReason, hint: SessionEndReason?) -> SessionEndReason {
        switch refresh {
        case .banned, .accountDeleted: refresh
        case .sessionExpired, .sessionRevoked: hint ?? refresh
        }
    }

    /// 服务端已删除账号旧令牌的 401 文案（`DELETED_ACCOUNT_TOKEN_MESSAGE` 及西语对照，`api/src/i18n/error_copy_table.rs`）。
    static let deletedAccountMessages: Set<String> = [
        "用户不存在或已被删除",
        "El usuario no existe o ha sido eliminado",
    ]

    /// 服务端封禁账号登录 / 刷新的 403 文案（`handlers/auth.rs` 及西语对照）。
    static let bannedAccountMessages: Set<String> = [
        "账户已被封禁，无法登录",
        "La cuenta ha sido bloqueada y no se puede iniciar sesión",
    ]

    /// 登录 / 扫码登录被拒的原因是否为账号已被封禁（HTTP 403，文案为服务端封禁提示）。
    public static func isAccountBanned(_ error: Error) -> Bool {
        guard let failure = error as? NetworkFailure, failure.kind == .forbidden else { return false }
        return bannedAccountMessages.contains(failure.message.trimmingCharacters(in: .whitespacesAndNewlines))
    }

    /// 封禁账号登录时的单行提示。
    public static var bannedLoginMessage: String {
        RedCodeL10n.format(
            "auth_notice_format",
            RedCodeL10n.string("auth_account_banned_title"),
            RedCodeL10n.string("auth_account_banned_login_body")
        )
    }
}
