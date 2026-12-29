import SwiftUI
import RedCodeCore
import RedCodeNetworking

// v4 设置子页的显示部分（011 T031，原型 ui-v4/mobile/pages/settings.js 的 account / devices / history / e2ee /
// password / deactivate / feedback / about / legal）：只负责显示，数据与动作由 `V4AccountContainers.swift` 传入，
// 快照测试直接渲染这些部件（放进 `V4ContactsSubpage` 外框）。

// MARK: - 通用小部件

/// 说明条（原型 `.st-note`）：主色浅底或危险色 10% 底、图标 + 次要色文字、可选链接。
struct V4AccountNote: View {
    let text: String
    var warn = false
    var linkTitle: String?
    var onLink: (() -> Void)?
    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(alignment: .top, spacing: 8) {
            V4Icon(warn ? "alert" : "info", size: .sm)
                .foregroundColor(warn ? theme.colors.danger : theme.accent.accent)
            VStack(alignment: .leading, spacing: 4) {
                Text(verbatim: text)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineSpacing(3)
                    .fixedSize(horizontal: false, vertical: true)
                if let linkTitle, let onLink {
                    Button(action: onLink) {
                        Text(verbatim: linkTitle)
                            .font(theme.font(.sm, weight: .medium))
                            .foregroundColor(theme.accent.link)
                    }
                    .buttonStyle(.plain)
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 10)
        .background(
            RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous)
                .fill(warn ? theme.colors.danger.opacity(0.10) : theme.accent.accentSoft)
        )
        .padding(EdgeInsets(top: 8, leading: 16, bottom: 14, trailing: 16))
    }
}

/// 说明头（原型 `.st-hero`，含 `.danger` 变体与粗体标题）。
struct V4AccountHero: View {
    let icon: String
    var title: String?
    let text: String
    var danger = false
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 6) {
            V4Icon(icon, points: 32)
                .foregroundColor(danger ? theme.colors.danger : theme.accent.accent)
                .frame(width: 64, height: 64)
                .background(Circle().fill(danger ? theme.colors.danger.opacity(0.12) : theme.accent.accentSoft))
                .padding(.bottom, 6)
            if let title {
                Text(verbatim: title)
                    .font(theme.font(.lg, weight: .bold))
                    .foregroundColor(theme.colors.text)
                    .multilineTextAlignment(.center)
            }
            Text(verbatim: text)
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.textSecondary)
                .multilineTextAlignment(.center)
                .lineSpacing(3)
                .fixedSize(horizontal: false, vertical: true)
        }
        .frame(maxWidth: .infinity)
        .padding(EdgeInsets(top: 10, leading: 32, bottom: 18, trailing: 32))
    }
}

/// 小标签（原型 `.st-tag ok/bad`、`.st-cur`）。
struct V4AccountTag: View {
    enum Kind { case ok, bad, accent }
    let text: String
    let kind: Kind
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Text(verbatim: text)
            .font(.system(size: 11, weight: .semibold))
            .foregroundColor(foreground)
            .lineLimit(1)
            .padding(.horizontal, 7)
            .padding(.vertical, 2)
            .background(Capsule().fill(background))
            .fixedSize()
    }

    private var foreground: Color {
        switch kind {
        case .ok: theme.colors.success
        case .bad: theme.colors.danger
        case .accent: theme.accent.accent
        }
    }

    private var background: Color {
        switch kind {
        case .ok: theme.colors.online.opacity(0.14)
        case .bad: theme.colors.danger.opacity(0.12)
        case .accent: theme.accent.accentSoft
        }
    }
}

/// 图标色块 + 标题 / 副标题 + 右侧自定义内容的行（原型 `K.cell({avatar: devIc(d)})`）。
struct V4AccountItemRow<Trailing: View>: View {
    let icon: String
    let tint: V4IconTint
    let title: String
    var titleTag: String?
    var subtitles: [String] = []
    var subtitleDanger = false
    var separator = false
    @ViewBuilder let trailing: () -> Trailing
    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 12) {
            V4Icon(icon, points: 20)
                .foregroundColor(.white)
                .frame(width: 30, height: 30)
                .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(tint.color))
            VStack(alignment: .leading, spacing: 1) {
                HStack(spacing: 6) {
                    Text(verbatim: title)
                        .font(theme.font(.md))
                        .foregroundColor(theme.colors.text)
                        .lineLimit(1)
                    if let titleTag { V4AccountTag(text: titleTag, kind: .accent) }
                }
                ForEach(Array(subtitles.enumerated()), id: \.offset) { index, line in
                    Text(verbatim: line)
                        .font(theme.font(.sm))
                        .foregroundColor(index == 0 && subtitleDanger ? theme.colors.danger : theme.colors.textSecondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            .padding(.vertical, 10)
            .frame(maxWidth: .infinity, alignment: .leading)
            trailing()
        }
        .padding(.horizontal, 14)
        .frame(minHeight: 46)
        .overlay(alignment: .top) {
            if separator {
                Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 56)
            }
        }
    }
}

/// 密码输入框（原型 `K.field({type:"password", suffix: eye})`）：圆角 12 底、显示 / 隐藏切换、提示 / 错误文字。
struct V4AccountSecureField: View {
    var label: String?
    let placeholder: String
    @Binding var text: String
    var hint: String?
    var error: String?
    var isNew = false
    /// 普通文本输入（如手机号、验证码），不加显示切换。
    var plain = false
    var identifier: String?

