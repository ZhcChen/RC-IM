import SwiftUI
import RedCodeCore
import RedCodeNetworking

// v4 设置各页的显示部分（011 T030，原型 ui-v4/mobile/pages/settings.js）：设置首页、隐私与安全、通知与声音、
// 外观、数据与存储、聊天分组列表与编辑、选择会话、语言。只负责显示，数据与动作由容器（`V4SettingsContainers.swift`）传入，
// 快照测试直接渲染这些部件。

// MARK: - 通用

/// 说明头（原型 `.st-hero`）：64pt 主色浅底圆形图标 + 次要色说明。
struct V4SettingsHero: View {
    let icon: String
    let text: String
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 6) {
            V4Icon(icon, points: 32)
                .foregroundColor(theme.accent.accent)
                .frame(width: 64, height: 64)
                .background(Circle().fill(theme.accent.accentSoft))
                .padding(.bottom, 6)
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

/// 读取服务端设置中的占位行。
struct V4SettingsLoadingRow: View {
    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 10) {
            V4Spinner(size: 18)
            Text(verbatim: RedCodeL10n.string("loading"))
                .font(theme.font(.md))
                .foregroundColor(theme.colors.textSecondary)
            Spacer(minLength: 0)
        }
        .padding(.horizontal, 14)
        .frame(minHeight: 46)
    }
}

// MARK: - 设置首页

/// 设置 Tab 首页（原型 `settingsRoot`）：分组入口 + 退出登录。
struct V4SettingsRootContent: View {
    let sections: [[V4SettingsEntry]]
    /// 行右侧的值（外观 = 当前主题、语言 = 当前语言、聊天分组 = 个数、关于 = 版本号）。
    let values: [V4SettingsEntry: String]
    let onSelect: (V4SettingsEntry) -> Void
    let onLogout: () -> Void
    /// 退出进行中：退出行显示“正在退出…”+ 进度圈，不可再点。
    var isLoggingOut = false

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            ForEach(Array(sections.enumerated()), id: \.offset) { _, section in
                V4Section {
                    ForEach(Array(section.enumerated()), id: \.element) { index, entry in
                        V4SettingsRow(
                            entry.title,
                            leading: .tinted(entry.iconName, entry.tint),
                            trailing: values[entry].map { .value($0, chevron: true) } ?? .chevron,
                            separator: index > 0
                        ) { onSelect(entry) }
                        .accessibilityIdentifier(entry.accessibilityID)
                    }
                }
            }
            V4Section {
                if isLoggingOut {
                    HStack(spacing: 8) {
                        ProgressView().controlSize(.small)
                        V4SettingsRow(RedCodeL10n.string("v4_logging_out"), tone: .danger, centered: true)
                            .fixedSize()
                    }
                    .frame(maxWidth: .infinity)
                    .accessibilityElement(children: .combine)
                    .accessibilityIdentifier("logout-progress")
                } else {
                    V4SettingsRow(RedCodeL10n.string("log_out"), tone: .danger, centered: true, action: onLogout)
                        .accessibilityIdentifier("logout")
                }
            }
        }
    }
}

// MARK: - 隐私与安全

/// 隐私与安全（原型 `privacy`）。服务端项（手机号 / 最后在线 / 加我方式 / 通过手机号找到我 / 已读回执）
/// 只在 v4 服务端显示；“正在输入”与安全入口为现有能力，始终显示。019 FR-034：服务端项再加“谁可以拉我进群”，
/// 例外名单入口（手机号 / 通过手机号找到我 / 拉我进群）在 `exceptionCounts` 非 nil 时显示。
struct V4PrivacyContent: View {
    enum Picker: String, Identifiable {
        case phone, lastSeen, friendRequests, groupInvite
        var id: String { rawValue }
    }

    enum Destination: String {
        case blocked, devices, password, accountSecurity
    }

    struct Actions {
        var pick: (Picker) -> Void = { _ in }
        var setDiscoverable: (Bool) -> Void = { _ in }
        var setReadReceipts: (Bool) -> Void = { _ in }
        var setTyping: (Bool) -> Void = { _ in }
        var open: (Destination) -> Void = { _ in }
        var openExceptions: (PrivacyExceptionRule) -> Void = { _ in }
    }

    let settings: UserSettings?
    let isLoading: Bool
    let typingStatus: Bool
    /// 各规则例外名单人数（总是允许 + 从不允许）；nil 表示服务端 / 客户端不支持例外名单，不显示入口。
    var exceptionCounts: [PrivacyExceptionRule: Int]?
    let actions: Actions

