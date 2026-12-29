import SwiftUI
import RedCodeNetworking
#if canImport(UIKit)
import UIKit
#endif

// v4 启动页、更新提示、权限引导（原型 `pages/settings.js` 的 bootView / updateView / permView）。

// MARK: - 启动

/// 冷启动过渡（原型 `boot`）：Logo 呼吸、应用名、转圈 + “正在恢复会话”、底部端到端加密说明。
/// 恢复会话只读本机钥匙串，没有网络错误态（原型 `boot/error` 不适用）。
public struct V4BootView: View {
    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    public init() {}

    public var body: some View {
        ZStack {
            theme.colors.bg.ignoresSafeArea()
            VStack(spacing: 0) {
                // 改用 TimelineView 驱动呼吸缩放，避免 iOS 15 冷启动首帧未定布局时 repeatForever 捕获错误几何信息。
                Group {
                    if staticRendering {
                        BrandLogo(size: 120)
                    } else {
                        TimelineView(.animation) { context in
                            let t = context.date.timeIntervalSinceReferenceDate
                            let wave = (1 - cos(2 * .pi * t / 1.6)) * 0.5
                            BrandLogo(size: 120)
                                .scaleEffect(1 + 0.05 * wave)
                        }
                    }
                }
                Text(verbatim: "Chatly")
                    .font(.system(size: theme.fontScale.scaled(26), weight: .bold))
                    .foregroundColor(theme.colors.text)
                    .padding(.top, 22)
                HStack(spacing: 10) {
                    V4Spinner(size: 18)
                    Text(verbatim: RedCodeL10n.string("mine_restoring_session"))
                        .font(theme.font(.md))
                        .foregroundColor(theme.colors.textSecondary)
                }
                .padding(.top, 28)
            }
            .padding(.horizontal, 32)
            .padding(.bottom, 60)
        }
        .overlay(alignment: .bottom) {
            HStack(spacing: 6) {
                V4Icon("lock", size: .xs)
                Text(verbatim: RedCodeL10n.string("v4_boot_e2ee_footer"))
            }
            .font(theme.font(.xs))
            .foregroundColor(theme.colors.textTertiary)
            .padding(.bottom, 30)
        }
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("boot-screen")
    }
}

// MARK: - 更新

/// 可选更新弹窗（原型 `update/optional`）：主色图标、“发现新版本 x”、说明、更新内容列表、稍后 / 更新。
struct V4OptionalUpdateDialog: View {
    let info: AppVersionInfo
    let hasLink: Bool
    /// App Store 包且没有商店链接：提示去 App Store 更新（不提供外部下载）。
    var showsAppStoreHint: Bool = false
    let onLater: () -> Void
    let onUpdate: () -> Void
    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4AlertPanel(
            title: RedCodeL10n.format("new_version_found", info.version),
            message: showsAppStoreHint
                ? RedCodeL10n.string("optional_update_description") + "\n" + RedCodeL10n.string("update_app_store_hint")
                : RedCodeL10n.string("optional_update_description"),
            width: 310,
            actions: [
                V4AlertAction(title: RedCodeL10n.string("update_action_later"), identifier: "update-banner-later", action: onLater),
                V4AlertAction(
                    title: RedCodeL10n.string(hasLink ? "update_action_update" : "check_again"),
                    role: .primary,
                    identifier: "update-banner-action",
                    action: onUpdate
                ),
            ],
            headerIcon: "sparkle"
        ) {
            let lines = V4UpdateCopy.noteLines(info.releaseNotes)
            if !lines.isEmpty {
                V4BulletList(lines: lines)
                    .padding(.bottom, 16)
            }
        }
        .accessibilityIdentifier("update-banner")
    }
}