    @State private var revealed = false
    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            if let label {
                Text(verbatim: label)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .padding(.horizontal, 20)
                    .padding(.bottom, 6)
            }
            HStack(spacing: 12) {
                input
                if !plain {
                    Button { revealed.toggle() } label: {
                        V4Icon(revealed ? "eye_off" : "eye", size: .sm)
                            .foregroundColor(theme.colors.textTertiary)
                            .frame(width: 32, height: 32)
                            .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(Text(verbatim: RedCodeL10n.string(revealed ? "hide" : "show")))
                }
            }
            .padding(.leading, 16)
            .padding(.trailing, plain ? 16 : 8)
            .frame(minHeight: 48)
            .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.surfaces.section))
            .overlay(
                RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous)
                    .stroke(theme.colors.danger, lineWidth: error == nil ? 0 : 1)
            )
            .padding(.horizontal, 16)
            if let message = error ?? hint {
                Text(verbatim: message)
                    .font(theme.font(.sm))
                    .foregroundColor(error != nil ? theme.colors.danger : theme.colors.textSecondary)
                    .lineSpacing(3)
                    .padding(.horizontal, 20)
                    .padding(.top, 8)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .padding(.bottom, 14)
    }

    @ViewBuilder
    private var input: some View {
        if staticRendering {
            let shown = text.isEmpty ? placeholder : (plain || revealed ? text : String(repeating: "•", count: text.count))
            Text(verbatim: shown)
                .font(theme.font(.lg))
                .foregroundColor(text.isEmpty ? theme.colors.textTertiary : theme.colors.text)
                .lineLimit(1)
                .frame(maxWidth: .infinity, alignment: .leading)
        } else {
            ZStack(alignment: .leading) {
                if text.isEmpty {
                    Text(verbatim: placeholder)
                        .font(theme.font(.lg))
                        .foregroundColor(theme.colors.textTertiary)
                        .lineLimit(1)
                        .allowsHitTesting(false)
                }
                Group {
                    if plain || revealed {
                        TextField("", text: $text).mineNoAutocorrect()
                    } else if isNew {
                        SecureField("", text: $text).redcodeTextContentTypeNewPassword()
                    } else {
                        SecureField("", text: $text).minePasswordContentType(isNew: false)
                    }
                }
                .textFieldStyle(.plain)
                .font(theme.font(.lg))
                .foregroundColor(theme.colors.text)
                .accessibilityLabel(Text(verbatim: label ?? placeholder))
                .accessibilityIdentifier(identifier ?? "v4-secure-field")
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
    }
}

/// 页面底部主按钮（原型 `.kfoot .btn`）：左右 16、50 高全宽胶囊。
struct V4AccountFooterButton: View {
    let title: String
    var kind: V4Button.Kind = .primary
    var enabled = true
    var busy = false
    var identifier: String?
    let action: () -> Void

    var body: some View {
        V4Button(title, kind: kind, size: .large, action: action)
            .disabled(!enabled || busy)
            .padding(EdgeInsets(top: 6, leading: 16, bottom: 14, trailing: 16))
            .accessibilityIdentifier(identifier ?? "v4-account-submit")
    }
}

/// 加载中 / 错误 / 空态按 `V4AccountListPhase` 切换；内容态交给调用方。
struct V4AccountPhaseView<Content: View>: View {
    let phase: V4AccountListPhase
    let loadingText: String
    let errorTitle: String
    let emptyIcon: String
    let emptyTitle: String
    var emptyMessage: String?
    let onRetry: () -> Void
    @ViewBuilder let content: () -> Content

    var body: some View {
        switch phase {
        case .loading:
            V4Loading(loadingText)
        case let .error(message):
            V4ErrorState(title: errorTitle, message: message, retry: onRetry)
        case .empty:
            V4EmptyState(icon: emptyIcon, title: emptyTitle, message: emptyMessage)
        case .content:
            content()
        }
    }
}

// MARK: - 账号与安全

/// 账号与安全（原型 `account`）：账号信息、安全入口（修改密码 / 登录设备 / 登录记录 / 加密设备 / 黑名单）、注销账号。
struct V4AccountSecurityContent: View {
    enum Destination: String, Identifiable, Hashable, CaseIterable {
        case password, devices, history, e2ee, blocked, deactivate
        var id: String { rawValue }
    }

    let username: String
    var email: String?
    /// 只有 E2EE 运行模式才显示“加密设备”（与 v3 一致）。
    var showsE2ee = false
    var e2eeSummary: String?
    let onOpen: (Destination) -> Void

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            V4Section(RedCodeL10n.string("account_info")) {
                V4SettingsRow(RedCodeL10n.string("account"), trailing: .value(username, chevron: false))
                if let email, !email.isEmpty {
                    V4SettingsRow(RedCodeL10n.string("mine_account_email"), trailing: .value(email, chevron: false), separator: true)
                }
            }
            V4Section(RedCodeL10n.string("sign_in_security")) {
                row(.password, separator: false)
                row(.devices, separator: true)
                row(.history, separator: true)
                if showsE2ee { row(.e2ee, separator: true) }
                row(.blocked, separator: true)
            }
            V4Section(footer: RedCodeL10n.string("deactivate_account_description")) {
                V4SettingsRow(RedCodeL10n.string("deactivate_account"), tone: .danger) { onOpen(.deactivate) }
                    .accessibilityIdentifier("account-security-deactivate")
            }
        }
        .accessibilityIdentifier("account-security-screen")
    }

    private func row(_ destination: Destination, separator: Bool) -> some View {
        let (icon, tint, title, subtitle): (String, V4IconTint, String, String) = switch destination {
        case .password: ("key", .blue, "change_password", RedCodeL10n.string("change_password_description"))
        case .devices: ("devices", .orange, "login_devices", RedCodeL10n.string("login_devices_description"))
        case .history: ("clock", .gray, "login_history", RedCodeL10n.string("login_history_description"))
        case .e2ee: ("shield", .green, "encryption_devices", e2eeSummary ?? RedCodeL10n.string("encryption_devices_description"))
        case .blocked: ("close", .red, "blocked_users", RedCodeL10n.string("blocked_users_description"))
        case .deactivate: ("alert", .red, "deactivate_account", "")
        }
        return V4SettingsRow(
            RedCodeL10n.string(title),
            subtitle: subtitle,
            leading: .tinted(icon, tint),
            trailing: .chevron,
            separator: separator
        ) { onOpen(destination) }
        .accessibilityIdentifier("account-security-\(destination.rawValue)")
    }
}

