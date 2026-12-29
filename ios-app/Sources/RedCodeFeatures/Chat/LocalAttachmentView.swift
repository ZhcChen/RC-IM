import SwiftUI
import RedCodeNetworking
import RedCodeStorage

/// 尚未上传完成（附件 key 还是本地 file URL）的气泡内容：
/// 图片/视频直接渲染本地下采样缩略图（视频取首帧），文件显示图标 + 名称 + 大小；
/// 叠加上传进度（百分比、已传/总大小、取消）和失败重试，进度子视图单独观察 `MessageUploadProgress`。
struct LocalAttachmentView: View {
    let part: ChatMessagePart
    let isSelf: Bool
    let progress: MessageUploadProgress?
    let isFailed: Bool
    let onCancel: () -> Void
    let onRetry: () -> Void
    let style: AttachmentDisplayStyle

    @Environment(\.v4Theme) private var theme
    @State private var preview: LocalPreviewImage?

    init(
        part: ChatMessagePart,
        isSelf: Bool,
        progress: MessageUploadProgress?,
        isFailed: Bool,
        onCancel: @escaping () -> Void,
        onRetry: @escaping () -> Void,
        style: AttachmentDisplayStyle = .inline
    ) {
        self.part = part
        self.isSelf = isSelf
        self.progress = progress
        self.isFailed = isFailed
        self.onCancel = onCancel
        self.onRetry = onRetry
        self.style = style
        // 同步命中缓存：列表重建/滚动回来时第一帧就有图，不闪占位。
        _preview = State(initialValue: part.attachment.flatMap { LocalMediaPreviewCache.shared.cached(forKey: $0.key) })
    }

    private var attachment: ChatMessageAttachment? { part.attachment }
    private var isVisual: Bool { part.partType == .image || part.partType == .video }
    private var totalBytes: Int64 { attachment?.size ?? 0 }

    var body: some View {
        Group {
            if isVisual { mediaCard } else { fileCard }
        }
        .task(id: attachment?.key ?? "") { await loadPreview() }
    }

    private func loadPreview() async {
        guard isVisual, preview == nil, let attachment, let url = URL(string: attachment.key), url.isFileURL else { return }
        preview = await LocalMediaPreviewCache.shared.load(fileURL: url, isVideo: part.partType == .video)
    }

    // MARK: 图片 / 视频

    private var cardSize: CGSize {
        if let fixed = style.fixedSize(attachment: attachment) { return fixed }
        var width = CGFloat(attachment?.width ?? 0)
        var height = CGFloat(attachment?.height ?? 0)
        if let preview {
            width = preview.pixelSize.width
            height = preview.pixelSize.height
        }
        guard width > 0, height > 0 else { return CGSize(width: 160, height: 160) }
        let scale = min(220 / width, 220 / height)
        return CGSize(width: max(96, (width * scale).rounded()), height: max(96, (height * scale).rounded()))
    }

    private var mediaCard: some View {
        ZStack {
            if let preview, style.isSticker {
                Image(decorative: preview.image, scale: 1)
                    .resizable()
                    .scaledToFit()
            } else if let preview {
                Image(decorative: preview.image, scale: 1)
                    .resizable()
                    .scaledToFill()
            } else {
                Rectangle().fill(theme.colors.bgSecondary)
                V4Icon(part.partType == .video ? "video" : "image", points: 28)
                    .foregroundColor(theme.colors.textTertiary)
            }
            if part.partType == .video, progress == nil, !isFailed {
                V4Icon("play", size: .md)
                    .foregroundColor(.white)
                    .frame(width: 44, height: 44)
                    .background(Circle().fill(Color.black.opacity(0.45)))
            }
            if let progress {
                MediaUploadOverlay(
                    progress: progress, partIndex: part.position, fallbackTotal: totalBytes,
                    isFailed: isFailed, onCancel: onCancel, onRetry: onRetry
                )
            } else if isFailed {
                FailedUploadOverlay(onRetry: onRetry)
            }
        }
        .frame(width: cardSize.width, height: cardSize.height)
        .clipShape(RoundedRectangle(cornerRadius: style == .inline ? 10 : 0, style: .continuous))
        .contentShape(Rectangle())
    }

    // MARK: 文件 / 语音

    private var fileCard: some View {
        VStack(alignment: .leading, spacing: 8) {
            if part.partType == .audio {
                V4VoiceRow(
                    seed: attachment?.key ?? "",
                    duration: V4VoiceRow.durationText(milliseconds: attachment?.durationMilliseconds),
                    isPlaying: false,
                    isLoading: false,
                    isOutgoing: isSelf
                )
            } else {
                V4FileRow(
                    name: attachment?.name?.nilIfEmptyTrimmed ?? part.partType.attachmentFallbackName,
                    detail: totalBytes > 0 ? totalBytes.formattedByteCount : "",
                    isOutgoing: isSelf
                )
            }
            if let progress {
                FileUploadBar(
                    progress: progress, partIndex: part.position, fallbackTotal: totalBytes, isSelf: isSelf,
                    isFailed: isFailed, onCancel: onCancel, onRetry: onRetry
                )
            } else if isFailed {
                Button(action: onRetry) {
                    Label(RedCodeL10n.string("media_upload_failed_tap_retry"), systemImage: "arrow.clockwise")
                        .font(theme.font(11, weight: .medium))
                        .foregroundColor(theme.colors.danger)
                }
                .buttonStyle(.plain)
                .accessibilityIdentifier("attachment.upload.retry")
            }
        }
        .frame(minWidth: 190, alignment: .leading)
        .foregroundColor(theme.bubbleText(outgoing: isSelf))
    }
}

