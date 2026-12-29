import SwiftUI
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

/// 扫码流程需要的服务集合；由 App 根注入。v3 的“发现”Tab 首页已取消：
/// 扫一扫从聊天页“+”菜单进入，我的二维码从“我的”页进入（见 `V4ShellEntryMigration`）。
public struct DiscoverServices {
    public let qrAPI: any QRAPIService
    public let friendAPI: any FriendAPIService
    public let mediaAPI: any MediaAPIService
    public let avatarCache: AvatarFileCache
    /// 019 FR-023：二维码令牌（我的二维码重置、扫码令牌码 / 旧码取名片）；nil 时沿用旧码。
    public var qrTokenAPI: (any MessagingGapsAPIService)? = nil

    public init(
        qrAPI: any QRAPIService,
        friendAPI: any FriendAPIService,
        mediaAPI: any MediaAPIService,
        avatarCache: AvatarFileCache
    ) {
        self.qrAPI = qrAPI
        self.friendAPI = friendAPI
        self.mediaAPI = mediaAPI
        self.avatarCache = avatarCache
    }
}

// MARK: - 头像

// MARK: - 我的二维码

/// 我的二维码页（v4 外观，原型 `qr`，011 T031 收尾）：聊天背景舞台上的名片（头像、昵称、@用户名、二维码 + 中心 Logo、说明），
/// 下方“保存图片 / 分享”。二维码内容（`QrContentParser.userPayload`）、保存到相册与系统分享沿用 v3；v3 没有重置能力。
public struct UserQrCodeView: View {
    @ObservedObject private var authController: AuthController
    private let user: AuthUser
    private let services: DiscoverServices?
    @State private var toast: String?
    @State private var sharing = false
    @State private var confirmReset = false
    @Environment(\.dismiss) private var dismiss
    /// 019 FR-023：可重置的令牌码（旧服务端回退固定内容旧码）。
    @StateObject private var qr: UserQRCodeController

    public init(
        authController: AuthController,
        user: AuthUser,
        services: DiscoverServices? = nil,
        qrTokenAPI: (any MessagingGapsAPIService)? = nil
    ) {
        _authController = ObservedObject(wrappedValue: authController)
        self.user = user
        self.services = services
        _qr = StateObject(wrappedValue: UserQRCodeController(
            api: qrTokenAPI ?? services?.qrTokenAPI,
            userID: user.id,
            accessToken: { [weak authController] in authController?.session?.token }
        ))
    }

    private var payload: String? { qr.payload }
    private var qrImage: CGImage? { payload.flatMap { QrImageCodec.makeQRCode(payload: $0, sizePx: 640) } }

    public var body: some View {
        let image = qrImage
        V4ContactsSubpage(title: RedCodeL10n.string("my_qr_code"), onBack: { dismiss() }, trailing: { EmptyView() }) {
            V4MyQRCodeContent(
                avatar: V4RemoteUserAvatar(
                    userID: user.id,
                    name: user.displayName,
                    objectKey: user.avatarObjectKey,
                    avatarURL: user.avatarURL,
                    size: 64,
                    source: services.map { V4RemoteUserAvatar.Source(services: $0, token: authController.session?.token) }
                ),
                name: user.displayName,
                username: user.username,
                qrImage: image.map(V4PlatformImage.from(cgImage:)),
                onSave: { if let image { save(image) } },
                onShare: { sharing = true },
                onReset: qr.usesLegacyPayload ? nil : { confirmReset = true },
                isResetting: qr.isResetting
            )
        }
        .v4Toast($toast)
        .task { await qr.load() }
        .onChange(of: qr.errorMessage) { message in if let message { toast = message } }
        .alert(RedCodeL10n.string("v4_qr_reset_confirm_title"), isPresented: $confirmReset) {
            Button(RedCodeL10n.string("cancel"), role: .cancel) {}
            Button(RedCodeL10n.string("v4_qr_reset_action"), role: .destructive) {
                Task { if await qr.reset() { toast = RedCodeL10n.string("v4_qr_reset_done") } }
            }
        } message: {
            Text(verbatim: RedCodeL10n.string("v4_qr_reset_confirm_message"))
        }
        #if canImport(UIKit)
        .sheet(isPresented: $sharing) {
            if let image { ActivityShareSheet(items: [UIImage(cgImage: image)]) }
        }
        #endif
        .accessibilityIdentifier("my-qr-code-screen")
    }