// MARK: - 登录设备

/// 登录设备（原型 `devices`）：说明头、当前设备、其他设备（下线胶囊）、登录记录入口；加载 / 错误态。
struct V4LoginDevicesContent: View {
    let devices: [AuthDeviceInfo]
    let isLoading: Bool
    let errorMessage: String?
    var operatingDeviceID: String?
    var now = Date()
    let onRevoke: (AuthDeviceInfo) -> Void
    let onRetry: () -> Void
    var onHistory: (() -> Void)?
    @Environment(\.v4Theme) private var theme

    private var current: [AuthDeviceInfo] { devices.filter(\.isCurrent) }
    private var others: [AuthDeviceInfo] { devices.filter { !$0.isCurrent } }

    var body: some View {
        let phase = V4AccountListPhase.resolve(isLoading: isLoading, errorMessage: errorMessage, isEmpty: devices.isEmpty)
        VStack(spacing: 0) {
            V4AccountPhaseView(
                phase: phase,
                loadingText: RedCodeL10n.string("v4_devices_loading"),
                errorTitle: RedCodeL10n.string("v4_devices_load_failed"),
                emptyIcon: "devices",
                emptyTitle: RedCodeL10n.string("mine_devices_empty"),
                onRetry: onRetry
            ) {
                list
            }
            if phase != .content, let onHistory { historySection(onHistory) }
        }
        .accessibilityIdentifier("login-devices-screen")
    }

    @ViewBuilder
    private var list: some View {
        V4AccountHero(icon: "devices", text: RedCodeL10n.string("v4_devices_hero"))
        if let errorMessage {
            V4AccountNote(text: errorMessage, warn: true, linkTitle: RedCodeL10n.string("retry"), onLink: onRetry)
        }
        if !current.isEmpty {
            V4Section(RedCodeL10n.string("v4_devices_current_section")) {
                ForEach(Array(current.enumerated()), id: \.element.deviceID) { index, device in
                    deviceRow(device, separator: index > 0)
                }
            }
        }
        if others.isEmpty {
            V4Section(RedCodeL10n.string("v4_devices_others_title")) {
                HStack(spacing: 10) {
                    V4Icon("check_circle", size: .md).foregroundColor(theme.colors.success)
                    Text(verbatim: RedCodeL10n.string("v4_devices_no_others"))
                        .font(theme.font(.md))
                        .foregroundColor(theme.colors.textSecondary)
                    Spacer(minLength: 0)
                }
                .padding(14)
            }
        } else {
            V4Section(
                RedCodeL10n.format("v4_devices_others_section", others.count),
                footer: RedCodeL10n.string("v4_devices_others_footer")
            ) {
                ForEach(Array(others.enumerated()), id: \.element.deviceID) { index, device in
                    deviceRow(device, separator: index > 0)
                }
            }
        }
        if let onHistory { historySection(onHistory) }
    }

    private func historySection(_ action: @escaping () -> Void) -> some View {
        V4Section {
            V4SettingsRow(RedCodeL10n.string("login_history"), leading: .tinted("clock", .gray), trailing: .chevron, action: action)
                .accessibilityIdentifier("login-devices-history")
        }
    }

    private func deviceRow(_ device: AuthDeviceInfo, separator: Bool) -> some View {
        let platform = LoginHistoryPresentation.platformLabel(device.platform)
        let activity = device.lastSeenAt.map { MineActivityTime.format($0, now: now) } ?? RedCodeL10n.string("mine_devices_recent")
        return V4AccountItemRow(
            icon: V4DeviceIcon.icon(platform: device.platform),
            tint: V4DeviceIcon.tint(platform: device.platform),
            title: V4DeviceIcon.displayName(device),
            subtitles: [device.isCurrent ? platform : "\(platform) · \(activity)"],
            separator: separator
        ) {
            if device.isCurrent {
                Text(verbatim: RedCodeL10n.string("mine_devices_current"))
                    .font(theme.font(.md))
                    .foregroundColor(theme.accent.accent)
            } else {
                V4Pill(title: RedCodeL10n.string("revoke"), busy: operatingDeviceID == device.deviceID) { onRevoke(device) }
                    .accessibilityIdentifier("auth-device-revoke-\(device.deviceID)")
            }
        }
        .accessibilityIdentifier("auth-device-\(device.deviceID)")
    }
}