/// 强制更新阻断页（原型 `update`）：底层应用模糊 + 遮罩，底部玻璃卡片；不可关闭，只能去更新或重新检查。
/// iOS 不能应用内下载安装，按钮跳转 App Store / 分发链接（沿用 `AppUpdateLinkResolver`）。
struct V4ForcedUpdateCard: View {
    let info: AppVersionInfo?
    let currentVersion: String
    let hasLink: Bool
    /// App Store 包且没有商店链接：提示去 App Store 更新，替代“链接暂不可用”。
    var showsAppStoreHint: Bool = false
    let onUpdate: () -> Void
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            V4UpdateIcon(icon: "data", size: 68)
            Text(verbatim: RedCodeL10n.string("update_forced_title"))
                .font(theme.font(.xl, weight: .bold))
                .foregroundColor(theme.colors.text)
                .padding(.top, 14)
                .padding(.bottom, 6)
            Text(verbatim: V4UpdateCopy.forcedBody(currentVersion: currentVersion, target: info))
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.textSecondary)
                .lineSpacing(4)
                .multilineTextAlignment(.center)
                .fixedSize(horizontal: false, vertical: true)
            let lines = V4UpdateCopy.noteLines(info?.releaseNotes)
            if !lines.isEmpty {
                VStack(alignment: .leading, spacing: 4) {
                    Text(verbatim: RedCodeL10n.string("update_release_notes"))
                        .font(theme.font(.xs))
                        .foregroundColor(theme.colors.textSecondary)
                    V4BulletList(lines: lines)
                }
                .padding(.horizontal, 12)
                .padding(.vertical, 10)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.colors.text.opacity(0.05)))
                .padding(.top, 12)
            }
            VStack(spacing: 12) {
                if !hasLink {
                    V4AuthBanner(icon: "alert", message: RedCodeL10n.string(showsAppStoreHint ? "update_app_store_hint" : "mine_update_link_unavailable"), identifier: "update-link-unavailable")
                        .padding(.bottom, -14)
                }
                V4WideButton(
                    title: RedCodeL10n.string(hasLink ? "update_action_update" : "check_again"),
                    icon: hasLink ? nil : "refresh",
                    identifier: "update-forced-action",
                    action: onUpdate
                )
            }
            .padding(.top, 14)
            HStack(spacing: 4) {
                V4Icon("lock", size: .xs)
                Text(verbatim: RedCodeL10n.string("forced_update_note"))
            }
            .font(theme.font(.xs))
            .foregroundColor(theme.colors.textTertiary)
            .padding(.top, 12)
        }
        .padding(EdgeInsets(top: 26, leading: 20, bottom: 18, trailing: 20))
        .frame(maxWidth: .infinity)
        .background(V4GlassBackground(RoundedRectangle(cornerRadius: 28, style: .continuous), style: V4GlassStyle(fillStrength: 1.12)))
        .padding(.horizontal, 10)
        .padding(.bottom, 28)
        .accessibilityElement(children: .contain)
        .accessibilityAddTraits(.isModal)
        .accessibilityIdentifier("update-forced-overlay")
    }
}

/// 更新图标（原型 `.st-upd-ic`）：主色圆角方块 + 白色图标。
struct V4UpdateIcon: View {
    let icon: String
    let size: CGFloat
    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4Icon(icon, points: 30)
            .foregroundColor(.white)
            .frame(width: size, height: size)
            .background(RoundedRectangle(cornerRadius: size * 0.32, style: .continuous).fill(theme.accent.accent))
            .shadow(color: theme.accent.accentSoft, radius: 11, x: 0, y: 8)
            .accessibilityHidden(true)
    }
}

/// 项目符号列表。
struct V4BulletList: View {
    let lines: [String]
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            ForEach(Array(lines.enumerated()), id: \.offset) { _, line in
                HStack(alignment: .firstTextBaseline, spacing: 8) {
                    Text(verbatim: "•")
                    Text(verbatim: line).fixedSize(horizontal: false, vertical: true)
                }
            }
        }
        .font(theme.font(.sm))
        .foregroundColor(theme.colors.text)
        .frame(maxWidth: .infinity, alignment: .leading)
    }
}

// MARK: - 权限引导

/// 权限引导页内容（原型 `perm/notify[/blocked]`）：插画、标题、说明、三步说明、主按钮 + 稍后。
struct V4PermissionGuideContent: View {
    let guide: V4PermissionGuide
    let onPrimary: () -> Void
    let onLater: () -> Void
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            V4PermissionArt(kind: guide.kind)
            Text(verbatim: RedCodeL10n.string(guide.titleKey))
                .font(theme.font(.xl, weight: .bold))
                .foregroundColor(theme.colors.text)
                .multilineTextAlignment(.center)
                .padding(.top, 26)
                .padding(.bottom, 8)
                .accessibilityIdentifier("permission-guide-title")
            Text(verbatim: RedCodeL10n.string(guide.bodyKey))
                .font(theme.font(.md))
                .foregroundColor(theme.colors.textSecondary)
                .lineSpacing(4)
                .multilineTextAlignment(.center)
                .fixedSize(horizontal: false, vertical: true)
                .padding(.bottom, 18)
            VStack(alignment: .leading, spacing: 10) {
                ForEach(Array(guide.stepKeys.enumerated()), id: \.offset) { index, key in
                    V4NumberedStep(index: index + 1, title: RedCodeL10n.string(key), compact: true)
                }
            }
            .padding(14)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(
                RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous)
                    .fill(theme.isDark ? Color(.sRGB, red: 0x2B / 255, green: 0x2B / 255, blue: 0x2B / 255, opacity: 1) : theme.colors.bgSecondary)
            )
            VStack(spacing: 10) {
                V4WideButton(title: RedCodeL10n.string(guide.actionKey), identifier: "permission-guide-primary", action: onPrimary)
                V4WideButton(title: RedCodeL10n.string("v4_perm_later"), kind: .ghost, identifier: "permission-guide-later", action: onLater)
            }
            .padding(.top, 22)
        }
        .padding(EdgeInsets(top: 8, leading: 28, bottom: 30, trailing: 28))
        .accessibilityIdentifier("permission-guide-\(guide.kind.rawValue)")
    }
}

