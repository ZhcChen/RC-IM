import SwiftUI
import RedCodeNetworking

// v4 登录 / 注册 / 找回密码（原型 `ui-v4/mobile/pages/settings.js` 的 loginView / registerView / resetView）。
// 只换视图层：表单状态、校验、协议勾选、手机号规则与提交都沿用 `AuthEntryModel` / `AuthController`；
// 协议文档、语言切换与网络诊断沿用现有页面。

/// 登录入口（替代 v3 `AuthEntryView`，参数相同）。
public struct V4AuthEntryView: View {
    private let settingsController: SettingsController
    private let languageStore: AppLanguageStore
    private let model: AuthEntryModel
    private let diagnostics: NetworkDiagnosticsContext?

    public init(
        authController: AuthController,
        settingsController: SettingsController,
        languageStore: AppLanguageStore,
        model: AuthEntryModel,
        diagnostics: NetworkDiagnosticsContext? = nil
    ) {
        self.settingsController = settingsController
        self.languageStore = languageStore
        self.model = model
        self.diagnostics = diagnostics
    }

    public var body: some View {
        V4AuthEntryScreen(
            settingsController: settingsController,
            languageStore: languageStore,
            model: model,
            diagnostics: diagnostics
        )
    }
}

/// 当前显示哪一页（由 `AuthEntryModel` 的模式与“找回密码”标记推出）。
enum V4AuthPage: Equatable {
    case login, register, reset

    @MainActor
    init(model: AuthEntryModel) {
        if model.isResetting {
            self = .reset
        } else {
            self = model.isRegistering ? .register : .login
        }
    }
}

/// 页面上的交互回调（容器注入；快照里全部为空操作）。
struct V4AuthActions {
    var submit: () -> Void = {}
    var toggleMode: () -> Void = {}
    var toggleOtherAccount: () -> Void = {}
    var forgotPassword: () -> Void = {}
    var backToLogin: () -> Void = {}
    var toggleTerms: () -> Void = {}
    var openTerms: () -> Void = {}
    var openPrivacy: () -> Void = {}
    var openLanguage: (() -> Void)?
    var openDiagnostics: (() -> Void)?
}

private struct V4AuthEntryScreen: View {
    @ObservedObject var settingsController: SettingsController
    @ObservedObject var languageStore: AppLanguageStore
    @ObservedObject var model: AuthEntryModel
    let diagnostics: NetworkDiagnosticsContext?

    @State private var documentItem: AuthDocumentItem?
    @State private var languageSheetVisible = false
    @State private var diagnosticsVisible = false
    @FocusState private var focus: AuthFormField?
    @Environment(\.v4Theme) private var theme

    var body: some View {
        ZStack {
            theme.colors.bg.ignoresSafeArea()
            switch V4AuthPage(model: model) {
            case .login:
                V4LoginContent(model: model, actions: actions, focus: $focus, languageName: languageName)
            case .register:
                V4RegisterContent(model: model, actions: actions, focus: $focus)
            case .reset:
                V4ResetPasswordContent(actions: actions)
            }
            ZStack {
                if model.showTermsPrompt {
                    V4CenteredOverlay(dimTap: { model.dismissTermsPrompt() }) {
                        V4TermsPromptPanel(
                            onBack: { model.dismissTermsPrompt() },
                            onAgree: {
                                // “同意并继续”是用户明确同意：勾选后继续提交（与原型 `agree-go` 一致）。
                                model.setAcceptedTerms(true)
                                actions.submit()
                            },
                            onTerms: actions.openTerms,
                            onPrivacy: actions.openPrivacy
                        )
                    }
                    .zIndex(2)
                }
            }
            .animation(V4Motion.standard, value: model.showTermsPrompt)
        }
        // 容器标识不覆盖子元素（协议确认面板按钮原来被统一成 auth-screen，011 T053）。
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("auth-screen")
        // 打开登录 / 注册页时读取后台手机号规则（复用全局设置请求）；失败或未下发时保持普通账号输入。
        .task {
            await model.refreshAccountPhoneRule { try await settingsController.refreshGeneralSettings() }
        }
        .sheet(item: $documentItem) { item in
            AppNavigationContainer {
                V4SettingsDocumentPage(controller: settingsController, kind: item.kind)
            }
            .v4Theme(theme)
        }
        .sheet(isPresented: $languageSheetVisible) {
            V4LanguageSheet(store: languageStore) { languageSheetVisible = false }
                .v4Theme(theme)
        }
        .sheet(isPresented: $diagnosticsVisible) {
            if let diagnostics {
                AppNavigationContainer {
                    NetworkDiagnosticsView(context: diagnostics, backLabel: RedCodeL10n.string("close"))
                }
                .v4Theme(theme)
            }
        }
    }