    init(
        settings: UserSettings?,
        isLoading: Bool,
        typingStatus: Bool,
        exceptionCounts: [PrivacyExceptionRule: Int]? = nil,
        actions: Actions
    ) {
        self.settings = settings
        self.isLoading = isLoading
        self.typingStatus = typingStatus
        self.exceptionCounts = exceptionCounts
        self.actions = actions
    }

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            if let settings {
                V4Section(RedCodeL10n.string("privacy"), footer: RedCodeL10n.string("v4_privacy_last_seen_footer")) {
                    V4SettingsRow(
                        RedCodeL10n.string("v4_privacy_phone"),
                        trailing: .value(settings.phoneVisibility.title, chevron: true),
                        action: { actions.pick(.phone) }
                    )
                    .accessibilityIdentifier("privacy-phone")
                    V4SettingsRow(
                        RedCodeL10n.string("v4_privacy_last_seen"),
                        trailing: .value(settings.lastSeenVisibility.title, chevron: true),
                        separator: true,
                        action: { actions.pick(.lastSeen) }
                    )
                    .accessibilityIdentifier("privacy-last-seen")
                    V4SettingsRow(
                        RedCodeL10n.string("v4_privacy_friend_requests"),
                        trailing: .value(settings.friendRequestPolicy.title, chevron: true),
                        separator: true,
                        action: { actions.pick(.friendRequests) }
                    )
                    .accessibilityIdentifier("privacy-friend-requests")
                    V4SettingsRow(
                        RedCodeL10n.string("v4_privacy_find_by_phone"),
                        trailing: .toggle(Binding(get: { settings.discoverableByPhone }, set: { actions.setDiscoverable($0) })),
                        separator: true
                    )
                    .accessibilityIdentifier("privacy-find-by-phone")
                }
                V4Section(footer: RedCodeL10n.string("v4_privacy_group_invite_footer")) {
                    V4SettingsRow(
                        RedCodeL10n.string("v4_privacy_group_invite"),
                        trailing: .value(settings.groupInvitePolicy.title, chevron: true),
                        action: { actions.pick(.groupInvite) }
                    )
                    .accessibilityIdentifier("privacy-group-invite")
                }
                if let exceptionCounts {
                    V4Section(RedCodeL10n.string("v4_privacy_exceptions"), footer: RedCodeL10n.string("v4_privacy_exceptions_footer")) {
                        ForEach(Array(PrivacyExceptionRule.allCases.enumerated()), id: \.element) { index, rule in
                            let count = exceptionCounts[rule] ?? 0
                            V4SettingsRow(
                                RedCodeL10n.string(rule.rowKey),
                                trailing: count > 0
                                    ? .value(RedCodeL10n.format("v4_privacy_exceptions_count", count), chevron: true)
                                    : .chevron,
                                separator: index > 0,
                                action: { actions.openExceptions(rule) }
                            )
                            .accessibilityIdentifier("privacy-exceptions-\(rule.slug)")
                        }
                    }
                }
            } else if isLoading {
                V4Section(RedCodeL10n.string("privacy")) { V4SettingsLoadingRow() }
            }
            V4Section(RedCodeL10n.string("v4_privacy_messages")) {
                if let settings {
                    V4SettingsRow(
                        RedCodeL10n.string("read_receipts"),
                        subtitle: RedCodeL10n.string("v4_privacy_read_receipts_hint"),
                        trailing: .toggle(Binding(get: { settings.readReceiptsEnabled }, set: { actions.setReadReceipts($0) }))
                    )
                    .accessibilityIdentifier("privacy-read-receipts")
                }
                V4SettingsRow(
                    RedCodeL10n.string("typing_status"),
                    subtitle: RedCodeL10n.string("typing_status_description"),
                    trailing: .toggle(Binding(get: { typingStatus }, set: { actions.setTyping($0) })),
                    separator: settings != nil
                )
                .accessibilityIdentifier("privacy-typing")
            }
            V4Section(RedCodeL10n.string("v4_privacy_security"), footer: RedCodeL10n.string("v4_privacy_blocked_footer")) {
                V4SettingsRow(
                    RedCodeL10n.string("blocked_users"),
                    leading: .tinted("close", .red),
                    trailing: .chevron,
                    action: { actions.open(.blocked) }
                )
                .accessibilityIdentifier("privacy-blocked")
                V4SettingsRow(
                    RedCodeL10n.string("login_devices"),
                    leading: .tinted("devices", .orange),
                    trailing: .chevron,
                    separator: true,
                    action: { actions.open(.devices) }
                )
                .accessibilityIdentifier("privacy-devices")
                V4SettingsRow(
                    RedCodeL10n.string("change_password"),
                    leading: .tinted("key", .blue),
                    trailing: .chevron,
                    separator: true,
                    action: { actions.open(.password) }
                )
                .accessibilityIdentifier("privacy-password")
                V4SettingsRow(
                    RedCodeL10n.string("account_security"),
                    leading: .tinted("shield", .green),
                    trailing: .chevron,
                    separator: true,
                    action: { actions.open(.accountSecurity) }
                )
                .accessibilityIdentifier("privacy-account-security")
            }
        }
    }
}

// MARK: - 通知与声音

/// 通知与声音（原型 `notifications`）：私聊 / 群聊总开关与推送预览（服务端），@提及、接收通知、系统权限、
/// 消息摘要、文件提醒（本机现有项），重置全部通知设置（服务端）。
struct V4NotificationsContent: View {
    struct Actions {
        var setPrivate: (Bool) -> Void = { _ in }
        var setGroup: (Bool) -> Void = { _ in }
        var setPreview: (Bool) -> Void = { _ in }
        var setMentions: (Bool) -> Void = { _ in }
        var setEnabled: (Bool) -> Void = { _ in }
        var setSummaries: (Bool) -> Void = { _ in }
        var setFileAlerts: (Bool) -> Void = { _ in }
        var systemPermission: () -> Void = {}
        var reset: () -> Void = {}
    }

