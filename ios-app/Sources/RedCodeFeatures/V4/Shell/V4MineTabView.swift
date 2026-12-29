import SwiftUI
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

// MARK: - 自己的头像

/// 当前登录用户的头像图片：底栏“我的”图标与“我的”页头像共用一份。
/// 与 v3 相同，只通过签名地址下载并按 object key 缓存；没有头像或加载失败时用首字母头像。
@MainActor
public final class V4SelfAvatarModel: ObservableObject {
    @Published public private(set) var image: Image?
    private var loadedKey: String?

    public init() {}

    /// 头像变化的判定键（换头像后 object key / URL 会变）。
    public static func loadKey(for user: AuthUser?) -> String {
        guard let user else { return "" }
        return [user.id, user.avatarObjectKey ?? "", user.avatarURL ?? ""].joined(separator: "|")
    }

    public func load(user: AuthUser?, media: MineMediaContext?) async {
        let key = Self.loadKey(for: user)
        guard key != loadedKey else { return }
        loadedKey = key
        guard let user, let media,
              let target = AvatarImageLoader.target(
                  isGroup: false, roomID: "", userID: user.id, objectKey: user.avatarObjectKey, avatarURL: user.avatarURL
              ),
              let versionKey = AvatarImageLoader.versionKey(objectKey: user.avatarObjectKey, avatarURL: user.avatarURL),
              let token = media.token() else {
            image = nil
            return
        }
        let fileURL = await AvatarImageLoader(mediaAPI: media.mediaAPI, cache: media.avatarCache)
            .resolve(target: target, versionKey: versionKey, token: token)
        // 加载期间又换了账号或头像：丢弃这次结果。
        guard loadedKey == key else { return }
        image = fileURL.flatMap(Self.image(from:))
        if image == nil {
            // 失败不记键，下次（重新进入前台、资料刷新）还能再试。
            loadedKey = nil
        }
    }

    /// 指定尺寸的头像：有图片用图片，否则首字母 + 按用户 id 稳定取色。
    public func avatar(for user: AuthUser?, size: CGFloat) -> V4Avatar {
        Self.avatar(image: image, name: user?.displayName ?? "", userID: user?.id ?? "", size: size)
    }

    public static func avatar(image: Image?, name: String, userID: String, size: CGFloat) -> V4Avatar {
        if let image {
            return V4Avatar(.image(image), size: size)
        }
        return V4Avatar(name: name, colorIndex: V4Avatar.colorIndex(for: userID.isEmpty ? name : userID), size: size)
    }

    private static func image(from url: URL) -> Image? {
        #if canImport(UIKit)
        return UIImage(contentsOfFile: url.path).map { Image(uiImage: $0) }
        #elseif canImport(AppKit)
        return NSImage(contentsOf: url).map { Image(nsImage: $0) }
        #else
        return nil
        #endif
    }
}

// MARK: - “我的”页内容

/// “我的”页的静态内容（原型 `profileView`）：顶栏（左：我的二维码，右：编辑）、头像 + 昵称 + 账号、入口分组。
/// 只放 v3 已有的入口（见 `V4MineEntry`）；不含导航，点击交给 `onSelect`，快照测试直接渲染本视图。
public struct V4MinePage: View {
    let name: String
    let username: String
    let avatar: V4Avatar
    /// 当前可用的入口（收藏夹、我的二维码由其它模块提供，缺失时隐藏）。
    let entries: Set<V4MineEntry>
    /// 手机号（账号即手机号时由 `V4MineInfo.phone` 推出）；nil 时不显示手机号行。
    let phone: String?
    let onSelect: (V4MineEntry) -> Void
    /// 点手机号 / 用户名行复制；nil 时信息行不可点。
    let onCopy: ((String) -> Void)?

    @Environment(\.v4Theme) private var theme

    public init(
        name: String,
        username: String,
        avatar: V4Avatar,
        entries: Set<V4MineEntry> = Set(V4MineEntry.allCases),
        phone: String? = nil,
        onCopy: ((String) -> Void)? = nil,
        onSelect: @escaping (V4MineEntry) -> Void
    ) {
        self.name = name
        self.username = username
        self.avatar = avatar
        self.entries = entries
        self.phone = phone
        self.onCopy = onCopy
        self.onSelect = onSelect
    }