// MARK: - 登录记录

/// 登录记录（原型 `history`）：失败提示条、按天分组的记录（成功 / 失败标签与时间）；加载 / 错误 / 空态。
struct V4LoginHistoryContent: View {
    let records: [LoginHistoryRecord]
    let isLoading: Bool
    let errorMessage: String?
    var now = Date()
    var calendar = Calendar.current
    let onRetry: () -> Void
    var onChangePassword: (() -> Void)?
    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4AccountPhaseView(
            phase: V4AccountListPhase.resolve(isLoading: isLoading, errorMessage: errorMessage, isEmpty: records.isEmpty),
            loadingText: RedCodeL10n.string("v4_history_loading"),
            errorTitle: RedCodeL10n.string("v4_history_load_failed"),
            emptyIcon: "clock",
            emptyTitle: RedCodeL10n.string("mine_history_empty_title"),
            emptyMessage: RedCodeL10n.string("mine_history_empty_hint"),
            onRetry: onRetry
        ) {
            VStack(spacing: 0) {
                let failures = V4LoginHistoryGrouping.failureCount(records)
                if failures > 0 {
                    V4AccountNote(
                        text: RedCodeL10n.format("v4_history_failed_note", failures),
                        warn: true,
                        linkTitle: onChangePassword == nil ? nil : RedCodeL10n.string("change_password"),
                        onLink: onChangePassword
                    )
                } else if let errorMessage {
                    V4AccountNote(text: errorMessage, warn: true, linkTitle: RedCodeL10n.string("retry"), onLink: onRetry)
                } else {
                    Color.clear.frame(height: 8)
                }
                ForEach(V4LoginHistoryGrouping.groups(records, now: now, calendar: calendar)) { group in
                    V4Section(group.title) {
                        ForEach(Array(group.records.enumerated()), id: \.element.id) { index, record in
                            row(record, separator: index > 0)
                        }
                    }
                }
            }
        }
        .accessibilityIdentifier("login-history-screen")
    }

    private func row(_ record: LoginHistoryRecord, separator: Bool) -> some View {
        V4AccountItemRow(
            icon: V4DeviceIcon.icon(platform: record.platform),
            tint: record.success ? .gray : .red,
            title: LoginHistoryPresentation.deviceLabel(record),
            subtitles: [V4LoginHistoryGrouping.subtitle(record)],
            separator: separator
        ) {
            VStack(alignment: .trailing, spacing: 3) {
                Text(verbatim: V4LoginHistoryGrouping.timeOfDay(record, calendar: calendar))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                V4AccountTag(
                    text: record.success ? RedCodeL10n.string("mine_history_success") : V4LoginHistoryGrouping.failureTag(record),
                    kind: record.success ? .ok : .bad
                )
            }
        }
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("login-history-record-\(record.id)")
    }
}

// MARK: - 加密设备

/// 加密设备（原型 `e2ee`）：说明头、待批准（批准按钮）、已批准设备（指纹、当前标签、撤销）；加载 / 错误 / 空态。
struct V4E2eeDevicesContent: View {
    let devices: [E2eeDeviceInfo]
    let currentDeviceID: String?
    let isLoading: Bool
    let errorMessage: String?
    var operatingDeviceID: String?
    let onApprove: (E2eeDeviceInfo) -> Void
    let onRevoke: (E2eeDeviceInfo) -> Void
    let onRetry: () -> Void

    var body: some View {
        VStack(spacing: 0) {
            V4AccountHero(icon: "shield", text: RedCodeL10n.string("e2ee_device_safety_hint"))
            V4AccountPhaseView(
                phase: V4AccountListPhase.resolve(isLoading: isLoading, errorMessage: errorMessage, isEmpty: devices.isEmpty),
                loadingText: RedCodeL10n.string("loading"),
                errorTitle: RedCodeL10n.string("v4_e2ee_load_failed"),
                emptyIcon: "shield",
                emptyTitle: RedCodeL10n.string("no_encryption_devices"),
                onRetry: onRetry
            ) {
                sections
            }
        }
        .accessibilityIdentifier("e2ee-devices-screen")
    }

    @ViewBuilder
    private var sections: some View {
        let split = V4E2eeDeviceSections.split(devices, currentDeviceID: currentDeviceID)
        if let errorMessage {
            V4AccountNote(text: errorMessage, warn: true, linkTitle: RedCodeL10n.string("retry"), onLink: onRetry)
        }
        if !split.pending.isEmpty {
            V4Section(RedCodeL10n.format("v4_e2ee_pending_section", split.pending.count), footer: RedCodeL10n.string("e2ee_device_pending_hint")) {
                ForEach(Array(split.pending.enumerated()), id: \.element.id) { index, device in
                    row(device, separator: index > 0)
                }
            }
        }
        if !split.others.isEmpty {
            V4Section(RedCodeL10n.string("v4_e2ee_approved_section")) {
                ForEach(Array(split.others.enumerated()), id: \.element.id) { index, device in
                    row(device, separator: index > 0)
                }
            }
        }
    }