    let settings: UserSettings?
    let isLoading: Bool
    let local: NotificationPreferences
    /// 系统通知权限是否已开启；未开启时顶部显示提示条。
    let systemAllowed: Bool
    let systemActionTitle: String
    let isResetting: Bool
    let actions: Actions

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            if !systemAllowed { banner }
            V4Section(RedCodeL10n.string("v4_notifications_private")) {
                if let settings {
                    V4SettingsRow(
                        RedCodeL10n.string("v4_notifications_private_toggle"),
                        trailing: .toggle(Binding(get: { settings.notifyPrivate }, set: { actions.setPrivate($0) }))
                    )
                    .accessibilityIdentifier("notify-private")
                    V4SettingsRow(
                        RedCodeL10n.string("v4_notifications_preview"),
                        subtitle: RedCodeL10n.string("v4_notifications_preview_hint"),
                        trailing: .toggle(Binding(get: { settings.notifyShowPreview }, set: { actions.setPreview($0) })),
                        separator: true
                    )
                    .accessibilityIdentifier("notify-preview")
                } else if isLoading {
                    V4SettingsLoadingRow()
                } else {
                    V4SettingsRow(
                        RedCodeL10n.string("receive_notifications"),
                        trailing: .toggle(Binding(get: { local.enabled }, set: { actions.setEnabled($0) }))
                    )
                    .accessibilityIdentifier("notify-enabled")
                }
            }
            V4Section(RedCodeL10n.string("v4_notifications_group")) {
                if let settings {
                    V4SettingsRow(
                        RedCodeL10n.string("v4_notifications_group_toggle"),
                        trailing: .toggle(Binding(get: { settings.notifyGroup }, set: { actions.setGroup($0) }))
                    )
                    .accessibilityIdentifier("notify-group")
                }
                V4SettingsRow(
                    RedCodeL10n.string("mention_notifications"),
                    subtitle: RedCodeL10n.string("mention_notifications_description"),
                    trailing: .toggle(Binding(get: { local.mentions }, set: { actions.setMentions($0) })),
                    separator: settings != nil
                )
                .accessibilityIdentifier("notify-mentions")
            }
            V4Section(RedCodeL10n.string("v4_notifications_device"), footer: RedCodeL10n.string("v4_notifications_device_footer")) {
                if settings != nil {
                    V4SettingsRow(
                        RedCodeL10n.string("receive_notifications"),
                        trailing: .toggle(Binding(get: { local.enabled }, set: { actions.setEnabled($0) }))
                    )
                    .accessibilityIdentifier("notify-enabled")
                }
                V4SettingsRow(
                    RedCodeL10n.string("system_notification_permission"),
                    trailing: .value(systemActionTitle, chevron: true),
                    separator: settings != nil,
                    action: actions.systemPermission
                )
                .accessibilityIdentifier("notification-system-permission")
                V4SettingsRow(
                    RedCodeL10n.string("message_summaries"),
                    subtitle: RedCodeL10n.string("message_summaries_description"),
                    trailing: .toggle(Binding(get: { local.summaries }, set: { actions.setSummaries($0) })),
                    separator: true
                )
                V4SettingsRow(
                    RedCodeL10n.string("file_notifications"),
                    subtitle: RedCodeL10n.string("file_notifications_description"),
                    trailing: .toggle(Binding(get: { local.fileAlerts }, set: { actions.setFileAlerts($0) })),
                    separator: true
                )
            }
            if settings != nil {
                V4Section(footer: RedCodeL10n.string("v4_notifications_reset_footer")) {
                    V4SettingsRow(
                        RedCodeL10n.string(isResetting ? "media_clearing" : "v4_notifications_reset"),
                        tone: .danger,
                        action: isResetting ? nil : actions.reset
                    )
                    .accessibilityIdentifier("notify-reset")
                }
            }
        }
    }

    /// 系统通知未开启（原型 `.st-banner`）。
    private var banner: some View {
        HStack(spacing: 12) {
            V4Icon("bell", size: .md)
                .foregroundColor(theme.colors.danger)
                .frame(width: 36, height: 36)
                .background(Circle().fill(theme.colors.danger.opacity(0.12)))
            VStack(alignment: .leading, spacing: 2) {
                Text(verbatim: RedCodeL10n.string("v4_notifications_system_off"))
                    .font(theme.font(.md, weight: .semibold))
                    .foregroundColor(theme.colors.text)
                Text(verbatim: RedCodeL10n.string("system_notification_permission_disabled"))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            V4Button(systemActionTitle, kind: .ghost, action: actions.systemPermission).fixedSize()
        }
        .padding(14)
        .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.surfaces.section))
        .padding(.horizontal, V4Spacing.sectionInset)
        .padding(.bottom, 14)
        .accessibilityIdentifier("notify-system-banner")
    }
}

// MARK: - 外观

/// 外观（原型 `appearance`）：主题三选一、9 种主色、聊天字号（预览 + 4 档滑杆）、聊天背景、大表情动效、
/// 链接预览显示（本机）与发送链接预览（服务端，v3 服务端不显示）。
struct V4AppearanceContent: View {
    struct Actions {
        var selectTheme: (V4ThemeMode) -> Void = { _ in }
        var selectAccent: (String) -> Void = { _ in }
        var selectFontScale: (V4FontScale) -> Void = { _ in }
        var selectWallpaper: (V4ChatWallpaperOption) -> Void = { _ in }
        var setBigEmoji: (Bool) -> Void = { _ in }
        var setLinkPreviewDisplay: (Bool) -> Void = { _ in }
        var setSendLinkPreview: (Bool) -> Void = { _ in }
    }