    private var languageName: String? {
        AppFeatureFlags.languageSwitcherVisible ? languageStore.effectiveLanguage.nativeName : nil
    }

    private var actions: V4AuthActions {
        V4AuthActions(
            submit: {
                focus = nil
                Task { await model.submit() }
            },
            toggleMode: {
                focus = nil
                model.toggleMode()
            },
            toggleOtherAccount: {
                focus = nil
                model.toggleOtherAccountLogin()
            },
            forgotPassword: {
                focus = nil
                model.isResetting = true
            },
            backToLogin: {
                focus = nil
                if model.isResetting {
                    model.isResetting = false
                } else if model.isRegistering {
                    model.toggleMode()
                }
            },
            toggleTerms: { model.setAcceptedTerms(!model.hasAcceptedTerms) },
            openTerms: { documentItem = AuthDocumentItem(kind: .userAgreement) },
            openPrivacy: { documentItem = AuthDocumentItem(kind: .privacyPolicy) },
            openLanguage: AppFeatureFlags.languageSwitcherVisible ? {
                focus = nil
                languageSheetVisible = true
            } : nil,
            openDiagnostics: diagnostics == nil ? nil : {
                focus = nil
                diagnosticsVisible = true
            }
        )
    }
}

// MARK: - 登录

struct V4LoginContent: View {
    @ObservedObject var model: AuthEntryModel
    let actions: V4AuthActions
    var focus: FocusState<AuthFormField?>.Binding
    /// 正常版显示当前界面语言（点按切换）；西语固定版为 nil，不显示入口。
    var languageName: String?

    @State private var passwordVisible = false
    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        V4AuthScroll {
            VStack(spacing: 0) {
                BrandLogo(size: 96).padding(.top, 16)
                Text(verbatim: "Chatly")
                    .font(.system(size: theme.fontScale.scaled(26), weight: .bold))
                    .foregroundColor(theme.colors.text)
                    .padding(.top, 18)
                    .padding(.bottom, 4)
                    .accessibilityIdentifier("auth.heading")
                Text(verbatim: RedCodeL10n.string(model.usesPhoneAccountInput ? "v4_auth_login_phone_lead" : "v4_auth_login_account_lead"))
                    .font(theme.font(.md))
                    .foregroundColor(theme.colors.textSecondary)
                    .multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
                    .padding(.bottom, 18)

                V4AuthRequestBanner(model: model, openDiagnostics: actions.openDiagnostics)
                V4AuthAccountFields(model: model, focus: focus, onSubmitAccount: { focus.wrappedValue = .password })

                V4AuthField(
                    label: RedCodeL10n.string("password"),
                    placeholder: RedCodeL10n.string("enter_password"),
                    text: $model.password,
                    secure: true,
                    revealed: passwordVisible,
                    error: model.errorField == .password ? model.errorMessage : nil,
                    focused: focus.wrappedValue == .password,
                    identifier: "auth.password.input"
                ) {
                    V4PasswordEye(visible: $passwordVisible)
                }
                .focused(focus, equals: .password)
                .submitLabel(.go)
                .onSubmit(actions.submit)
                .onChange(of: model.password) { _ in model.clearError() }

                HStack {
                    if model.accountPhoneRule != nil {
                        V4LinkButton(
                            title: RedCodeL10n.string(model.usesOtherAccountLogin ? "auth_use_phone_login" : "auth_use_other_account"),
                            identifier: "auth.account-mode.toggle",
                            action: actions.toggleOtherAccount
                        )
                    }
                    Spacer(minLength: 8)
                    V4LinkButton(title: RedCodeL10n.string("v4_auth_forgot"), identifier: "auth.forgot-password", action: actions.forgotPassword)
                }
                .padding(.top, -4)
                .padding(.bottom, 6)

                V4WideButton(
                    title: RedCodeL10n.string(model.isSubmitting ? "v4_auth_logging_in" : "login"),
                    busy: model.isSubmitting,
                    identifier: "auth.submit",
                    action: actions.submit
                )
                .disabled(model.isSubmitting)
                .padding(.top, 8)

                V4LinkButton(
                    title: RedCodeL10n.string("v4_auth_no_account_register"),
                    size: .md,
                    identifier: "auth.toggle-mode",
                    action: actions.toggleMode
                )
                .padding(.top, 10)

                Spacer(minLength: 18)
                V4AgreeRow(accepted: model.hasAcceptedTerms, actions: actions)
                if let openDiagnostics = actions.openDiagnostics {
                    V4LinkButton(
                        title: RedCodeL10n.string("network_diagnostics"),
                        size: .xs,
                        weight: .regular,
                        secondary: true,
                        identifier: "auth.network-diagnostics",
                        action: openDiagnostics
                    )
                }
            }
            .padding(EdgeInsets(top: 24, leading: 24, bottom: 20, trailing: 24))
        }
        .overlay(alignment: .topTrailing) {
            if let languageName, let openLanguage = actions.openLanguage {
                Button(action: openLanguage) {
                    HStack(spacing: 6) {
                        V4Icon("globe", size: .sm)
                        Text(verbatim: languageName).font(theme.font(.sm, weight: .medium))
                    }
                    .foregroundColor(theme.colors.text)
                    .padding(.horizontal, 12)
                    .frame(height: 36)
                    .background(Capsule().fill(theme.surfaces.barButtonFill))
                }
                .buttonStyle(V4PressScaleStyle())
                .padding(.top, 8)
                .padding(.trailing, 12)
                .accessibilityIdentifier("auth.language")
            }
        }
    }
}

