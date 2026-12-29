import SwiftUI
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

// 011 T031 收尾：剩余 v3 页面换成 v4 外观时共用的小部件（只负责显示，不含业务逻辑）。

/// 带状态图标的信息行（原型 `settings/network` 的 `.cell.st-check`）：灰色方块图标、标题 + 次要说明、右侧状态。
struct V4StatusRow: View {
    enum State: Equatable {
        case none
        case running
        case ok
        case fail
    }

    let icon: String
    let title: String
    let value: String
    var valueTone: V4SettingsRow.Tone = .normal
    var state: State = .none
    var separator = false
    var identifier: String?

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 12) {
            V4Icon(icon, size: .sm)
                .foregroundColor(.white)
                .frame(width: 30, height: 30)
                .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(V4IconTint.gray.color))
            VStack(alignment: .leading, spacing: 1) {
                Text(verbatim: title)
                    .font(theme.font(.md))
                    .foregroundColor(theme.colors.text)
                Text(verbatim: value)
                    .font(theme.font(.sm))
                    .foregroundColor(valueColor)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .padding(.vertical, 10)
            .frame(maxWidth: .infinity, alignment: .leading)
            stateView
        }
        .padding(.horizontal, 14)
        .frame(minHeight: 56)
        .overlay(alignment: .top) {
            if separator {
                Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 56)
            }
        }
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier(identifier ?? "v4-status-row")
    }

    private var valueColor: Color {
        switch valueTone {
        case .normal: theme.colors.textSecondary
        case .accent: theme.accent.accent
        case .danger: theme.colors.danger
        }
    }

    @ViewBuilder
    private var stateView: some View {
        switch state {
        case .none:
            EmptyView()
        case .running:
            V4Spinner(size: 18)
        case .ok:
            V4Icon("check", size: .sm).foregroundColor(theme.colors.online)
        case .fail:
            V4Icon("alert", size: .sm).foregroundColor(theme.colors.danger)
        }
    }
}

/// 只读信息行（原型 `.cell.plain`：值在上、标签小字在下；或标签 + 右侧值）。
struct V4ValueRow: View {
    let label: String
    let value: String
    var separator = false
    var identifier: String?

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 12) {
            Text(verbatim: label)
                .font(theme.font(.md))
                .foregroundColor(theme.colors.text)
            Spacer(minLength: 8)
            Text(verbatim: value)
                .font(theme.font(.md))
                .foregroundColor(theme.colors.textSecondary)
                .lineLimit(1)
                .truncationMode(.middle)
        }
        .padding(.horizontal, 14)
        .frame(minHeight: 46)
        .overlay(alignment: .top) {
            if separator {
                Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 14)
            }
        }
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier(identifier ?? "v4-value-row")
    }
}

/// 页面底部按钮组（原型 `.st-btns` / `.kfoot`）：左右 16，按钮之间 10。
struct V4ButtonStack<Content: View>: View {
    @ViewBuilder let content: () -> Content

    var body: some View {
        VStack(spacing: 10) { content() }
            .padding(.horizontal, 16)
            .padding(.top, 6)
            .padding(.bottom, 14)
    }
}

/// 页面内提示条（成功主色浅底 / 失败红色浅底），替代 v3 的 `MineInlineMessage` / 红字。
struct V4InlineNotice: View {
    let text: String
    var isError = false
    var identifier: String?

    var body: some View {
        V4NoteBar(icon: isError ? "alert" : "check", text: text, warn: isError)
            .accessibilityIdentifier(identifier ?? (isError ? "v4-inline-error" : "v4-inline-notice"))
    }
}

/// 计数小字（原型 `.st-count`：右对齐、次要色）。
struct V4CountCaption: View {
    let count: Int
    let limit: Int
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Text(verbatim: "\(count)/\(limit)")
            .font(theme.font(.sm))
            .foregroundColor(theme.colors.textTertiary)
            .frame(maxWidth: .infinity, alignment: .trailing)
            .padding(.horizontal, 32)
            .padding(.top, 6)
    }
}

/// 行内单行输入（无底色，放在分组卡片行里）；离屏渲染时画静态文字。
struct V4PlainTextInput: View {
    let placeholder: String
    @Binding var text: String
    var identifier: String?

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        ZStack(alignment: .leading) {
            if text.isEmpty {
                Text(verbatim: placeholder)
                    .foregroundColor(theme.colors.textTertiary)
                    .lineLimit(1)
                    .allowsHitTesting(false)
            }
            if staticRendering {
                Text(verbatim: text).foregroundColor(theme.colors.text).lineLimit(1)
            } else {
                TextField("", text: $text)
                    .textFieldStyle(.plain)
                    .foregroundColor(theme.colors.text)
                    .accessibilityLabel(Text(verbatim: placeholder))
                    .accessibilityIdentifier(identifier ?? "v4-plain-input")
            }
        }
        .font(theme.font(.md))
        .frame(maxWidth: .infinity, alignment: .leading)
    }
}

// MARK: - 远程头像

/// 用户头像：通过签名地址下载并缓存（与 v3 同一套 `AvatarImageLoader`），没有或失败时首字母 + 稳定取色。
struct V4RemoteUserAvatar: View {
    struct Source {
        let mediaAPI: any MediaAPIService
        let cache: AvatarFileCache
        let token: () -> String?
    }

    let userID: String
    let name: String
    let objectKey: String?
    let avatarURL: String?
    var size: CGFloat = 96
    let source: Source?

    @State private var image: Image?

    var body: some View {
        V4SelfAvatarModel.avatar(image: image, name: name, userID: userID, size: size)
            .task(id: "\(userID)|\(objectKey ?? "")|\(avatarURL ?? "")") { await load() }
            .accessibilityHidden(true)
    }

    private func load() async {
        guard let source, let token = source.token(), !token.isEmpty,
              let target = AvatarImageLoader.target(
                  isGroup: false, roomID: "", userID: userID, objectKey: objectKey, avatarURL: avatarURL
              ),
              let version = AvatarImageLoader.versionKey(objectKey: objectKey, avatarURL: avatarURL)
        else { return }
        let url = await AvatarImageLoader(mediaAPI: source.mediaAPI, cache: source.cache)
            .resolve(target: target, versionKey: version, token: token)
        image = url.flatMap(V4PlatformImage.load(from:))
    }
}

extension V4RemoteUserAvatar.Source {
    init(media: MineMediaContext) {
        self.init(mediaAPI: media.mediaAPI, cache: media.avatarCache, token: media.token)
    }

    init(services: DiscoverServices, token: String?) {
        self.init(mediaAPI: services.mediaAPI, cache: services.avatarCache, token: { token })
    }
}

enum V4PlatformImage {
    static func load(from url: URL) -> Image? {
        #if canImport(UIKit)
        UIImage(contentsOfFile: url.path).map { Image(uiImage: $0) }
        #elseif canImport(AppKit)
        NSImage(contentsOf: url).map { Image(nsImage: $0) }
        #else
        nil
        #endif
    }

    static func from(data: Data) -> Image? {
        #if canImport(UIKit)
        UIImage(data: data).map { Image(uiImage: $0) }
        #elseif canImport(AppKit)
        NSImage(data: data).map { Image(nsImage: $0) }
        #else
        nil
        #endif
    }

    static func from(cgImage: CGImage) -> Image {
        #if canImport(UIKit)
        Image(uiImage: UIImage(cgImage: cgImage))
        #elseif canImport(AppKit)
        Image(nsImage: NSImage(cgImage: cgImage, size: .zero))
        #else
        Image(decorative: cgImage, scale: 1)
        #endif
    }
}
