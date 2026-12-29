import Foundation
import Combine
import RedCodeNetworking

/// 登录 / 注册表单状态机，对照 Android `AuthViewModel`：
/// - 未勾选协议点击提交：弹“请先阅读并同意”提示，不会代替用户勾选，也不会发请求。
/// - 注册：昵称 <= 50 字、两次密码一致；密码至少 6 位。
/// - 请求失败的文案沿用 `AuthController` 的错误映射。
public enum AuthMode: String, CaseIterable, Identifiable, Sendable {
    case login
    case register

    public var id: String { rawValue }
}

/// 登录 / 注册表单字段（v4 把本地校验错误显示在对应输入框下方）。
public enum AuthFormField: String, Sendable, Equatable {
    case account
    case nickname
    case password
    case confirmation
}

/// 提交失败的类别：本地校验错误落到字段，请求失败按原因显示顶部提示条（原型 `.st-auth-err`）。
public enum AuthErrorKind: Sendable, Equatable {
    /// 本地校验未通过（不发请求）。
    case validation(AuthFormField)
    /// 账号或密码错误（401）。
    case credentials
    /// 网络不可用 / 超时：提示条带“网络诊断”入口。
    case network
    /// 服务端要求升级客户端（426 / 42601），强制更新页会盖住登录页。
    case upgradeRequired
    /// 其它服务端错误（文案沿用 `RedCodeUserText` 映射）。
    case other

    /// 请求失败 → 类别（文案仍由 `RedCodeUserText.message(for:)` 给出，这里只决定显示位置与图标）。
    public static func classify(_ error: Error) -> AuthErrorKind {
        if let failure = error as? NetworkFailure {
            switch failure.kind {
            case .offline, .timeout: return .network
            case .upgradeRequired: return .upgradeRequired
            case .unauthorized: return .credentials
            default: return .other
            }
        }
        if error is URLError { return .network }
        return .other
    }
}

public protocol TermsAcceptanceStore: AnyObject, Sendable {
    var hasAcceptedTerms: Bool { get set }
}

/// 沿用旧版 `@AppStorage("redcode-ios-user-agreed-to-terms")` 的键，升级后不用重复勾选。
public final class UserDefaultsTermsAcceptanceStore: TermsAcceptanceStore, @unchecked Sendable {
    public static let defaultsKey = "redcode-ios-user-agreed-to-terms"
    private let defaults: UserDefaults

    public init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
    }

    public var hasAcceptedTerms: Bool {
        get { defaults.bool(forKey: Self.defaultsKey) }
        set { defaults.set(newValue, forKey: Self.defaultsKey) }
    }
}

@MainActor
public final class AuthEntryModel: ObservableObject {
    public static let maxNicknameLength = 50
    public static let minPasswordLength = 6

    @Published public private(set) var mode: AuthMode = .login
    @Published public var accountName = ""
    @Published public var password = ""
    @Published public var nickname = ""
    @Published public var passwordConfirmation = ""
    @Published public private(set) var hasAcceptedTerms: Bool
    @Published public private(set) var isSubmitting = false
    @Published public private(set) var errorMessage: String? {
        didSet { if errorMessage == nil { errorKind = nil } }
    }
    /// 当前错误的类别（`errorMessage` 清空时一并清空）。
    @Published public private(set) var errorKind: AuthErrorKind?
    @Published public var showTermsPrompt = false
    /// “忘记密码”页（管理员协助说明）。
    @Published public var isResetting = false
    /// 后台下发的注册账号手机号规则；nil 表示未生效，登录 / 注册页保持普通账号输入。
    @Published public private(set) var accountPhoneRule: AccountPhoneRule?
    /// 手机号模式下的本地号码（不含区号），只经 `updatePhoneLocalNumber` 写入以保证只含数字且不超位数。
    @Published public private(set) var phoneLocalNumber = ""
    /// 登录页在规则生效时切到“使用其他账号登录”（普通账号输入）。
    @Published public private(set) var usesOtherAccountLogin = false

    private let authController: AuthController
    private let termsStore: any TermsAcceptanceStore
    private var sessionEndObservation: AnyCancellable?

    public init(
        authController: AuthController,
        termsStore: any TermsAcceptanceStore = UserDefaultsTermsAcceptanceStore()
    ) {
        self.authController = authController
        self.termsStore = termsStore
        self.hasAcceptedTerms = termsStore.hasAcceptedTerms
        // 018 T091：会话被动结束（刷新被拒：令牌失效 / 封禁 / 账号已删除）时，在登录页顶部提示条说明原因。
        sessionEndObservation = authController.$sessionEndReason
            .compactMap { $0 }
            .sink { [weak self] reason in
                guard let self else { return }
                self.errorMessage = reason.message
                self.errorKind = .other
            }
    }

    public var isRegistering: Bool { mode == .register }

    /// 当前账号输入是否为手机号模式（显示区号前缀、数字键盘）。
    public var usesPhoneAccountInput: Bool {
        AccountPhoneInput.usesPhoneInput(rule: accountPhoneRule, mode: mode, usesOtherAccount: usesOtherAccountLogin)
    }

    /// 提交时使用的账号：手机号模式为「区号 + 本地号码」，否则为普通账号输入。
    public var submittedAccountName: String {
        if usesPhoneAccountInput, let rule = accountPhoneRule {
            return AccountPhoneInput.fullAccount(localNumber: phoneLocalNumber, rule: rule)
        }
        return accountName
    }