// MARK: - 注册

struct V4RegisterContent: View {
    @ObservedObject var model: AuthEntryModel
    let actions: V4AuthActions
    var focus: FocusState<AuthFormField?>.Binding

    @State private var passwordVisible = false
    @State private var confirmationVisible = false
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            V4TopBar(RedCodeL10n.string("v4_auth_register_title"), leading: {
                V4BarButton(.back(count: nil), action: actions.backToLogin).accessibilityIdentifier("auth.register.back")
            }, trailing: { EmptyView() })
            V4AuthScroll {
                VStack(spacing: 0) {
                    Text(verbatim: RedCodeL10n.string("v4_auth_register_lead"))
                        .font(theme.font(.md))
                        .foregroundColor(theme.colors.textSecondary)
                        .lineSpacing(3)
                        .multilineTextAlignment(.center)
                        .fixedSize(horizontal: false, vertical: true)
                        .padding(.bottom, 18)
                        .accessibilityIdentifier("auth.heading")

                    V4AuthRequestBanner(model: model, openDiagnostics: actions.openDiagnostics)
                    V4AuthAccountFields(model: model, focus: focus, onSubmitAccount: { focus.wrappedValue = .nickname })

                    V4AuthField(
                        label: RedCodeL10n.string("nickname") + " · " + RedCodeL10n.string("optional"),
                        placeholder: RedCodeL10n.string("nickname_hint"),
                        text: $model.nickname,
                        error: model.errorField == .nickname ? model.errorMessage : nil,
                        focused: focus.wrappedValue == .nickname,
                        identifier: "auth.nickname.input"
                    )
                    .redcodeTextContentTypeNickname()
                    .focused(focus, equals: .nickname)
                    .submitLabel(.next)
                    .onSubmit { focus.wrappedValue = .password }
                    .onChange(of: model.nickname) { _ in model.clearError() }

                    V4AuthField(
                        label: RedCodeL10n.string("password"),
                        placeholder: RedCodeL10n.string("password_minimum"),
                        text: $model.password,
                        secure: true,
                        revealed: passwordVisible,
                        hint: RedCodeL10n.string("auth_password_hint"),
                        error: model.errorField == .password ? model.errorMessage : nil,
                        focused: focus.wrappedValue == .password,
                        identifier: "auth.password.input"
                    ) {
                        V4PasswordEye(visible: $passwordVisible)
                    }
                    .minePasswordContentType(isNew: true)
                    .focused(focus, equals: .password)
                    .submitLabel(.next)
                    .onSubmit { focus.wrappedValue = .confirmation }
                    .onChange(of: model.password) { _ in model.clearError() }

                    V4AuthField(
                        label: RedCodeL10n.string("confirm_password"),
                        placeholder: RedCodeL10n.string("confirm_password_hint"),
                        text: $model.passwordConfirmation,
                        secure: true,
                        revealed: confirmationVisible,
                        error: model.errorField == .confirmation ? model.errorMessage : nil,
                        focused: focus.wrappedValue == .confirmation,
                        identifier: "auth.confirmation.input"
                    ) {
                        V4PasswordEye(visible: $confirmationVisible)
                    }
                    .minePasswordContentType(isNew: true)
                    .focused(focus, equals: .confirmation)
                    .submitLabel(.go)
                    .onSubmit(actions.submit)
                    .onChange(of: model.passwordConfirmation) { _ in model.clearError() }

                    V4AgreeRow(accepted: model.hasAcceptedTerms, actions: actions)
                        .padding(.top, 4)
                        .padding(.bottom, 14)

                    V4WideButton(
                        title: RedCodeL10n.string(model.isSubmitting ? "v4_auth_registering" : "register_and_login"),
                        busy: model.isSubmitting,
                        identifier: "auth.submit",
                        action: actions.submit
                    )
                    .disabled(model.isSubmitting)

                    V4LinkButton(
                        title: RedCodeL10n.string("v4_auth_have_account_login"),
                        size: .md,
                        identifier: "auth.toggle-mode",
                        action: actions.toggleMode
                    )
                    .padding(.top, 10)
                }
                .padding(EdgeInsets(top: 8, leading: 24, bottom: 30, trailing: 24))
            }
        }
    }
}