    let themeMode: V4ThemeMode
    let accentID: String
    let fontScale: V4FontScale
    /// nil：当前是 v3 的纯色 / 自定义背景（不在 v4 选项里，不勾选任何一项）。
    let wallpaper: V4ChatWallpaperOption?
    let bigEmojiAnimation: Bool
    let linkPreviewDisplay: Bool
    /// 服务端“发送链接预览”；nil 表示服务端不支持（不显示该行）。
    let sendLinkPreview: Bool?
    let actions: Actions

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            V4Section(RedCodeL10n.string("v4_appearance_theme")) {
                HStack(spacing: 10) {
                    ForEach([V4ThemeMode.light, .dark, .system]) { mode in themeCard(mode) }
                }
                .padding(14)
            }
            V4Section(RedCodeL10n.string("v4_appearance_accent"), footer: RedCodeL10n.string("v4_appearance_accent_footer")) {
                LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 8), count: 3), spacing: 8) {
                    ForEach(V4Tokens.accents) { accent in accentButton(accent) }
                }
                .padding(14)
            }
            V4Section(RedCodeL10n.string("v4_appearance_font")) {
                fontPreview
                fontSlider
            }
            V4Section(RedCodeL10n.string("v4_appearance_wallpaper")) {
                LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 10), count: 3), spacing: 12) {
                    ForEach(V4ChatWallpaperOption.allCases) { option in wallpaperButton(option) }
                }
                .padding(14)
            }
            V4Section(footer: RedCodeL10n.string("v4_appearance_link_footer")) {
                V4SettingsRow(
                    RedCodeL10n.string("v4_appearance_big_emoji"),
                    subtitle: RedCodeL10n.string("v4_appearance_big_emoji_hint"),
                    trailing: .toggle(Binding(get: { bigEmojiAnimation }, set: { actions.setBigEmoji($0) }))
                )
                .accessibilityIdentifier("appearance-big-emoji")
                V4SettingsRow(
                    RedCodeL10n.string("v4_appearance_link_display"),
                    trailing: .toggle(Binding(get: { linkPreviewDisplay }, set: { actions.setLinkPreviewDisplay($0) })),
                    separator: true
                )
                .accessibilityIdentifier("appearance-link-display")
                if let sendLinkPreview {
                    V4SettingsRow(
                        RedCodeL10n.string("v4_appearance_link_send"),
                        subtitle: RedCodeL10n.string("v4_appearance_link_send_hint"),
                        trailing: .toggle(Binding(get: { sendLinkPreview }, set: { actions.setSendLinkPreview($0) })),
                        separator: true
                    )
                    .accessibilityIdentifier("appearance-link-send")
                }
            }
        }
    }

    // MARK: 主题

    private func themeCard(_ mode: V4ThemeMode) -> some View {
        let selected = themeMode == mode
        return Button { actions.selectTheme(mode) } label: {
            VStack(spacing: 8) {
                Group {
                    if mode == .system {
                        HStack(spacing: 0) {
                            V4ThemeMiniPreview(isDark: false, accentID: accentID)
                            V4ThemeMiniPreview(isDark: true, accentID: accentID)
                        }
                    } else {
                        V4ThemeMiniPreview(isDark: mode == .dark, accentID: accentID)
                    }
                }
                // 原型 aspect-ratio 0.78：三列卡片宽约 103pt，高度固定 132（GeometryReader 在 aspectRatio 下会塌成 0 高）。
                .frame(maxWidth: .infinity)
                .frame(height: 132)
                .clipShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
                .overlay(
                    RoundedRectangle(cornerRadius: 12, style: .continuous)
                        .strokeBorder(selected ? theme.accent.accent : theme.colors.separator, lineWidth: selected ? 2.5 : 1)
                )
                HStack(spacing: 6) {
                    V4Check(isOn: selected).scaleEffect(0.8).frame(width: 20, height: 20)
                    Text(verbatim: RedCodeL10n.string(mode.titleKey))
                        .font(theme.font(.sm, weight: .medium))
                        .foregroundColor(theme.colors.text)
                        .lineLimit(1)
                        .minimumScaleFactor(0.8)
                }
            }
            .frame(maxWidth: .infinity)
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.97))
        .accessibilityAddTraits(selected ? .isSelected : [])
        .accessibilityIdentifier("appearance-theme-\(mode.rawValue)")
    }

    // MARK: 主色

    private func accentButton(_ accent: V4Tokens.Accent) -> some View {
        let selected = accent.id == accentID
        let swatch = theme.isDark ? accent.dark.accent : accent.light.accent
        return Button { actions.selectAccent(accent.id) } label: {
            HStack(spacing: 6) {
                ZStack {
                    Circle().fill(swatch)
                    if selected { V4Icon("check", size: .xs).foregroundColor(.white) }
                }
                .frame(width: 24, height: 24)
                Text(verbatim: V4AccentName.localized(accent.id))
                    .font(theme.font(.sm, weight: .medium))
                    .foregroundColor(theme.colors.text)
                    .lineLimit(1)
                    .minimumScaleFactor(0.75)
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 8)
            .frame(height: 46)
            .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.surfaces.field))
            .overlay(
                RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous)
                    .strokeBorder(selected ? theme.accent.accent : .clear, lineWidth: 2)
            )
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.97))
        .accessibilityAddTraits(selected ? .isSelected : [])
        .accessibilityIdentifier("appearance-accent-\(accent.id)")
    }

    // MARK: 字号

    private var fontPreview: some View {
        VStack(spacing: 6) {
            bubble(RedCodeL10n.string("v4_appearance_preview_in"), outgoing: false)
            bubble(RedCodeL10n.string("v4_appearance_preview_out"), outgoing: true)
        }
        .padding(EdgeInsets(top: 18, leading: 10, bottom: 18, trailing: 10))
        .frame(maxWidth: .infinity, minHeight: 150)
        .background(V4ChatWallpaper(option: wallpaper ?? .classic))
        .clipped()
    }

    private func bubble(_ text: String, outgoing: Bool) -> some View {
        HStack {
            if outgoing { Spacer(minLength: 60) }
            HStack(alignment: .lastTextBaseline, spacing: 6) {
                Text(verbatim: text)
                    .font(theme.chatFont)
                    .foregroundColor(theme.colors.text)
                    .fixedSize(horizontal: false, vertical: true)
                Text(verbatim: outgoing ? "10:25" : "10:24")
                    .font(theme.font(.xs))
                    .foregroundColor(outgoing ? theme.accent.bubbleOutMeta : theme.colors.bubbleInMeta)
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 7)
            .background(
                RoundedRectangle(cornerRadius: V4Tokens.Radius.bubble, style: .continuous)
                    .fill(outgoing ? theme.accent.bubbleOut : theme.colors.bubbleIn)
            )
            if !outgoing { Spacer(minLength: 60) }
        }
    }

    private var fontSlider: some View {
        let count = V4FontScale.allCases.count
        return HStack(spacing: 12) {
            Text(verbatim: "A").font(.system(size: 12, weight: .medium)).foregroundColor(theme.colors.textSecondary)
            GeometryReader { proxy in
                let width = proxy.size.width
                let step = width / CGFloat(count - 1)
                let x = CGFloat(fontScale.sliderIndex) * step
                ZStack(alignment: .leading) {
                    Capsule().fill(theme.colors.badgeMuted).frame(height: 4)
                    Capsule().fill(theme.accent.accent).frame(width: x, height: 4)
                    ForEach(0..<count, id: \.self) { index in
                        Circle()
                            .fill(index <= fontScale.sliderIndex ? theme.accent.accent : theme.colors.badgeMuted)
                            .frame(width: 8, height: 8)
                            .offset(x: CGFloat(index) * step - 4)
                    }
                    Circle()
                        .fill(Color.white)
                        .frame(width: 26, height: 26)
                        .shadow(color: .black.opacity(0.25), radius: 3, y: 2)
                        .offset(x: x - 13)
                }
                .frame(height: 26)
                .frame(maxHeight: .infinity)
                .contentShape(Rectangle())
                .gesture(DragGesture(minimumDistance: 0).onChanged { value in
                    actions.selectFontScale(.fromSlider(Double(value.location.x / max(step, 1))))
                })
                // 字号滑杆的左右拖动归滑杆，不触发全屏右滑返回。
                .v4ClaimsHorizontalSwipe()
            }
            .frame(height: 30)
            Text(verbatim: "A").font(.system(size: 20, weight: .medium)).foregroundColor(theme.colors.textSecondary)
            Text(verbatim: "\(Int(fontScale.chatFontSize))")
                .font(theme.font(.md, weight: .bold))
                .foregroundColor(theme.accent.accent)
                .monospacedDigit()
                .frame(width: 24, alignment: .trailing)
        }
        .padding(EdgeInsets(top: 12, leading: 14, bottom: 12, trailing: 14))
        .accessibilityElement()
        .accessibilityLabel(Text(verbatim: RedCodeL10n.string("v4_appearance_font")))
        .accessibilityValue(Text(verbatim: RedCodeL10n.string(fontScale.titleKey)))
        .accessibilityAdjustableAction { direction in
            let index = fontScale.sliderIndex + (direction == .increment ? 1 : -1)
            actions.selectFontScale(.fromSlider(Double(index)))
        }
        .accessibilityIdentifier("appearance-font")
    }

    // MARK: 背景

    private func wallpaperButton(_ option: V4ChatWallpaperOption) -> some View {
        let selected = wallpaper == option
        return Button { actions.selectWallpaper(option) } label: {
            VStack(spacing: 6) {
                ZStack(alignment: .topLeading) {
                    V4ChatWallpaper(option: option)
                    GeometryReader { proxy in
                        let size = proxy.size
                        RoundedRectangle(cornerRadius: 6)
                            .fill(theme.colors.bubbleIn)
                            .frame(width: size.width * 0.52, height: size.height * 0.14)
                            .offset(x: size.width * 0.10, y: size.height * 0.28)
                        RoundedRectangle(cornerRadius: 6)
                            .fill(theme.accent.bubbleOut)
                            .frame(width: size.width * 0.46, height: size.height * 0.14)
                            .offset(x: size.width * 0.44, y: size.height * 0.56)
                    }
                }
                .aspectRatio(1.1, contentMode: .fit)
                .clipShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
                .overlay(
                    RoundedRectangle(cornerRadius: 12, style: .continuous)
                        .strokeBorder(selected ? theme.accent.accent : theme.colors.separator, lineWidth: selected ? 2.5 : 1)
                )
                Text(verbatim: RedCodeL10n.string(option.titleKey))
                    .font(theme.font(.sm, weight: selected ? .semibold : .regular))
                    .foregroundColor(selected ? theme.accent.accent : theme.colors.textSecondary)
                    .lineLimit(1)
            }
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.97))
        .accessibilityAddTraits(selected ? .isSelected : [])
        .accessibilityIdentifier("appearance-wallpaper-\(option.rawValue)")
    }
}