    private func row(_ device: E2eeDeviceInfo, separator: Bool) -> some View {
        let isCurrent = device.id == currentDeviceID
        var lines = [V4E2eeDeviceSections.statusLabel(device.status)]
        if !device.credentialFingerprint.isEmpty {
            lines.append(RedCodeL10n.format("e2ee_device_fingerprint", device.credentialFingerprint))
        }
        let pending = device.status == "pending_approval"
        return V4AccountItemRow(
            icon: "smartphone",
            tint: pending ? .orange : (device.status == "revoked" ? .gray : .green),
            title: device.deviceLabel.isEmpty ? RedCodeL10n.string("unnamed_device") : device.deviceLabel,
            titleTag: isCurrent ? RedCodeL10n.string("mine_devices_current") : nil,
            subtitles: lines,
            subtitleDanger: device.status == "revoked",
            separator: separator
        ) {
            if operatingDeviceID == device.id {
                V4Spinner(size: 18)
            } else if pending {
                V4Pill(title: RedCodeL10n.string("approve"), primary: true) { onApprove(device) }
                    .disabled(operatingDeviceID != nil)
                    .accessibilityIdentifier("e2ee-approve-\(device.id)")
            } else if device.status == "active" && !isCurrent {
                V4Pill(title: RedCodeL10n.string("revoke")) { onRevoke(device) }
                    .disabled(operatingDeviceID != nil)
                    .accessibilityIdentifier("e2ee-revoke-\(device.id)")
            }
        }
    }
}

// MARK: - 修改密码

/// 修改密码（原型 `password`）：当前 / 新 / 确认密码、规则提示、主按钮；成功态；保留 v3 的“验证码重置”分组。
struct V4PasswordContent: View {
    @Binding var oldPassword: String
    @Binding var newPassword: String
    @Binding var confirmPassword: String
    @Binding var resetPhone: String
    @Binding var resetCode: String
    @Binding var resetNewPassword: String
    @Binding var resetConfirmPassword: String
    let isSubmitting: Bool
    let errorMessage: String?
    let noticeMessage: String?
    let succeeded: Bool
    let onSubmit: () -> Void
    let onReset: () -> Void
    let onDone: () -> Void
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Group {
            if succeeded {
                V4EmptyState(
                    icon: "check",
                    title: RedCodeL10n.string("mine_password_changed"),
                    message: RedCodeL10n.string("mine_password_changed_hint"),
                    actionTitle: RedCodeL10n.string("mine_done"),
                    action: onDone
                )
                .accessibilityIdentifier("password-success")
            } else {
                form
            }
        }
        .accessibilityIdentifier("password-screen")
    }

    private var canSubmit: Bool {
        !isSubmitting && !oldPassword.isEmpty && !newPassword.isEmpty && !confirmPassword.isEmpty
    }

    private var canReset: Bool {
        !isSubmitting && !resetPhone.isEmpty && !resetCode.isEmpty && !resetNewPassword.isEmpty && !resetConfirmPassword.isEmpty
    }

    private var form: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 14)
            V4AccountSecureField(
                label: RedCodeL10n.string("mine_password_current"),
                placeholder: RedCodeL10n.string("enter_password"),
                text: $oldPassword,
                identifier: "password-current"
            )
            V4AccountSecureField(
                label: RedCodeL10n.string("mine_password_new"),
                placeholder: RedCodeL10n.string("password_minimum"),
                text: $newPassword,
                hint: RedCodeL10n.string("mine_password_rule"),
                isNew: true,
                identifier: "password-new"
            )
            V4AccountSecureField(
                label: RedCodeL10n.string("mine_password_confirm"),
                placeholder: RedCodeL10n.string("confirm_password_hint"),
                text: $confirmPassword,
                error: errorMessage,
                isNew: true,
                identifier: "password-confirm"
            )
            if let noticeMessage {
                V4AccountNote(text: noticeMessage)
            }
            V4AccountFooterButton(
                title: RedCodeL10n.string(isSubmitting ? "mine_password_submitting" : "change_password"),
                enabled: canSubmit,
                identifier: "password-submit",
                action: onSubmit
            )
            resetSection
        }
    }

    /// 保留原有“已登录态验证码重置密码”能力（`POST /auth/password/reset`），放在下方独立分组。
    private var resetSection: some View {
        VStack(spacing: 0) {
            Text(verbatim: RedCodeL10n.string("mine_reset_title").uppercased())
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.textSecondary)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(EdgeInsets(top: 18, leading: 32, bottom: 6, trailing: 32))
            V4AccountSecureField(placeholder: RedCodeL10n.string("mine_reset_phone"), text: $resetPhone, plain: true, identifier: "password-reset-phone")
            V4AccountSecureField(placeholder: RedCodeL10n.string("mine_reset_code"), text: $resetCode, plain: true, identifier: "password-reset-code")
            V4AccountSecureField(placeholder: RedCodeL10n.string("mine_password_new"), text: $resetNewPassword, isNew: true, identifier: "password-reset-new")
            V4AccountSecureField(
                placeholder: RedCodeL10n.string("mine_password_confirm"),
                text: $resetConfirmPassword,
                hint: RedCodeL10n.string("mine_reset_hint"),
                isNew: true,
                identifier: "password-reset-confirm"
            )
            V4AccountFooterButton(
                title: RedCodeL10n.string("mine_reset_submit"),
                kind: .ghost,
                enabled: canReset,
                identifier: "password-reset-submit",
                action: onReset
            )
        }
    }
}