// MARK: - 找回密码

/// 找回密码：后端没有短信自助找回，只说明由管理员协助（原型 resetView 的说明 + 步骤 + 提醒）。
struct V4ResetPasswordContent: View {
    let actions: V4AuthActions
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            V4TopBar(RedCodeL10n.string("auth_forgot_password"), style: .grouped, leading: {
                V4BarButton(.back(count: nil), action: actions.backToLogin).accessibilityIdentifier("auth.reset.back")
            }, trailing: { EmptyView() })
            V4AuthScroll {
                VStack(spacing: 0) {
                    V4HeroHeader(
                        icon: "key",
                        title: RedCodeL10n.string("auth_reset_notice_title"),
                        message: RedCodeL10n.string("auth_reset_notice_body")
                    )
                    V4Section(RedCodeL10n.string("v4_reset_steps_title")) {
                        VStack(spacing: 0) {
                            ForEach(1...3, id: \.self) { index in
                                V4NumberedStep(
                                    index: index,
                                    title: RedCodeL10n.string("v4_reset_step\(index)_title"),
                                    detail: RedCodeL10n.string("v4_reset_step\(index)_detail")
                                )
                                .padding(.horizontal, 14)
                                .padding(.vertical, 10)
                            }
                        }
                        .padding(.vertical, 4)
                    }
                    V4NoteBar(icon: "alert", text: RedCodeL10n.string("auth_reset_notice_warning"), warn: true)
                        .accessibilityIdentifier("auth.reset.warning")
                    V4WideButton(title: RedCodeL10n.string("back_to_login"), identifier: "auth.reset.back-button", action: actions.backToLogin)
                        .padding(.horizontal, 16)
                        .padding(.top, 8)
                }
                .padding(.bottom, 30)
            }
        }
        .background(theme.surfaces.grouped.ignoresSafeArea())
        .accessibilityIdentifier("auth.reset")
    }
}

// MARK: - 共用片段

/// 账号输入：手机号规则生效时显示“国家 / 地区”行 + 带区号的手机号；否则为普通账号。
private struct V4AuthAccountFields: View {
    @ObservedObject var model: AuthEntryModel
    var focus: FocusState<AuthFormField?>.Binding
    let onSubmitAccount: () -> Void