/// 主题缩略图（原型 `.st-mini`）：壁纸 + 顶栏条 + 收 / 发两个气泡，按指定明暗与主色取色。
struct V4ThemeMiniPreview: View {
    let isDark: Bool
    let accentID: String

    var body: some View {
        let theme = V4Theme(isDark: isDark, accentID: accentID)
        GeometryReader { proxy in
            let size = proxy.size
            ZStack(alignment: .topLeading) {
                V4ChatWallpaper().environment(\.v4Theme, theme)
                Rectangle().fill(theme.colors.bg).frame(height: size.height * 0.16)
                RoundedRectangle(cornerRadius: 6)
                    .fill(theme.colors.bubbleIn)
                    .frame(width: size.width * 0.55, height: size.height * 0.13)
                    .offset(x: size.width * 0.10, y: size.height * 0.34)
                RoundedRectangle(cornerRadius: 6)
                    .fill(theme.accent.bubbleOut)
                    .frame(width: size.width * 0.50, height: size.height * 0.13)
                    .offset(x: size.width * 0.40, y: size.height * 0.58)
            }
        }
    }
}

// MARK: - 数据与存储

/// 数据与存储（原型 `dataPage`）：缓存占用与清除、自动下载媒体（本机）、消息保留期限、清除本地聊天记录、网络诊断。
/// 019 FR-031：有存储分类统计（`storage`）时，用量改为分类占用（可分类清理），自动下载改为“网络 × 会话 × 媒体”矩阵。
struct V4DataStorageContent: View {
    struct Actions {
        var clearCache: () -> Void = {}
        var setAutoDownload: (Bool) -> Void = { _ in }
        var clearHistory: () -> Void = {}
        var networkDiagnostics: (() -> Void)?
        var clearCategory: (StorageCategory) -> Void = { _ in }
        var autoDownload = V4AutoDownloadSections.Actions()
    }