    /// 应用后台下发的手机号规则；nil 回到普通账号输入。
    public func applyAccountPhoneRule(_ rule: AccountPhoneRule?) {
        let usable = rule.flatMap { $0.isUsable ? $0 : nil }
        guard usable != accountPhoneRule else { return }
        accountPhoneRule = usable
        if let usable {
            phoneLocalNumber = AccountPhoneInput.filterLocalNumber(phoneLocalNumber, rule: usable)
        } else {
            phoneLocalNumber = ""
            usesOtherAccountLogin = false
        }
    }

    /// 登录 / 注册页打开时读取 `GET /settings/general`：成功按 `account_phone_rule` 更新，失败保持现状。
    public func refreshAccountPhoneRule(fetch: () async throws -> GeneralSettings) async {
        guard let settings = try? await fetch() else { return }
        applyAccountPhoneRule(settings.accountPhoneRule)
    }

    public func updatePhoneLocalNumber(_ raw: String) {
        guard let rule = accountPhoneRule else { return }
        let filtered = AccountPhoneInput.filterLocalNumber(raw, rule: rule)
        if filtered != phoneLocalNumber {
            phoneLocalNumber = filtered
            errorMessage = nil
        }
    }

    /// 登录页在手机号与“其他账号”之间切换；注册页不提供切换。
    public func toggleOtherAccountLogin() {
        guard accountPhoneRule != nil, mode == .login else { return }
        usesOtherAccountLogin.toggle()
        errorMessage = nil
    }

    public func setAcceptedTerms(_ accepted: Bool) {
        hasAcceptedTerms = accepted
        termsStore.hasAcceptedTerms = accepted
        errorMessage = nil
        showTermsPrompt = false
    }

    public func toggleMode() {
        mode = mode == .login ? .register : .login
        usesOtherAccountLogin = false
        password = ""
        nickname = ""
        passwordConfirmation = ""
        errorMessage = nil
        showTermsPrompt = false
    }

    /// 退出登录后回到干净的登录页：模式回到登录，清空输入与残留提示。
    ///
    /// 011 T043：被动退出（刷新被拒：令牌失效 / 封禁 / 账号已删除）时 `AuthController.endSession` 先写原因、
    /// 再清会话，`AppRootView` 随后因“已退出”调用本方法；原因提示必须保留，否则用户静默回到登录页。
    /// 手动退出时 `logout()` 已清空原因，这里不显示任何提示。
    public func reset() {
        mode = .login
        accountName = ""
        phoneLocalNumber = ""
        usesOtherAccountLogin = false
        password = ""
        nickname = ""
        passwordConfirmation = ""
        errorMessage = nil
        showTermsPrompt = false
        isResetting = false
        if let reason = authController.sessionEndReason {
            errorMessage = reason.message
            errorKind = .other
        }
    }

    public func clearError() {
        errorMessage = nil
    }

    public func dismissTermsPrompt() {
        showTermsPrompt = false
    }

    /// 提交前的本地校验；返回 nil 表示可以发请求。
    func validationError() -> String? {
        validationFailure()?.message
    }

    /// 本地校验失败的字段与文案；nil 表示可以发请求。
    func validationFailure() -> (field: AuthFormField, message: String)? {
        if usesPhoneAccountInput, let rule = accountPhoneRule,
           !AccountPhoneInput.isComplete(phoneLocalNumber, rule: rule) {
            return (.account, RedCodeL10n.format("auth_phone_length_hint", rule.localLength))
        }
        guard mode == .register else { return nil }
        if nickname.trimmingCharacters(in: .whitespacesAndNewlines).count > Self.maxNicknameLength {
            return (.nickname, RedCodeL10n.string("mine_auth_nickname_too_long"))
        }
        if password.count < Self.minPasswordLength {
            return (.password, RedCodeL10n.string("mine_auth_password_too_short"))
        }
        if password != passwordConfirmation {
            return (.confirmation, RedCodeL10n.string("mine_auth_password_mismatch"))
        }
        return nil
    }

    /// 当前错误应显示在哪个字段下（v4 输入框下方红字）；请求失败返回 nil（显示顶部提示条）。
    public var errorField: AuthFormField? {
        if case .validation(let field) = errorKind { return field }
        return nil
    }

    public func submit() async {
        guard !isSubmitting else { return }
        guard hasAcceptedTerms else {
            errorMessage = nil
            showTermsPrompt = true
            return
        }
        if let failure = validationFailure() {
            errorMessage = failure.message
            errorKind = .validation(failure.field)
            return
        }
        isSubmitting = true
        errorMessage = nil
        defer { isSubmitting = false }
        let username = submittedAccountName
        do {
            switch mode {
            case .login:
                try await authController.login(username: username, password: password)
            case .register:
                let trimmed = nickname.trimmingCharacters(in: .whitespacesAndNewlines)
                try await authController.registerAndLogin(
                    username: username,
                    password: password,
                    nickname: trimmed.isEmpty ? nil : trimmed
                )
            }
        } catch {
            let kind = AuthErrorKind.classify(error)
            // 登录 / 注册返回 401（40004）是账号或密码错误，不是“会话过期”（通用 401 文案）。
            errorMessage = kind == .credentials
                ? RedCodeL10n.string("v4_auth_wrong_credentials")
                : RedCodeUserText.message(for: error)
            errorKind = kind
        }
    }
}