    public var body: some View {
        VStack(spacing: 0) {
            hero
            quickActions
            infoSection
            ForEach(0..<V4MineEntry.sectionCount, id: \.self) { index in
                let rows = V4MineEntry.rows(inSection: index).filter(entries.contains)
                if !rows.isEmpty {
                    V4Section {
                        ForEach(Array(rows.enumerated()), id: \.element) { position, entry in
                            V4SettingsRow(
                                entry.title,
                                leading: .tinted(entry.iconName, entry.tint),
                                trailing: .chevron,
                                separator: position > 0
                            ) {
                                onSelect(entry)
                            }
                            .accessibilityIdentifier(entry.accessibilityID)
                        }
                    }
                }
            }
        }
        .frame(maxWidth: .infinity)
    }

    /// 顶栏：与页面内容分开，根页把它固定在滚动区上方。
    public static func topBar(entries: Set<V4MineEntry>, onSelect: @escaping (V4MineEntry) -> Void) -> some View {
        V4TopBar(style: .grouped, leading: {
            if entries.contains(.myQRCode) {
                V4BarButton(.icon(V4MineEntry.myQRCode.iconName), accessibilityLabel: RedCodeL10n.string("show_my_qr_code")) {
                    onSelect(.myQRCode)
                }
                .accessibilityIdentifier(V4MineEntry.myQRCode.accessibilityID)
            }
        }, center: {
            EmptyView()
        }, trailing: {
            V4BarButton(.text(RedCodeL10n.string("v4_profile_edit"))) {
                onSelect(.profile)
            }
            .accessibilityIdentifier("mine-profile-edit")
        })
    }

    /// 账号信息（原型 `.cell.plain`：值在上、标签在下）：手机号、用户名（链接色 + 二维码按钮）。点行复制。
    @ViewBuilder
    private var infoSection: some View {
        if phone != nil || !username.isEmpty {
            V4Section {
                if let phone {
                    infoRow(value: phone, label: RedCodeL10n.string("v4_mine_phone"), copy: phone, separator: false, link: false)
                        .accessibilityIdentifier("mine-info-phone")
                }
                if !username.isEmpty {
                    infoRow(
                        value: "@\(username)",
                        label: RedCodeL10n.string("v4_mine_username"),
                        copy: username,
                        separator: phone != nil,
                        link: true
                    )
                    .accessibilityIdentifier("mine-info-username")
                }
            }
        }
    }

    private func infoRow(value: String, label: String, copy: String, separator: Bool, link: Bool) -> some View {
        Button { onCopy?(copy) } label: {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 1) {
                    Text(verbatim: value)
                        .font(theme.font(.md))
                        .foregroundColor(link ? theme.accent.link : theme.colors.text)
                        .lineLimit(1)
                    Text(verbatim: label)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                }
                .frame(maxWidth: .infinity, alignment: .leading)
                if link, entries.contains(.myQRCode) {
                    Button { onSelect(.myQRCode) } label: {
                        V4Icon("qr", size: .sm).foregroundColor(theme.accent.accent)
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(Text(verbatim: RedCodeL10n.string("show_my_qr_code")))
                }
            }
            .padding(.horizontal, 14)
            .padding(.vertical, 9)
            .contentShape(Rectangle())
            .overlay(alignment: .top) {
                if separator { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 14) }
            }
        }
        .buttonStyle(V4RowPressStyle())
        .disabled(onCopy == nil)
    }

    /// 快捷操作（原型 `.quick-actions`）：等宽圆角块，58 高、主色图标 + --fs-xs 文字。
    /// 原型四项里 v3 有对应功能的是“编辑资料”（头像也在资料页里改）与“二维码”；“复制链接”v3 没有，不放。
    private var quickActions: some View {
        let actions = V4MineEntry.quickActions.filter(entries.contains)
        return HStack(spacing: 8) {
            ForEach(actions) { entry in
                Button {
                    onSelect(entry)
                } label: {
                    VStack(spacing: 2) {
                        V4Icon(entry.iconName, size: .md)
                        Text(verbatim: entry.title)
                            .font(theme.font(.xs))
                            .lineLimit(1)
                    }
                    .foregroundColor(theme.accent.accent)
                    .frame(maxWidth: .infinity)
                    .frame(height: 58)
                    .background(
                        RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.surfaces.section)
                    )
                    .contentShape(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous))
                }
                .buttonStyle(V4PressScaleStyle(scale: 0.97))
                .accessibilityIdentifier("mine-quick-\(entry.rawValue)")
            }
        }
        .padding(EdgeInsets(top: 0, leading: 16, bottom: 16, trailing: 16))
    }

    /// 头像 96 + 昵称（--fs-xxl 600）+ 账号（次要色）；整块可点，进入个人资料。
    private var hero: some View {
        Button {
            onSelect(.profile)
        } label: {
            VStack(spacing: 4) {
                avatar
                Text(verbatim: name)
                    .font(theme.font(.xxl, weight: .semibold))
                    .foregroundColor(theme.colors.text)
                    .lineLimit(1)
                    .padding(.top, 8)
                if !username.isEmpty {
                    Text(verbatim: "@\(username)")
                        .font(theme.font(.md))
                        .foregroundColor(theme.colors.textSecondary)
                        .lineLimit(1)
                }
            }
            .frame(maxWidth: .infinity)
            .padding(EdgeInsets(top: 8, leading: 16, bottom: 18, trailing: 16))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier(V4MineEntry.profile.accessibilityID)
    }
}