    /// 分类统计与自动下载矩阵（设备级）。
    struct Storage {
        var usage: StorageUsage
        var isComputing: Bool
        var clearing: StorageCategory?
        var policy: AutoDownloadPolicy
    }

    let cacheText: String
    let isClearing: Bool
    let autoDownload: Bool
    let message: String?
    var storage: Storage?
    let actions: Actions

    init(cacheText: String, isClearing: Bool, autoDownload: Bool, message: String?, storage: Storage? = nil, actions: Actions) {
        self.cacheText = cacheText
        self.isClearing = isClearing
        self.autoDownload = autoDownload
        self.message = message
        self.storage = storage
        self.actions = actions
    }

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            if let storage {
                V4StorageBreakdownSection(
                    usage: storage.usage,
                    isComputing: storage.isComputing,
                    clearing: storage.clearing,
                    onClear: actions.clearCategory
                )
                V4Section(footer: RedCodeL10n.string("v4_data_cache_footer")) {
                    V4SettingsRow(
                        isClearing ? RedCodeL10n.string("media_clearing") : RedCodeL10n.string("clear_cache"),
                        tone: isClearing ? .normal : .accent,
                        centered: true,
                        action: isClearing || storage.clearing != nil ? nil : actions.clearCache
                    )
                    .accessibilityIdentifier("data-clear-cache")
                }
                V4AutoDownloadSections(policy: storage.policy, actions: actions.autoDownload)
            } else {
                legacyUsage
                legacyAutoDownload
            }
            V4Section(RedCodeL10n.string("v4_data_history"), footer: message) {
                V4SettingsRow(
                    RedCodeL10n.string("message_retention"),
                    subtitle: RedCodeL10n.string("message_retention_unconfigured")
                )
                V4SettingsRow(
                    RedCodeL10n.string("clear_local_chat_history"),
                    tone: .danger,
                    separator: true,
                    action: actions.clearHistory
                )
                .accessibilityIdentifier("data-clear-history")
            }
            if let diagnostics = actions.networkDiagnostics {
                V4Section(RedCodeL10n.string("v4_data_network")) {
                    V4SettingsRow(
                        RedCodeL10n.string("network_diagnostics"),
                        subtitle: RedCodeL10n.string("network_diagnostics_description"),
                        leading: .tinted("wifi", .teal),
                        trailing: .chevron,
                        action: diagnostics
                    )
                    .accessibilityIdentifier("settings-network-diagnostics")
                }
            }
        }
    }

    /// 旧版用量（无分类统计）：总缓存 + 清除缓存。
    private var legacyUsage: some View {
        V4Section(RedCodeL10n.string("v4_data_usage"), footer: RedCodeL10n.string("v4_data_cache_footer")) {
            VStack(alignment: .leading, spacing: 4) {
                Text(verbatim: cacheText)
                    .font(theme.font(28, weight: .bold))
                    .foregroundColor(theme.colors.text)
                Text(verbatim: RedCodeL10n.string("v4_data_cache_label"))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(EdgeInsets(top: 14, leading: 14, bottom: 10, trailing: 14))
            V4SettingsRow(
                isClearing ? RedCodeL10n.string("media_clearing") : RedCodeL10n.string("clear_cache"),
                tone: isClearing ? .normal : .accent,
                centered: true,
                separator: true,
                action: isClearing ? nil : actions.clearCache
            )
            .accessibilityIdentifier("data-clear-cache")
        }
    }

    /// 旧版自动下载总开关。
    private var legacyAutoDownload: some View {
        V4Section(RedCodeL10n.string("v4_data_auto_download")) {
            V4SettingsRow(
                RedCodeL10n.string("auto_download_media"),
                subtitle: RedCodeL10n.string("auto_download_media_description"),
                leading: .tinted("image", .green),
                trailing: .toggle(Binding(get: { autoDownload }, set: { actions.setAutoDownload($0) }))
            )
            .accessibilityIdentifier("data-auto-download")
        }
    }
}

// MARK: - 聊天分组列表

/// 聊天分组（原型 `folders`）：说明头、内置分组（固定在前、不可编辑）、自定义分组（名称 + 条件说明 + 拖动把手）、
/// 新建（到上限时禁用并提示）。排序：顶栏“排序”进入后可拖动（`isReordering`），离屏渲染时为静态列表。
struct V4FoldersContent: View {
    struct Actions {
        var open: (ChatFolder) -> Void = { _ in }
        var create: () -> Void = {}
        var move: (IndexSet, Int) -> Void = { _, _ in }
    }

    let folders: [ChatFolder]
    let maxFolders: Int
    let isReordering: Bool
    let actions: Actions

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    private var canCreate: Bool { V4ChatFolderRules.canCreate(existing: folders.count, max: maxFolders) }