    var body: some View {
        let error = model.errorField == .account ? model.errorMessage : nil
        if model.usesPhoneAccountInput, let rule = model.accountPhoneRule {
            if let country = V4AuthCountry.name(dialCode: rule.countryCode) {
                V4AuthCountryRow(countryName: country, dialCode: AccountPhoneInput.displayPrefix(rule: rule))
            }
            V4AuthField(
                label: RedCodeL10n.string("auth_phone_number"),
                prefix: AccountPhoneInput.displayPrefix(rule: rule),
                placeholder: RedCodeL10n.format("v4_auth_phone_placeholder", rule.localLength),
                text: Binding(get: { model.phoneLocalNumber }, set: { model.updatePhoneLocalNumber($0) }),
                hint: V4PhoneInputHint.text(localNumber: model.phoneLocalNumber, rule: rule),
                error: error,
                numeric: true,
                focused: focus.wrappedValue == .account,
                identifier: "auth.phone.input"
            )
            .focused(focus, equals: .account)
        } else {
            V4AuthField(
                label: RedCodeL10n.string("account"),
                placeholder: RedCodeL10n.string("enter_account"),
                text: $model.accountName,
                error: error,
                focused: focus.wrappedValue == .account,
                identifier: "auth.account.input"
            )
            .mineUsernameContentType()
            .focused(focus, equals: .account)
            .submitLabel(.next)
            .onSubmit(onSubmitAccount)
            .onChange(of: model.accountName) { _ in model.clearError() }
        }
    }
}

/// 请求失败的提示条：网络问题带“网络诊断”入口；本地校验错误显示在字段下方，不在这里。
private struct V4AuthRequestBanner: View {
    @ObservedObject var model: AuthEntryModel
    let openDiagnostics: (() -> Void)?

    var body: some View {
        if let message = model.errorMessage, let kind = model.errorKind, model.errorField == nil {
            switch kind {
            case .network:
                V4AuthBanner(
                    icon: "wifi_off",
                    message: message,
                    linkTitle: openDiagnostics == nil ? nil : RedCodeL10n.string("network_diagnostics"),
                    onLink: openDiagnostics
                )
            default:
                V4AuthBanner(icon: "alert", message: message)
            }
        }
    }
}

/// 协议勾选（原型 `.st-agree`）：圆形勾选 + “我已阅读并同意《用户协议》和《隐私政策》”。
struct V4AgreeRow: View {
    let accepted: Bool
    let actions: V4AuthActions
    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(alignment: .center, spacing: 8) {
            Button(action: actions.toggleTerms) {
                V4Check(isOn: accepted)
                    .frame(width: 20, height: 20)
                    .frame(width: 32, height: 32)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(Text(verbatim: RedCodeL10n.string("agree_to_terms_description")))
            .accessibilityAddTraits(accepted ? .isSelected : [])
            .accessibilityIdentifier("auth.terms.checkbox")
            consentText
        }
        .frame(maxWidth: .infinity)
    }

    /// 前缀、连接词、后缀与两个链接按语序拼接（各语言语序由文案决定）。
    private var consentText: some View {
        let prefix = RedCodeL10n.string("auth_consent_prefix")
        let connector = RedCodeL10n.string("auth_consent_connector")
        let suffix = RedCodeL10n.string("auth_consent_suffix")
        return V4FlowText(items: [
            .plain(prefix),
            .link(RedCodeL10n.string("user_agreement"), "auth.terms.user-agreement", actions.openTerms),
            .plain(connector),
            .link(RedCodeL10n.string("privacy_policy"), "auth.terms.privacy-policy", actions.openPrivacy),
            .plain(suffix),
        ])
        .font(theme.font(.xs))
    }
}

/// “我已阅读并同意《用户协议》和《隐私政策》”：各语言词序固定为 前缀 + 链接 + 连接词 + 链接 + 后缀，
/// 分两行排（与 v3 一致；iOS 15 没有富文本链接回调，链接用按钮承接）。
struct V4FlowText: View {
    enum Item {
        case plain(String)
        case link(String, String, () -> Void)
    }

    let items: [Item]
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            line(Array(items.prefix(2)))
            line(Array(items.dropFirst(2)))
        }
    }

    private func line(_ parts: [Item]) -> some View {
        HStack(spacing: 3) {
            ForEach(Array(parts.enumerated()), id: \.offset) { _, item in
                switch item {
                case .plain(let text):
                    if !text.isEmpty {
                        Text(verbatim: text).foregroundColor(theme.colors.textSecondary)
                    }
                case .link(let title, let identifier, let action):
                    Button(action: action) {
                        Text(verbatim: title)
                            .fontWeight(.medium)
                            .foregroundColor(theme.accent.link)
                            .frame(minHeight: 22)
                            .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .accessibilityIdentifier(identifier)
                }
            }
        }
        .lineLimit(1)
        .minimumScaleFactor(0.8)
    }
}