// MARK: - “我的”Tab 根页

/// “我的”Tab 根页：`V4MinePage` + 各入口对应的现有 v3 页面（个人资料、我的二维码、收藏、账号与安全、协议、隐私）。
/// v3 首页里的“设置”行已成为独立的“设置”Tab（`V4SettingsTabView`）。
public struct V4MineTabView: View {
    private let environment: MineEnvironment
    @ObservedObject private var authController: AuthController
    @ObservedObject private var selfAvatar: V4SelfAvatarModel
    @StateObject private var settingsController: SettingsController
    @State private var route: V4MineEntry?
    @State private var toast: String?

    public init(environment: MineEnvironment, selfAvatar: V4SelfAvatarModel) {
        self.environment = environment
        _authController = ObservedObject(wrappedValue: environment.authController)
        _selfAvatar = ObservedObject(wrappedValue: selfAvatar)
        _settingsController = StateObject(wrappedValue: environment.makeSettingsController())
    }

    private var user: AuthUser? { authController.session?.user }

    private var entries: Set<V4MineEntry> {
        var entries = Set(V4MineEntry.allCases)
        if environment.favoritesDestination == nil { entries.remove(.favorites) }
        if environment.myQRDestination == nil { entries.remove(.myQRCode) }
        return entries
    }

    public var body: some View {
        V4TabRootPage(style: .grouped) {
            V4MinePage.topBar(entries: entries) { route = $0 }
        } content: {
            ScrollView {
                V4MinePage(
                    name: user?.displayName ?? RedCodeL10n.string("mine_default_name"),
                    username: user?.username ?? "",
                    avatar: selfAvatar.avatar(for: user, size: 96),
                    entries: entries,
                    phone: V4MineInfo.phone(for: user),
                    onCopy: { text in
                        V4MineClipboard.copy(text)
                        toast = RedCodeL10n.string("chat_copied")
                    },
                    onSelect: { route = $0 }
                )
            }
        }
        .v4Toast($toast)
        .redcodeNavigationDestination(item: $route) { entry in
            destination(for: entry)
        }
        .accessibilityIdentifier("mine-screen")
    }

    @ViewBuilder
    private func destination(for entry: V4MineEntry) -> some View {
        switch entry {
        case .profile:
            ProfileView(controller: environment.makeProfileController(), media: environment.media)
        case .myQRCode:
            if let destination = environment.myQRDestination {
                destination()
            }
        case .favorites:
            if let destination = environment.favoritesDestination {
                destination()
            }
        case .accountSecurity:
            V4AccountSecurityPage(environment: environment, settingsController: settingsController)
        case .userAgreement:
            V4SettingsDocumentPage(controller: settingsController, kind: .userAgreement)
        case .privacyPolicy:
            V4SettingsDocumentPage(controller: settingsController, kind: .privacyPolicy)
        }
    }
}

// MARK: - 账号信息

/// “我的”页的账号信息：项目的账号即手机号（纯数字 6～15 位），显示为 `+<数字>`；服务端另给 `phone` 时优先用它。
public enum V4MineInfo {
    public static func phone(for user: AuthUser?) -> String? {
        guard let user else { return nil }
        if let phone = user.phone?.trimmingCharacters(in: .whitespacesAndNewlines), !phone.isEmpty {
            return phone.hasPrefix("+") ? phone : "+\(phone)"
        }
        let account = user.username.trimmingCharacters(in: .whitespacesAndNewlines)
        guard (6...15).contains(account.count), account.allSatisfy({ $0.isASCII && $0.isNumber }) else { return nil }
        return "+\(account)"
    }
}