    var body: some View {
        VStack(spacing: 0) {
            V4SettingsHero(icon: "folder", text: RedCodeL10n.string("v4_folders_hero"))
            V4Section(RedCodeL10n.string("v4_folders_builtin")) {
                ForEach(Array(V4ChatFolderFilter.builtIn.enumerated()), id: \.element.id) { index, filter in
                    HStack(spacing: 12) {
                        V4Icon("folder", size: .sm)
                            .foregroundColor(.white)
                            .frame(width: 30, height: 30)
                            .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(V4IconTint.gray.color))
                        Text(verbatim: filter.title)
                            .font(theme.font(.md))
                            .foregroundColor(theme.colors.text)
                            .frame(maxWidth: .infinity, alignment: .leading)
                        Text(verbatim: RedCodeL10n.string("v4_folders_default_tag"))
                            .font(theme.font(.xs))
                            .foregroundColor(theme.colors.textTertiary)
                            .padding(.horizontal, 8)
                            .padding(.vertical, 2)
                            .background(Capsule().fill(theme.surfaces.field))
                    }
                    .padding(.horizontal, 14)
                    .frame(minHeight: 46)
                    .overlay(alignment: .top) {
                        if index > 0 { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 56) }
                    }
                }
            }
            V4Section(
                RedCodeL10n.format("v4_folders_mine", folders.count, maxFolders),
                footer: canCreate
                    ? RedCodeL10n.string("v4_folders_sort_footer")
                    : RedCodeL10n.format("v4_folder_limit_reached", maxFolders)
            ) {
                customList
                V4SettingsRow(
                    RedCodeL10n.string("v4_folders_new"),
                    leading: .icon("plus"),
                    tone: canCreate ? .accent : .normal,
                    separator: !folders.isEmpty,
                    action: canCreate ? actions.create : nil
                )
                .opacity(canCreate ? 1 : 0.45)
                .accessibilityIdentifier("folders-new")
            }
        }
    }

    @ViewBuilder
    private var customList: some View {
        #if os(iOS)
        if isReordering && !staticRendering && !folders.isEmpty {
            List {
                ForEach(folders) { folder in
                    folderRow(folder, separator: false)
                        .listRowInsets(EdgeInsets())
                        .listRowBackground(theme.surfaces.section)
                }
                .onMove(perform: actions.move)
            }
            .listStyle(.plain)
            .redcodeScrollContentBackgroundHidden()
            .environment(\.editMode, .constant(.active))
            .frame(height: CGFloat(folders.count) * max(58, theme.fontScale.scaled(58)))
        } else {
            staticRows
        }
        #else
        staticRows
        #endif
    }

    private var staticRows: some View {
        ForEach(Array(folders.enumerated()), id: \.element.id) { index, folder in
            Button { actions.open(folder) } label: {
                folderRow(folder, separator: index > 0)
            }
            .buttonStyle(V4RowPressStyle())
            .accessibilityIdentifier("folder-\(folder.id)")
        }
    }

    private func folderRow(_ folder: ChatFolder, separator: Bool) -> some View {
        HStack(spacing: 12) {
            Group {
                if let emoji = folder.emoji {
                    Text(verbatim: emoji).font(.system(size: 18))
                } else {
                    V4Icon("folder", size: .sm).foregroundColor(.white)
                }
            }
            .frame(width: 30, height: 30)
            .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(V4IconTint.indigo.color))
            VStack(alignment: .leading, spacing: 1) {
                Text(verbatim: folder.name)
                    .font(theme.font(.md))
                    .foregroundColor(theme.colors.text)
                    .lineLimit(1)
                Text(verbatim: V4ChatFolderRules.summary(of: ChatFolderDraft(folder: folder)))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            if !isReordering {
                V4Icon("grip", size: .sm).foregroundColor(theme.colors.textTertiary)
            }
        }
        .padding(.horizontal, 14)
        .frame(minHeight: 58)
        .contentShape(Rectangle())
        .overlay(alignment: .top) {
            if separator { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 56) }
        }
    }
}

// MARK: - 分组编辑

/// 新建 / 编辑分组（原型 `folderForm`）：名称（1～24）与图标、包含的聊天类型、指定会话、排除条件与排除会话、删除。
struct V4FolderEditorContent: View {
    struct ChatItem: Identifiable, Equatable {
        let id: String
        let title: String
        let isGroup: Bool
    }

    struct Actions {
        var toggleType: (ChatFolder.IncludeTypes) -> Void = { _ in }
        var toggleExclude: (ChatFolder.ExcludeFlags) -> Void = { _ in }
        var pickIncluded: () -> Void = {}
        var pickExcluded: () -> Void = {}
        var removeIncluded: (String) -> Void = { _ in }
        var removeExcluded: (String) -> Void = { _ in }
        var delete: (() -> Void)?
    }