/// 未勾选协议时的提示弹窗（原型 termsAlert）：返回勾选 / 同意并继续，中间是两个协议链接。
struct V4TermsPromptPanel: View {
    let onBack: () -> Void
    let onAgree: () -> Void
    let onTerms: () -> Void
    let onPrivacy: () -> Void
    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4AlertPanel(
            title: RedCodeL10n.string("auth_terms_prompt_title"),
            message: RedCodeL10n.string("auth_terms_prompt_body"),
            actions: [
                V4AlertAction(title: RedCodeL10n.string("auth_terms_prompt_confirm"), identifier: "auth.terms-prompt.confirm", action: onBack),
                V4AlertAction(title: RedCodeL10n.string("v4_auth_agree_continue"), role: .primary, identifier: "auth.terms-prompt.agree", action: onAgree),
            ],
            stacked: true
        ) {
            HStack(spacing: 8) {
                Button(action: onTerms) {
                    Text(verbatim: RedCodeL10n.string("legal_user_agreement_title")).foregroundColor(theme.accent.link)
                }
                .buttonStyle(.plain)
                Button(action: onPrivacy) {
                    Text(verbatim: RedCodeL10n.string("legal_privacy_policy_title")).foregroundColor(theme.accent.link)
                }
                .buttonStyle(.plain)
            }
            .font(theme.font(.sm, weight: .medium))
            .padding(.top, -6)
            .padding(.bottom, 14)
        }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("auth.terms-prompt")
    }
}

/// 显示 / 隐藏密码（原型眼睛图标）。
struct V4PasswordEye: View {
    @Binding var visible: Bool
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Button { visible.toggle() } label: {
            V4Icon(visible ? "eye_off" : "eye", size: .sm)
                .foregroundColor(theme.colors.textSecondary)
                .frame(width: 28, height: 24)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(Text(verbatim: RedCodeL10n.string(visible ? "hide" : "show")))
    }
}

/// 可滚动内容；离屏快照不能画 ScrollView，改为顶部对齐的静态堆叠。
struct V4AuthScroll<Content: View>: View {
    @ViewBuilder let content: () -> Content
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        if staticRendering {
            VStack(spacing: 0) { content() }
                .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
                .clipped()
        } else {
            GeometryReader { proxy in
                ScrollView {
                    VStack(spacing: 0) { content() }
                        .frame(maxWidth: .infinity, minHeight: proxy.size.height, alignment: .top)
                }
            }
        }
    }
}

/// 区号 → 国家 / 地区显示名（国旗 + 当前界面语言的地区名）；未知区号不显示该行。
enum V4AuthCountry {
    /// 后台手机号规则只下发区号；这里只收常见区号，未收录的不显示“国家 / 地区”行。
    static let regionByDialCode: [String: String] = [
        "52": "MX", "1": "US", "34": "ES", "57": "CO", "54": "AR", "56": "CL", "51": "PE", "58": "VE",
        "593": "EC", "502": "GT", "503": "SV", "504": "HN", "505": "NI", "506": "CR", "507": "PA",
        "591": "BO", "595": "PY", "598": "UY", "53": "CU", "55": "BR", "44": "GB", "49": "DE", "33": "FR",
        "7": "RU", "91": "IN", "81": "JP", "86": "CN",
    ]

    static func name(dialCode: String, language: AppLanguage? = nil) -> String? {
        guard let region = regionByDialCode[dialCode] else { return nil }
        let identifier = (language ?? RedCodeL10n.effectiveLanguage).languageTag
        let localized = Locale(identifier: identifier).localizedString(forRegionCode: region) ?? region
        return "\(flag(region)) \(localized)"
    }

    static func flag(_ region: String) -> String {
        region.unicodeScalars
            .compactMap { UnicodeScalar(127_397 + $0.value) }
            .map(String.init)
            .joined()
    }
}

/// 登录 / 注册页打开的协议页（sheet 的 item）。
struct AuthDocumentItem: Identifiable {
    let kind: SettingsDocumentKind
    var id: String { kind == .userAgreement ? "user-agreement" : "privacy-policy" }
}