// MARK: - 注销账号

/// 注销账号（原型 `deactivate`）：危险说明头、确认短语输入、“我已了解”勾选、危险主按钮；完成态。
struct V4DeactivateContent: View {
    let username: String
    let confirmationPhrase: String
    @Binding var confirmation: String
    let agreed: Bool
    let isSubmitting: Bool
    let canSubmit: Bool
    let errorMessage: String?
    let isSuccess: Bool
    let onToggleAgree: () -> Void
    let onSubmit: () -> Void
    let onComplete: () -> Void

    var body: some View {
        Group {
            if isSuccess {
                V4EmptyState(
                    icon: "check",
                    title: RedCodeL10n.string("mine_deactivate_done_title"),
                    message: RedCodeL10n.string("mine_deactivate_done_body"),
                    actionTitle: RedCodeL10n.string("mine_done"),
                    action: onComplete
                )
                .accessibilityIdentifier("deactivate-complete")
            } else {
                form
            }
        }
        .accessibilityIdentifier("deactivate-screen")
    }

    private var form: some View {
        VStack(spacing: 0) {
            V4AccountHero(
                icon: "alert",
                title: RedCodeL10n.string("mine_deactivate_warning_title"),
                text: RedCodeL10n.string("mine_deactivate_warning_body"),
                danger: true
            )
            V4Section {
                V4SettingsRow(RedCodeL10n.string("mine_deactivate_agree"), trailing: .check(agreed), action: onToggleAgree)
                    .accessibilityIdentifier("deactivate-agree")
                    .accessibilityAddTraits(agreed ? .isSelected : [])
            }
            V4AccountSecureField(
                label: RedCodeL10n.format("mine_deactivate_input_prompt", confirmationPhrase),
                placeholder: confirmationPhrase,
                text: $confirmation,
                error: errorMessage,
                plain: true,
                identifier: "deactivate-confirmation"
            )
            V4AccountFooterButton(
                title: RedCodeL10n.string(isSubmitting ? "mine_deactivate_submitting" : "mine_deactivate_submit"),
                kind: .danger,
                enabled: canSubmit,
                identifier: "deactivate-submit",
                action: onSubmit
            )
        }
    }
}

// MARK: - 帮助与反馈

/// 帮助与反馈（原型 `feedback`）：常见问题入口（可选）、问题类型分段、描述（计数）、联系方式、提交；完成态。
struct V4FeedbackContent: View {
    struct Category: Identifiable, Hashable {
        let value: String
        let title: String
        var id: String { value }
    }

    struct FAQ: Identifiable {
        let id: String
        let title: String
        let action: () -> Void
    }

    let categories: [Category]
    @Binding var category: String
    @Binding var content: String
    @Binding var contact: String
    let maxContentLength: Int
    let isSubmitting: Bool
    let errorMessage: String?
    let submitted: Bool
    var faqs: [FAQ] = []
    let onSubmit: () -> Void
    let onContinue: () -> Void

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        Group {
            if submitted {
                V4EmptyState(
                    icon: "check",
                    title: RedCodeL10n.string("feedback_submitted"),
                    message: RedCodeL10n.string("feedback_thanks"),
                    actionTitle: RedCodeL10n.string("continue_feedback"),
                    action: onContinue
                )
                .accessibilityIdentifier("feedback-success")
            } else {
                form
            }
        }
        .accessibilityIdentifier("feedback-screen")
    }

    private var canSubmit: Bool {
        !content.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty && !isSubmitting
    }

    private var form: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            if !faqs.isEmpty {
                V4Section(RedCodeL10n.string("v4_feedback_faq")) {
                    ForEach(Array(faqs.enumerated()), id: \.element.id) { index, faq in
                        V4SettingsRow(faq.title, trailing: .chevron, separator: index > 0, action: faq.action)
                    }
                }
            }
            sectionTitle(RedCodeL10n.string("feedback_category"))
            V4SegmentedControl(categories.map { V4SegmentItem(id: $0.value, title: $0.title) }, selection: $category)
                .padding(.horizontal, 16)
                .padding(.bottom, 14)
            sectionTitle(RedCodeL10n.string("feedback_content"))
            editor
            Text(verbatim: "\(content.count)/\(maxContentLength)")
                .font(theme.font(.xs))
                .foregroundColor(theme.colors.textSecondary)
                .frame(maxWidth: .infinity, alignment: .trailing)
                .padding(EdgeInsets(top: 6, leading: 20, bottom: 10, trailing: 20))
            V4FormField(
                label: RedCodeL10n.string("contact_optional"),
                placeholder: RedCodeL10n.string("contact_hint"),
                text: $contact,
                error: errorMessage,
                identifier: "feedback-contact"
            )
            .padding(.bottom, 14)
            V4AccountFooterButton(
                title: RedCodeL10n.string(isSubmitting ? "feedback_submitting" : "submit_feedback"),
                enabled: canSubmit,
                identifier: "feedback-submit",
                action: onSubmit
            )
        }
    }

    private func sectionTitle(_ text: String) -> some View {
        Text(verbatim: text.uppercased())
            .font(theme.font(.sm))
            .foregroundColor(theme.colors.textSecondary)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(EdgeInsets(top: 6, leading: 32, bottom: 6, trailing: 32))
    }

    @ViewBuilder
    private var editor: some View {
        let shape = RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous)
        Group {
            if staticRendering {
                Text(verbatim: content.isEmpty ? RedCodeL10n.string("feedback_content_hint") : content)
                    .font(theme.font(.md))
                    .foregroundColor(content.isEmpty ? theme.colors.textTertiary : theme.colors.text)
                    .frame(maxWidth: .infinity, minHeight: 112, alignment: .topLeading)
                    .padding(EdgeInsets(top: 12, leading: 16, bottom: 12, trailing: 16))
            } else {
                ZStack(alignment: .topLeading) {
                    TextEditor(text: Binding(get: { content }, set: { if $0.count <= maxContentLength { content = $0 } }))
                        .font(theme.font(.md))
                        .foregroundColor(theme.colors.text)
                        .redcodeScrollContentBackgroundHidden()
                        .frame(minHeight: 120)
                        .padding(.horizontal, 11)
                        .padding(.vertical, 4)
                        .accessibilityIdentifier("feedback-content")
                    if content.isEmpty {
                        Text(verbatim: RedCodeL10n.string("feedback_content_hint"))
                            .font(theme.font(.md))
                            .foregroundColor(theme.colors.textTertiary)
                            .padding(EdgeInsets(top: 12, leading: 16, bottom: 0, trailing: 16))
                            .allowsHitTesting(false)
                    }
                }
            }
        }
        .background(shape.fill(theme.surfaces.section))
        .padding(.horizontal, 16)
    }
}