    private func save(_ image: CGImage) {
        #if canImport(UIKit)
        let saver = QrPhotoSaver { success in
            toast = RedCodeL10n.string(success ? "discover_my_qr_saved" : "discover_my_qr_save_failed")
        }
        QrPhotoSaver.retain(saver)
        UIImageWriteToSavedPhotosAlbum(UIImage(cgImage: image), saver, #selector(QrPhotoSaver.image(_:didFinishSavingWithError:contextInfo:)), nil)
        #endif
    }

    static func swiftUIImage(_ image: CGImage) -> Image? {
        V4PlatformImage.from(cgImage: image)
    }
}

/// 我的二维码显示部件（原型 `.ct-qr`）：二维码生成失败时显示错误卡，保存 / 分享不可用。
struct V4MyQRCodeContent<Avatar: View>: View {
    let avatar: Avatar
    let name: String
    let username: String
    let qrImage: Image?
    let onSave: () -> Void
    let onShare: () -> Void
    /// 019：重置二维码（二次确认后旧码立即失效）；nil 时不显示。
    var onReset: (() -> Void)? = nil
    var isResetting = false

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            ZStack {
                V4ChatWallpaper()
                card.padding(.vertical, 28)
            }
            .frame(maxWidth: .infinity)
            .clipShape(RoundedRectangle(cornerRadius: V4Tokens.Radius.lg, style: .continuous))
            .padding(.horizontal, 16)
            .padding(.top, 8)
            .padding(.bottom, 14)
            HStack(spacing: 10) {
                V4GroupQuickAction(icon: "download", title: RedCodeL10n.string("discover_my_qr_save"), identifier: "my-qr-save", action: onSave)
                V4GroupQuickAction(icon: "share", title: RedCodeL10n.string("discover_my_qr_share"), identifier: "my-qr-share", action: onShare)
            }
            .disabled(qrImage == nil)
            .opacity(qrImage == nil ? 0.4 : 1)
            .padding(.horizontal, 16)
            if let onReset {
                V4Section {
                    V4SettingsRow(
                        RedCodeL10n.string("v4_qr_reset"),
                        leading: .tinted("refresh", .red),
                        tone: .danger,
                        action: isResetting ? nil : onReset
                    )
                    .accessibilityIdentifier("my-qr-reset")
                }
                .padding(.top, 16)
            }
        }
    }

    private var card: some View {
        VStack(spacing: 0) {
            avatar
            Text(verbatim: name)
                .font(theme.font(.lg, weight: .bold))
                .foregroundColor(theme.colors.text)
                .lineLimit(1)
                .padding(.top, 10)
            Text(verbatim: "@\(username)")
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.textSecondary)
                .lineLimit(1)
                .padding(.top, 2)
            if let qrImage {
                qrImage
                    .interpolation(.none)
                    .resizable()
                    .scaledToFit()
                    .frame(width: 196, height: 196)
                    .padding(10)
                    .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(Color.white))
                    .overlay {
                        // 中心标志（原型 `.ct-qr-logo`）：应用 Logo + 3pt 白色底板。
                        BrandLogo(size: 30)
                            .padding(3)
                            .background(BrandLogoShape(size: 36).fill(Color.white))
                    }
                    .padding(.top, 18)
                    .accessibilityLabel(Text(verbatim: RedCodeL10n.string("my_qr_code_description")))
                    .accessibilityIdentifier("my-qr-code-image")
                Text(verbatim: RedCodeL10n.string("my_qr_code_description"))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
                    .padding(.top, 14)
            } else {
                VStack(spacing: 10) {
                    V4Icon("alert", points: 32).foregroundColor(theme.colors.danger)
                    Text(verbatim: RedCodeL10n.string("qr_code_unavailable"))
                        .font(theme.font(.md, weight: .semibold))
                        .foregroundColor(theme.colors.text)
                        .multilineTextAlignment(.center)
                        .fixedSize(horizontal: false, vertical: true)
                }
                .frame(width: 216, height: 216)
                .padding(.top, 18)
                .accessibilityIdentifier("my-qr-code-error")
            }
        }
        .padding(EdgeInsets(top: 22, leading: 22, bottom: 20, trailing: 22))
        .frame(width: 290)
        .background(RoundedRectangle(cornerRadius: 22, style: .continuous).fill(theme.surfaces.section))
        .shadow(color: Color.black.opacity(theme.isDark ? 0.4 : 0.08), radius: 14, y: 6)
    }
}

#if canImport(UIKit)
/// `UIImageWriteToSavedPhotosAlbum` 的回调载体（需要 NSObject + selector）。
final class QrPhotoSaver: NSObject, @unchecked Sendable {
    private static let lock = NSLock()
    nonisolated(unsafe) private static var active: [QrPhotoSaver] = []
    private let completion: @MainActor (Bool) -> Void

    init(completion: @escaping @MainActor (Bool) -> Void) { self.completion = completion }

    static func retain(_ saver: QrPhotoSaver) {
        lock.lock(); active.append(saver); lock.unlock()
    }

    @objc func image(_ image: UIImage, didFinishSavingWithError error: Error?, contextInfo: UnsafeMutableRawPointer?) {
        let ok = error == nil
        let completion = self.completion
        Task { @MainActor in completion(ok) }
        Self.lock.lock()
        Self.active.removeAll { $0 === self }
        Self.lock.unlock()
    }
}

#endif

extension View {
    /// 扫码流程各页使用 v4 自绘顶栏，隐藏系统导航栏（macOS 宿主测试无此 API）。
    @ViewBuilder func discoverHidesNavigationBar() -> some View {
        redcodeHidesNavigationBar()
    }
}