    @Binding var name: String
    @Binding var emoji: String
    let draft: ChatFolderDraft
    /// 会话 id → 显示用条目（列表里已没有的会话不显示）。
    let chats: [String: ChatItem]
    let error: String?
    let actions: Actions

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 12)
            V4FormField(
                label: RedCodeL10n.string("v4_folder_name"),
                placeholder: RedCodeL10n.string("v4_folder_name_placeholder"),
                text: $name,
                suffix: "\(V4ChatFolderRules.length(V4ChatFolderRules.trimmedName(name)))/\(V4ChatFolderRules.nameMaxLength)",
                error: error,
                identifier: "folder-name"
            )
            Color.clear.frame(height: 12)
            V4FormField(
                label: RedCodeL10n.string("v4_folder_icon"),
                placeholder: RedCodeL10n.string("v4_folder_icon_placeholder"),
                text: $emoji,
                identifier: "folder-emoji"
            )
            Color.clear.frame(height: 6)
            V4Section(
                RedCodeL10n.string("v4_folder_types"),
                footer: V4ChatFolderRules.hasNoInclusion(draft) ? RedCodeL10n.string("v4_folder_no_inclusion") : nil
            ) {
                ForEach(Array(V4ChatFolderRules.includeOptions.enumerated()), id: \.offset) { index, option in
                    V4SettingsRow(
                        RedCodeL10n.string(option.key),
                        leading: .tinted(option.icon, .blue),
                        trailing: .check(draft.includeTypes.contains(option.0)),
                        separator: index > 0
                    ) { actions.toggleType(option.0) }
                    .accessibilityIdentifier("folder-type-\(option.0.rawValue)")
                }
            }
            chatSection(
                title: RedCodeL10n.string("v4_folder_included_chats"),
                footer: RedCodeL10n.string("v4_folder_included_footer"),
                ids: draft.includeRoomIDs,
                addTitle: RedCodeL10n.string("v4_folder_add_chats"),
                add: actions.pickIncluded,
                remove: actions.removeIncluded,
                identifier: "folder-include"
            )
            V4Section(RedCodeL10n.string("v4_folder_exclude")) {
                ForEach(Array(V4ChatFolderRules.excludeOptions.enumerated()), id: \.offset) { index, option in
                    V4SettingsRow(
                        RedCodeL10n.string(option.key),
                        trailing: .check(draft.excludeFlags.contains(option.0)),
                        separator: index > 0
                    ) { actions.toggleExclude(option.0) }
                    .accessibilityIdentifier("folder-exclude-\(option.0.rawValue)")
                }
            }
            chatSection(
                title: RedCodeL10n.string("v4_folder_excluded_chats"),
                footer: nil,
                ids: draft.excludeRoomIDs,
                addTitle: RedCodeL10n.string("v4_folder_add_excluded"),
                add: actions.pickExcluded,
                remove: actions.removeExcluded,
                identifier: "folder-exclude-chats"
            )
            if let delete = actions.delete {
                V4Section {
                    V4SettingsRow(RedCodeL10n.string("v4_folder_delete"), tone: .danger, centered: true, action: delete)
                        .accessibilityIdentifier("folder-delete")
                }
            }
        }
    }

    private func chatSection(
        title: String,
        footer: String?,
        ids: [String],
        addTitle: String,
        add: @escaping () -> Void,
        remove: @escaping (String) -> Void,
        identifier: String
    ) -> some View {
        let items = ids.compactMap { chats[$0] }
        return V4Section(title, footer: footer) {
            ForEach(Array(items.enumerated()), id: \.element.id) { index, item in
                HStack(spacing: 12) {
                    V4Avatar(name: item.title, colorIndex: V4Avatar.colorIndex(for: item.id), size: 36)
                    Text(verbatim: item.title)
                        .font(theme.font(.md))
                        .foregroundColor(theme.colors.text)
                        .lineLimit(1)
                        .frame(maxWidth: .infinity, alignment: .leading)
                    Button { remove(item.id) } label: {
                        V4Icon("minus_circle", size: .md).foregroundColor(theme.colors.danger)
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(Text(verbatim: RedCodeL10n.string("delete")))
                    .accessibilityIdentifier("\(identifier)-remove-\(item.id)")
                }
                .padding(.horizontal, 14)
                .frame(minHeight: 52)
                .overlay(alignment: .top) {
                    if index > 0 { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 62) }
                }
            }
            V4SettingsRow(addTitle, leading: .icon("plus"), tone: .accent, separator: !items.isEmpty, action: add)
                .accessibilityIdentifier("\(identifier)-add")
        }
    }
}

// MARK: - 选择会话

/// 分组的“指定会话 / 排除会话”选择页：全部会话（备注优先的显示名）多选。
struct V4FolderChatPickerContent: View {
    let chats: [V4FolderEditorContent.ChatItem]
    let selected: Set<String>
    let onToggle: (String) -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            if chats.isEmpty {
                V4EmptyState(icon: "chats", title: RedCodeL10n.string("v4_folder_picker_empty")).padding(.top, 40)
            } else {
                V4Section(footer: RedCodeL10n.format("v4_folder_picker_selected", selected.count)) {
                    ForEach(Array(chats.enumerated()), id: \.element.id) { index, item in
                        Button { onToggle(item.id) } label: {
                            HStack(spacing: 12) {
                                V4Avatar(name: item.title, colorIndex: V4Avatar.colorIndex(for: item.id), size: 36)
                                VStack(alignment: .leading, spacing: 1) {
                                    Text(verbatim: item.title)
                                        .font(theme.font(.md))
                                        .foregroundColor(theme.colors.text)
                                        .lineLimit(1)
                                    Text(verbatim: RedCodeL10n.string(item.isGroup ? "v4_folder_type_groups" : "v4_folder_type_private"))
                                        .font(theme.font(.sm))
                                        .foregroundColor(theme.colors.textSecondary)
                                }
                                .frame(maxWidth: .infinity, alignment: .leading)
                                V4Check(isOn: selected.contains(item.id))
                            }
                            .padding(.horizontal, 14)
                            .frame(minHeight: 54)
                            .contentShape(Rectangle())
                            .overlay(alignment: .top) {
                                if index > 0 { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 62) }
                            }
                        }
                        .buttonStyle(V4RowPressStyle())
                        .accessibilityIdentifier("folder-picker-\(item.id)")
                    }
                }
            }
        }
    }
}

// MARK: - 语言

/// 界面语言（正常版，原型 `language`）：第一项「跟随系统」（文案随界面语言翻译），其后全部可选语言，单选、立即生效。
/// 语言选项一律显示该语言自己的写法（`nativeName`），不随当前界面语言翻译；当前项打勾。
struct V4LanguageContent: View {
    let languages: [AppLanguage]
    /// 当前选择；nil 表示「跟随系统」。
    let selected: AppLanguage?
    /// nil 表示选择「跟随系统」。
    let onSelect: (AppLanguage?) -> Void

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            V4Section(RedCodeL10n.string("v4_language_interface"), footer: RedCodeL10n.string("v4_language_footer")) {
                V4SettingsRow(
                    RedCodeL10n.string("language_follow_system"),
                    trailing: .check(selected == nil),
                    separator: false
                ) { onSelect(nil) }
                .accessibilityAddTraits(selected == nil ? .isSelected : [])
                .accessibilityIdentifier("settings-language-system")
                ForEach(languages, id: \.self) { language in
                    V4SettingsRow(
                        language.nativeName,
                        trailing: .check(language == selected),
                        separator: true
                    ) { onSelect(language) }
                    .accessibilityAddTraits(language == selected ? .isSelected : [])
                    .accessibilityIdentifier("settings-language-\(language.languageTag)")
                }
            }
        }
    }
}