// MARK: - 关于

/// 关于（原型 `about`）：Logo + 应用名 + 版本、更新卡片（检查中 / 失败 / 已是最新 / 发现新版本）、消息运行模式、
/// 协议与网络诊断入口、字体授权。
struct V4AboutContent: View {
    struct RuntimeInfo: Equatable {
        let storage: String
        let audit: String
        let notice: String
    }

    let appName: String
    let currentVersion: String
    let phase: V4AboutUpdatePhase
    let runtime: RuntimeInfo
    var showsNetworkDiagnostics = false
    /// App Store 包且后台没配商店链接：新版本卡片提示去 App Store 更新（不给外部下载）。
    var showsAppStoreHint = false
    /// 本地诊断日志可用时显示「诊断日志」导出入口（011 T041）。
    var showsDiagnosticLogs = false
    let onCheck: () -> Void
    let onUpdate: () -> Void
    let onDocument: (SettingsDocumentKind) -> Void
    var onNetworkDiagnostics: () -> Void = {}
    var onDiagnosticLogs: () -> Void = {}

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            header
            updateCard
            V4Section(RedCodeL10n.string("mine_about_runtime_title"), footer: runtime.notice) {
                // 取值较长（西语），放副标题而不是右侧值，避免两边都被截断。
                V4SettingsRow(RedCodeL10n.string("mine_about_server_storage"), subtitle: runtime.storage)
                V4SettingsRow(RedCodeL10n.string("mine_about_content_audit"), subtitle: runtime.audit, separator: true)
            }
            V4Section {
                V4SettingsRow(RedCodeL10n.string("legal_user_agreement_title"), trailing: .chevron) { onDocument(.userAgreement) }
                    .accessibilityIdentifier("about-user-agreement")
                V4SettingsRow(RedCodeL10n.string("legal_privacy_policy_title"), trailing: .chevron, separator: true) { onDocument(.privacyPolicy) }
                    .accessibilityIdentifier("about-privacy-policy")
                if showsNetworkDiagnostics {
                    V4SettingsRow(RedCodeL10n.string("network_diagnostics"), trailing: .chevron, separator: true, action: onNetworkDiagnostics)
                        .accessibilityIdentifier("about-network-diagnostics")
                }
                if showsDiagnosticLogs {
                    V4SettingsRow(RedCodeL10n.string("diagnostic_logs"), trailing: .chevron, separator: true, action: onDiagnosticLogs)
                        .accessibilityIdentifier("about-diagnostic-logs")
                }
            }
        }
        .accessibilityIdentifier("version-screen")
    }

    private var header: some View {
        VStack(spacing: 0) {
            BrandLogo(size: 84)
                .accessibilityIdentifier("version-mark")
            Text(verbatim: appName)
                .font(theme.font(.xxl, weight: .bold))
                .foregroundColor(theme.colors.text)
                .padding(.top, 12)
                .padding(.bottom, 2)
            Text(verbatim: RedCodeL10n.format("mine_about_platform_version", currentVersion))
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.textSecondary)
        }
        .frame(maxWidth: .infinity)
        .padding(EdgeInsets(top: 8, leading: 16, bottom: 18, trailing: 16))
    }

    @ViewBuilder
    private var updateCard: some View {
        switch phase {
        case .checking:
            V4Section {
                HStack(spacing: 12) {
                    V4Spinner(size: 20)
                    Text(verbatim: RedCodeL10n.string("checking_updates"))
                        .font(theme.font(.md))
                        .foregroundColor(theme.colors.text)
                    Spacer(minLength: 0)
                }
                .padding(.horizontal, 14)
                .frame(minHeight: 46)
                .accessibilityIdentifier("version-state-loading")
            }
        case let .failed(message):
            V4Section {
                V4SettingsRow(
                    RedCodeL10n.string("version_check_failed"),
                    subtitle: message,
                    leading: .tinted("alert", .red)
                )
                .accessibilityIdentifier("version-check-error")
                V4SettingsRow(RedCodeL10n.string("check_again"), tone: .accent, centered: true, separator: true, action: onCheck)
                    .accessibilityIdentifier("version-retry")
            }
        case .upToDate:
            V4Section {
                V4SettingsRow(
                    RedCodeL10n.string("latest_version"),
                    subtitle: RedCodeL10n.format("current_version", currentVersion),
                    leading: .tinted("check", .green)
                )
                .accessibilityIdentifier("version-state-latest")
                V4SettingsRow(RedCodeL10n.string("check_again"), tone: .accent, centered: true, separator: true, action: onCheck)
            }
        case let .available(info, forced, hasLink):
            available(info, forced: forced, hasLink: hasLink)
        }
    }

    private func available(_ info: AppVersionInfo, forced: Bool, hasLink: Bool) -> some View {
        V4Section(footer: RedCodeL10n.string(forced ? "forced_update_note" : "optional_update_description")) {
            VStack(alignment: .leading, spacing: 12) {
                HStack(spacing: 12) {
                    V4Icon("sparkle", points: 20)
                        .foregroundColor(.white)
                        .frame(width: 30, height: 30)
                        .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(V4IconTint.blue.color))
                    VStack(alignment: .leading, spacing: 1) {
                        Text(verbatim: forced
                            ? RedCodeL10n.format("must_update_to", info.version)
                            : RedCodeL10n.format("new_version_found", info.version))
                            .font(theme.font(.md, weight: .semibold))
                            .foregroundColor(theme.colors.text)
                            .fixedSize(horizontal: false, vertical: true)
                            .accessibilityIdentifier("version-state-update")
                        if forced {
                            Text(verbatim: RedCodeL10n.string("required_compatibility_update"))
                                .font(theme.font(.sm))
                                .foregroundColor(theme.colors.danger)
                        }
                    }
                }
                if let notes = info.releaseNotes, !notes.isEmpty {
                    VStack(alignment: .leading, spacing: 4) {
                        Text(verbatim: RedCodeL10n.string("update_release_notes"))
                            .font(theme.font(.sm))
                            .foregroundColor(theme.colors.textSecondary)
                        Text(verbatim: notes)
                            .font(theme.font(.sm))
                            .foregroundColor(theme.colors.text)
                            .lineSpacing(3)
                            .fixedSize(horizontal: false, vertical: true)
                            .accessibilityIdentifier("version-release-notes")
                    }
                    .padding(12)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.colors.text.opacity(0.05)))
                }
                if !hasLink && showsAppStoreHint {
                    Text(verbatim: RedCodeL10n.string("update_app_store_hint"))
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .fixedSize(horizontal: false, vertical: true)
                        .accessibilityIdentifier("version-app-store-hint")
                }
                V4Button(RedCodeL10n.string(hasLink ? "update_action_update" : "check_again"), size: .alert, action: hasLink ? onUpdate : onCheck)
                    .accessibilityIdentifier("version-download")
            }
            .padding(14)
        }
    }
}