// MARK: - 进度子视图（只观察 MessageUploadProgress）

/// “42% · 12.3 MB / 30 MB”。
private func progressLabel(_ progress: UploadProgress, fallbackTotal: Int64) -> String {
    let total = progress.total > 0 ? progress.total : fallbackTotal
    let percent = UploadProgressText.percent(UploadProgress(sent: progress.sent, total: total))
    guard total > 0 else { return "\(percent)%" }
    return "\(percent)% · \(min(progress.sent, total).formattedByteCount) / \(total.formattedByteCount)"
}

private struct MediaUploadOverlay: View {
    @Environment(\.v4Theme) private var theme
    @ObservedObject var progress: MessageUploadProgress
    let partIndex: Int
    let fallbackTotal: Int64
    let isFailed: Bool
    let onCancel: () -> Void
    let onRetry: () -> Void

    var body: some View {
        switch progress.state(forPart: partIndex) {
        case .done:
            EmptyView()
        case .waiting:
            ZStack {
                Color.black.opacity(0.38)
                VStack(spacing: 6) {
                    CancelRing(fraction: 0, indeterminate: true, onCancel: onCancel)
                    Text(verbatim: RedCodeL10n.string("media_upload_waiting"))
                        .font(theme.font(.xs))
                        .foregroundColor(.white)
                }
            }
        case .uploading(let value):
            let total = value.total > 0 ? value.total : fallbackTotal
            let fraction = total > 0 ? min(1, Double(value.sent) / Double(total)) : 0
            ZStack {
                Color.black.opacity(0.38)
                VStack(spacing: 6) {
                    CancelRing(fraction: fraction, indeterminate: false, onCancel: onCancel)
                    Text(verbatim: progressLabel(value, fallbackTotal: fallbackTotal))
                        .font(theme.font(.xs))
                        .monospacedDigit()
                        .foregroundColor(.white)
                        .shadow(color: .black.opacity(0.4), radius: 1)
                }
            }
            .accessibilityElement(children: .combine)
            .accessibilityLabel(RedCodeL10n.format("media_upload_progress_a11y", UploadProgressText.percent(value)))
        }
    }
}

/// 圆环进度 + 中心取消按钮。
private struct CancelRing: View {
    let fraction: Double
    let indeterminate: Bool
    let onCancel: () -> Void

    var body: some View {
        Button(action: onCancel) {
            ZStack {
                Circle().stroke(Color.white.opacity(0.3), lineWidth: 3)
                if !indeterminate {
                    Circle()
                        .trim(from: 0, to: max(0.02, fraction))
                        .stroke(Color.white, style: StrokeStyle(lineWidth: 3, lineCap: .round))
                        .rotationEffect(.degrees(-90))
                        .animation(.linear(duration: 0.12), value: fraction)
                }
                Image(systemName: "xmark")
                    .font(.system(size: 14, weight: .bold))
                    .foregroundColor(.white)
            }
            .frame(width: 44, height: 44)
            .contentShape(Circle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(RedCodeL10n.string("media_upload_cancel"))
        .accessibilityIdentifier("attachment.upload.cancel")
    }
}

private struct FailedUploadOverlay: View {
    @Environment(\.v4Theme) private var theme
    let onRetry: () -> Void

    var body: some View {
        Button(action: onRetry) {
            ZStack {
                Color.black.opacity(0.45)
                VStack(spacing: 6) {
                    Image(systemName: "exclamationmark.circle.fill")
                        .font(.system(size: 26))
                    Text(verbatim: RedCodeL10n.string("media_upload_failed_tap_retry"))
                        .font(theme.font(.xs))
                        .multilineTextAlignment(.center)
                        .padding(.horizontal, 8)
                }
                .foregroundColor(.white)
            }
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier("attachment.upload.retry")
    }
}

private struct FileUploadBar: View {
    @ObservedObject var progress: MessageUploadProgress
    let partIndex: Int
    let fallbackTotal: Int64
    let isSelf: Bool
    let isFailed: Bool
    let onCancel: () -> Void
    let onRetry: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        switch progress.state(forPart: partIndex) {
        case .done:
            EmptyView()
        case .waiting:
            row(fraction: 0, text: RedCodeL10n.string("media_upload_waiting"))
        case .uploading(let value):
            let total = value.total > 0 ? value.total : fallbackTotal
            row(fraction: total > 0 ? min(1, Double(value.sent) / Double(total)) : 0, text: progressLabel(value, fallbackTotal: fallbackTotal))
        }
    }

    private func row(fraction: Double, text: String) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            GeometryReader { proxy in
                ZStack(alignment: .leading) {
                    Capsule().fill(theme.bubbleAccent(outgoing: isSelf).opacity(0.25))
                    Capsule()
                        .fill(theme.bubbleAccent(outgoing: isSelf))
                        .frame(width: max(4, proxy.size.width * fraction))
                        .animation(.linear(duration: 0.12), value: fraction)
                }
            }
            .frame(height: 4)
            HStack {
                Text(verbatim: text)
                    .font(theme.font(.xs))
                    .monospacedDigit()
                    .lineLimit(1)
                Spacer(minLength: 8)
                Button(action: onCancel) {
                    Image(systemName: "xmark.circle.fill")
                        .font(.system(size: 18))
                        .frame(width: 32, height: 24)
                }
                .buttonStyle(.plain)
                .accessibilityLabel(RedCodeL10n.string("media_upload_cancel"))
                .accessibilityIdentifier("attachment.upload.cancel")
            }
        }
        .accessibilityElement(children: .contain)
    }
}

private extension String {
    var nilIfEmptyTrimmed: String? {
        let trimmed = trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? nil : trimmed
    }
}