/// 引导插画：120 圆形主色浅底大图标；通知额外叠一条示意通知（玻璃卡片）。
private struct V4PermissionArt: View {
    let kind: V4PermissionKind
    @Environment(\.v4Theme) private var theme

    var body: some View {
        ZStack(alignment: .bottom) {
            V4Icon(kind.icon, points: 56)
                .foregroundColor(theme.accent.accent)
                .frame(width: 120, height: 120)
                .background(Circle().fill(theme.accent.accentSoft))
                .frame(maxHeight: .infinity, alignment: .top)
                .padding(.top, 12)
            if kind == .notification {
                HStack(spacing: 10) {
                    V4Avatar(name: "Ana López", colorIndex: 3, size: 36)
                    VStack(alignment: .leading, spacing: 1) {
                        Text(verbatim: "Ana López").font(theme.font(.sm, weight: .semibold)).foregroundColor(theme.colors.text)
                        Text(verbatim: RedCodeL10n.string("v4_perm_notification_sample"))
                            .font(theme.font(.sm))
                            .foregroundColor(theme.colors.textSecondary)
                            .lineLimit(1)
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    Text(verbatim: RedCodeL10n.string("v4_perm_notification_now"))
                        .font(theme.font(.xs))
                        .foregroundColor(theme.colors.textTertiary)
                        .frame(maxHeight: .infinity, alignment: .top)
                }
                .fixedSize(horizontal: false, vertical: true)
                .padding(.horizontal, 12)
                .padding(.vertical, 10)
                .background(V4GlassBackground(RoundedRectangle(cornerRadius: 18, style: .continuous), style: .panel))
            }
        }
        .frame(height: 190)
        .frame(maxWidth: .infinity)
        .accessibilityHidden(true)
    }
}

/// 权限引导页（全屏）：顶栏只有返回；主按钮按状态请求系统授权或打开系统设置。
struct V4PermissionGuidePage: View {
    let guide: V4PermissionGuide
    let onPrimary: () -> Void
    let onClose: () -> Void
    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        VStack(spacing: 0) {
            V4TopBar(style: .plain, leading: {
                V4BarButton(.back(count: nil), action: onClose).accessibilityIdentifier("permission-guide-back")
            }, center: { EmptyView() }, trailing: { EmptyView() })
            if staticRendering {
                V4PermissionGuideContent(guide: guide, onPrimary: onPrimary, onLater: onClose)
                    .frame(maxHeight: .infinity, alignment: .top)
            } else {
                ScrollView {
                    V4PermissionGuideContent(guide: guide, onPrimary: onPrimary, onLater: onClose)
                }
            }
        }
        .background(theme.colors.bg.ignoresSafeArea())
    }
}

/// 打开本应用的系统设置页。
enum V4SystemSettings {
    @MainActor static func open() {
        #if canImport(UIKit)
        if let url = URL(string: UIApplication.openSettingsURLString) { UIApplication.shared.open(url) }
        #endif
    }
}

private struct V4PermissionGuideModifier: ViewModifier {
    let kind: V4PermissionKind
    @Binding var isPresented: Bool
    var state: V4PermissionState = .denied
    var onRequest: (() -> Void)?
    var onDismiss: (() -> Void)?
    @Environment(\.v4Theme) private var theme

    func body(content: Content) -> some View {
        content.sheet(isPresented: $isPresented, onDismiss: onDismiss) {
            if let guide = V4PermissionGuide.make(kind: kind, state: state) {
                V4PermissionGuidePage(
                    guide: guide,
                    onPrimary: {
                        isPresented = false
                        switch guide.action {
                        case .request: onRequest?()
                        case .openSettings: V4SystemSettings.open()
                        }
                    },
                    onClose: { isPresented = false }
                )
                .v4Theme(theme)
            }
        }
    }
}

public extension View {
    /// 权限被拒后的 v4 引导页（底部弹出的整页）：“去系统设置” / “稍后”。
    func v4PermissionGuide(
        _ kind: V4PermissionKind,
        isPresented: Binding<Bool>,
        state: V4PermissionState = .denied,
        onRequest: (() -> Void)? = nil,
        onDismiss: (() -> Void)? = nil
    ) -> some View {
        modifier(V4PermissionGuideModifier(kind: kind, isPresented: isPresented, state: state, onRequest: onRequest, onDismiss: onDismiss))
    }
}
