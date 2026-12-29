import SwiftUI
import RedCodeStorage

#if canImport(UIKit)
import UIKit
#endif

/// 上传进度条：进度 + “取消上传”；失败/取消后显示“重试”。放在输入区上方或气泡下方。
public struct UploadProgressBar: View {
    @Environment(\.v4Theme) private var theme
    private let state: UploadAttemptState
    private let onCancel: () -> Void
    private let onRetry: () -> Void

    public init(state: UploadAttemptState, onCancel: @escaping () -> Void, onRetry: @escaping () -> Void) {
        self.state = state
        self.onCancel = onCancel
        self.onRetry = onRetry
    }

    public var body: some View {
        switch state {
        case .idle:
            EmptyView()
        case .uploading(let snapshot):
            HStack(spacing: 10) {
                ProgressView(value: snapshot.overallFraction)
                    .progressViewStyle(LinearProgressViewStyle(tint: theme.accent.accent))
                    .frame(maxWidth: .infinity)
                Text(verbatim: snapshotLabel(snapshot))
                    .font(theme.font(.xs))
                    .monospacedDigit()
                    .foregroundColor(theme.colors.textSecondary)
                V4LinkButton(title: RedCodeL10n.string("media_upload_cancel"), identifier: "upload-cancel", action: onCancel)
            }
            .padding(.horizontal, 12)
            .frame(minHeight: 44)
            .background(theme.surfaces.field)
            .clipShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
            .accessibilityElement(children: .combine)
        case .failed(let message):
            statusRow(message: message)
        case .cancelled:
            statusRow(message: RedCodeL10n.string("media_upload_cancelled"))
        }
    }

    private func statusRow(message: String) -> some View {
        HStack(spacing: 8) {
            Text(verbatim: message)
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.danger)
                .lineLimit(2)
                .frame(maxWidth: .infinity, alignment: .leading)
            V4LinkButton(title: RedCodeL10n.string("retry"), identifier: "upload-retry", action: onRetry)
        }
        .padding(.horizontal, 12)
        .frame(minHeight: 44)
        .background(theme.colors.danger.opacity(0.1))
        .clipShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
    }

    private func snapshotLabel(_ snapshot: UploadProgressSnapshot) -> String {
        if snapshot.fileCount > 1 {
            return "\(snapshot.fileIndex + 1)/\(snapshot.fileCount) · \(snapshot.percent)%"
        }
        return "\(snapshot.percent)%"
    }
}

#if canImport(UIKit)
/// 剪贴板有图片时出现的“粘贴图片”条（SwiftUI 的 TextField 无法拦截图片粘贴，用显式入口代替）。
/// 点击后读取剪贴板图片并回调待发送文件；读取失败回调错误文案。
public struct PasteboardImageChip: View {
    @Environment(\.v4Theme) private var theme
    private let cache: PickedAttachmentCache
    private let onPasted: (PreparedUploadFile) -> Void
    private let onError: (String) -> Void
    @State private var available = false

    public init(
        cache: PickedAttachmentCache = PickedAttachmentCache(),
        onPasted: @escaping (PreparedUploadFile) -> Void,
        onError: @escaping (String) -> Void
    ) {
        self.cache = cache
        self.onPasted = onPasted
        self.onError = onError
    }

    public var body: some View {
        Group {
            if available {
                Button(action: paste) {
                    HStack(spacing: 6) {
                        Image(systemName: "doc.on.clipboard")
                        Text(verbatim: RedCodeL10n.string("media_paste_image"))
                            .font(theme.font(.sm))
                    }
                    .foregroundColor(theme.accent.accent)
                    .padding(.horizontal, 14)
                    .frame(minHeight: 40)
                    .background(Capsule().fill(theme.accent.accentSoft))
                }
                .buttonStyle(.plain)
            }
        }
        .onAppear(perform: refresh)
        .onReceive(NotificationCenter.default.publisher(for: UIPasteboard.changedNotification)) { _ in refresh() }
        .onReceive(NotificationCenter.default.publisher(for: UIApplication.didBecomeActiveNotification)) { _ in refresh() }
    }

    private func refresh() {
        available = PastedImageReader.pasteboardHasImage()
    }

    private func paste() {
        do {
            guard let data = PastedImageReader.pasteboardImageData() else { throw PastedImageError.empty }
            onPasted(try PastedImageReader.prepare(data: data, cache: cache))
        } catch {
            onError(RedCodeUserText.message(for: error))
        }
    }
}
#endif