// MARK: - 协议正文

/// 用户协议 / 隐私政策正文（原型 `legal`）：大标题、更新日期、正文；加载 / 错误态。
struct V4SettingsDocumentContent: View {
    let title: String
    let updatedAt: String?
    let content: String?
    let isLoading: Bool
    let errorMessage: String?
    let onRetry: () -> Void
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Group {
            if content == nil, isLoading {
                V4Loading(RedCodeL10n.string("loading"))
            } else if content == nil, let errorMessage {
                V4ErrorState(title: RedCodeL10n.string("mine_load_failed"), message: errorMessage, retry: onRetry)
            } else {
                VStack(alignment: .leading, spacing: 0) {
                    Text(verbatim: title)
                        .font(theme.font(.xxl, weight: .bold))
                        .foregroundColor(theme.colors.text)
                        .fixedSize(horizontal: false, vertical: true)
                    if let updatedAt {
                        Text(verbatim: RedCodeL10n.format("mine_document_updated_at", SettingsDocumentText.displayDate(updatedAt)))
                            .font(theme.font(.sm))
                            .foregroundColor(theme.colors.textSecondary)
                            .padding(.top, 6)
                    }
                    Text(verbatim: SettingsDocumentText.plainText(fromHTML: content ?? RedCodeL10n.string("mine_document_empty")))
                        .font(theme.font(.md))
                        .foregroundColor(theme.colors.text)
                        .lineSpacing(theme.fontScale.scaled(V4TextSize.md.points) * 0.45)
                        .fixedSize(horizontal: false, vertical: true)
                        .padding(.top, 18)
                        .accessibilityIdentifier("document-content")
                }
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(EdgeInsets(top: 16, leading: 20, bottom: 32, trailing: 20))
            }
        }
        .accessibilityIdentifier("legal-document-screen")
    }
}
