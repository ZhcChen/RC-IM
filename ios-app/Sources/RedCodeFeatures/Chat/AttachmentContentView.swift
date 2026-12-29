import SwiftUI
import ImageIO
import AVKit
import PhotosUI
import RedCodeNetworking
import RedCodeStorage
import UniformTypeIdentifiers

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

/// 附件在气泡里的摆法。
enum AttachmentDisplayStyle: Equatable {
    /// 图文混排气泡内：图片等比缩放到 220×220 以内、圆角 10。
    case inline
    /// 图片气泡里的单张图：定宽，高度按原图比例（裁剪铺满）。
    case cover(width: CGFloat)
    /// 相册里的一格：铺满给定尺寸。
    case tile(CGSize)
    /// 贴纸消息（011 FR-020）：无气泡，等比缩放到给定边长的方框内、透明底。
    case sticker(CGFloat)

    var isSticker: Bool {
        if case .sticker = self { return true }
        return false
    }

    /// 固定尺寸（`inline` 没有）。
    func fixedSize(attachment: ChatMessageAttachment?) -> CGSize? {
        switch self {
        case .inline:
            return nil
        case .cover(let width):
            return CGSize(
                width: width,
                height: V4BubbleMetrics.coverHeight(
                    width: width, pixelWidth: attachment?.width, pixelHeight: attachment?.height
                )
            )
        case .tile(let size):
            return size
        case .sticker(let side):
            return CGSize(width: side, height: side)
        }
    }
}

/// 聊天气泡内的附件内容：图片/视频缩略图（点击进入全屏预览）、语音条、文件行。
/// 加载、缓存、预览沿用原有逻辑，外观按 v4 原型（`ui-v4/shared/components.css` 的 `.photo` / `.voice` / `.file`）。
///
/// 全屏预览的翻页范围由 `previewMessages`（本会话消息列表）决定；不传时只预览当前这一项。
struct AttachmentContentView: View {
    let part: ChatMessagePart
    let roomID: String
    let token: String?
    let mediaAPI: (any MediaAPIService)?
    let attachmentCache: AttachmentFileCache?
    let resolveAttachment: ((ChatMessageAttachment) async throws -> URL?)?
    let resolveThumbnail: ((ChatMessageAttachment) async throws -> URL?)?
    let isSelf: Bool
    /// 本会话消息（用于左右翻页浏览全部图片/视频）；空表示仅预览当前附件。
    var previewMessages: [ChatMessage] = []
    /// 发送者名称/时间（仅单项预览时用于顶栏）。
    var previewSenderName: String? = nil
    /// 翻页时每条消息的发送者显示名（好友备注 > 昵称 > 账号）；nil 用消息原值。
    var previewSenderNameFor: ((ChatMessage) -> String)? = nil
    var previewDate: Date? = nil
    /// 本地（未上传完成）附件的上传进度与操作；对象 key 已是服务端 key 时均不使用。
    var uploadProgress: MessageUploadProgress? = nil
    var isUploadFailed: Bool = false
    var onCancelUpload: () -> Void = {}
    var onRetryUpload: () -> Void = {}
    var style: AttachmentDisplayStyle = .inline
    /// 所在会话类型（019 FR-031 自动下载矩阵）；nil 表示不在会话气泡里，保持旧的仅图片随总开关下载。
    var autoDownloadChat: AutoDownloadChatKind? = nil

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4MessageTapGuard) private var shouldSuppressTap
    /// 已下载原文件、缩略图与其错误、对应的附件标识（见 `AttachmentLoadState`）。
    @State private var loadState = AttachmentLoadState()
    private var cachedFileURL: URL? {
        get { loadState.cachedFileURL }
        nonmutating set { loadState.cachedFileURL = newValue }
    }
    private var thumbnailURL: URL? {
        get { loadState.thumbnailURL }
        nonmutating set { loadState.thumbnailURL = newValue }
    }
    private var thumbnailError: String? {
        get { loadState.thumbnailError }
        nonmutating set { loadState.thumbnailError = newValue }
    }
    @State private var isThumbnailLoading = false
    @State private var decodedVisual: LocalPreviewImage?
    @State private var previewRequest: MediaPreviewRequest?
    @State private var isLoading = false
    @State private var errorMessage: String?
    @StateObject private var playback = VoicePlaybackController()
    @ObservedObject private var mediaPreferences = ChatMediaPreferences.shared
    @ObservedObject private var autoDownloadNetwork = AutoDownloadNetworkStatus.shared
    @ObservedObject private var autoDownloadPolicy = AutoDownloadPolicyState.shared

    private var attachment: ChatMessageAttachment? {
        part.attachment
    }

    private var isVisualMedia: Bool {
        part.partType == .image || part.partType == .video
    }

    private var isLocalFile: Bool {
        guard let key = attachment?.key, let url = URL(string: key) else { return false }
        return url.isFileURL
    }

    private var thumbnailCacheKey: String? {
        attachment?.thumbnailKey.map { "thumb:\($0)" }
    }

    /// 优先同步命中内存解码缓存（缩略图 > 上传前别名 > 原图），避免列表复用闪占位与主线程重复解码。
    private var cachedDecodedVisual: LocalPreviewImage? {
        if let decodedVisual { return decodedVisual }
        if let thumbKey = thumbnailCacheKey, let hit = LocalMediaPreviewCache.shared.cached(forKey: thumbKey) {
            return hit
        }
        guard isVisualMedia, let key = attachment?.key else { return nil }
        return LocalMediaPreviewCache.shared.cached(forKey: key)
    }

    /// 上传完成后服务端消息替换本地消息：用别名命中本地缩略图，第一帧就有图，避免闪回占位。
    private var aliasedPreview: LocalPreviewImage? {
        cachedDecodedVisual
    }

    var body: some View {
        content
        .task(id: "\(attachmentID)|\(shouldAutoDownload)") {
            // 只在附件换了时清空已加载状态，网络 / 矩阵变化引起的重跑不闪回占位。
            loadState.begin(attachmentID: attachmentID)
            if isLocalFile { return }
            if loadState.needsThumbnail(hasThumbnailKey: attachment?.thumbnailKey != nil) {
                await loadThumbnail()
            }
            // 019 FR-031：按自动下载矩阵（网络 × 会话类型 × 媒体类型 + 大小上限）预取原文件进缓存；
            // 不满足时保留点击下载（图片 / 视频点开预览时下载，文件 / 语音点击下载）。
            if loadState.needsOriginal(shouldAutoDownload: shouldAutoDownload), !Task.isCancelled {
                await loadIfNeeded(playAudioWhenReady: false)
            }
        }
        .overlay(alignment: .bottomTrailing) {
            if thumbnailError != nil {
                // 缩略图失败只影响预览图本身：不连带消息发送/展示，可单独重试，点击仍可进入原图预览。
                Button(RedCodeL10n.string("media_thumbnail_retry")) {
                    if !shouldSuppressTap() { Task { await loadThumbnail() } }
                }
                    .font(theme.font(11, weight: .medium))
                    .foregroundColor(theme.accent.accentStrong)
                    .padding(.horizontal, 8)
                    .padding(.vertical, 4)
                    .background(Capsule().fill(Color.white.opacity(0.92)))
                    .padding(4)
                    .accessibilityIdentifier("attachment.thumbnail.retry")
                    .disabled(isThumbnailLoading)
            }
        }
        .mediaPreviewCover(request: $previewRequest) { attachment in
            try await fetchFile(for: attachment)
        }
    }

    @ViewBuilder
    private var content: some View {
        if isLocalFile {
            LocalAttachmentView(
                part: part,
                isSelf: isSelf,
                progress: uploadProgress,
                isFailed: isUploadFailed,
                onCancel: onCancelUpload,
                onRetry: onRetryUpload,
                style: style
            )
            .onTapGesture {
                // 上传中点击不进入预览（避免与取消按钮冲突）；失败的整块由重试覆盖层接管。
                guard uploadProgress == nil, !isUploadFailed, !shouldSuppressTap() else { return }
                Task { await handleTap() }
            }
        } else {
            Button {
                guard !shouldSuppressTap() else { return }
                Task { await handleTap() }
            } label: {
                remoteLabel
            }
            .buttonStyle(.plain)
        }
    }

    @ViewBuilder
    private var remoteLabel: some View {
        if isVisualMedia, let size = style.fixedSize(attachment: attachment) {
            fixedVisual(size: size)
        } else {
            inlineLabel
        }
    }

    /// 图片气泡 / 相册格子：尺寸固定，图片裁剪铺满；还没有图时是带图标的占位底。
    private func fixedVisual(size: CGSize) -> some View {
        ZStack {
            if style.isSticker {
                if visualImageURL == nil, aliasedPreview == nil {
                    RoundedRectangle(cornerRadius: 18, style: .continuous).fill(theme.colors.bgSecondary.opacity(0.6))
                }
            } else {
                theme.colors.bgSecondary
            }
            if let cached = cachedDecodedVisual {
                if style.isSticker {
                    Image(decorative: cached.image, scale: 1).resizable().scaledToFit()
                } else {
                    Image(decorative: cached.image, scale: 1).resizable().scaledToFill()
                }
            } else if let imageURL = visualImageURL, let image = platformImage(from: imageURL) {
                if style.isSticker { image.resizable().scaledToFit() } else { image.resizable().scaledToFill() }
            } else if isLoading || isThumbnailLoading {
                V4Spinner(size: 24)
            } else {
                V4Icon(autoDownloadBlocked ? "download" : (style.isSticker ? "sticker" : (part.partType == .video ? "video" : "image")), points: 28)
                    .foregroundColor(theme.colors.textTertiary)
            }
            if part.partType == .video { videoBadge }
            if let errorMessage {
                Text(verbatim: errorMessage)
                    .font(theme.font(11))
                    .foregroundColor(.white)
                    .multilineTextAlignment(.center)
                    .padding(6)
                    .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(Color.black.opacity(0.55)))
                    .padding(6)
            }
        }
        .frame(width: size.width, height: size.height)
        .clipped()
        .contentShape(Rectangle())
    }

    private var inlineLabel: some View {
        VStack(alignment: .leading, spacing: 6) {
            if isVisualMedia, let cached = cachedDecodedVisual {
                Image(decorative: cached.image, scale: 1)
                    .resizable()
                    .scaledToFit()
                    .modifier(FittedImageFrame(size: Self.fittedSize(pixelSize: cached.pixelSize)))
                    .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
                    .overlay {
                        if part.partType == .video { videoBadge }
                    }
            } else if isVisualMedia, let imageURL = visualImageURL, let image = platformImage(from: imageURL) {
                image
                    .resizable()
                    .scaledToFit()
                    // 气泡按图片实际宽高收紧（frame(maxWidth:) 会占满 220pt，竖图在框里居中、两侧留白）。
                    .modifier(FittedImageFrame(size: Self.fittedImageSize(url: imageURL, attachment: attachment)))
                    .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
                    .overlay {
                        if part.partType == .video { videoBadge }
                    }
            } else if part.partType == .audio {
                audioRow
            } else {
                fileRow
            }

            if let errorMessage {
                Text(verbatim: errorMessage)
                    .font(theme.font(.xs))
                    .foregroundColor(theme.colors.danger)
            }
        }
    }

    // MARK: - 子视图

    /// 缩略图/原图按 220x220 盒子等比缩放后的尺寸；读不到像素尺寸时回退到附件元数据，再不行返回 nil（沿用最大框）。
    static func fittedImageSize(url: URL, attachment: ChatMessageAttachment?) -> CGSize? {
        var width = CGFloat(attachment?.width ?? 0)
        var height = CGFloat(attachment?.height ?? 0)
        if let source = CGImageSourceCreateWithURL(url as CFURL, nil),
           let props = CGImageSourceCopyPropertiesAtIndex(source, 0, nil) as? [CFString: Any],
           let w = props[kCGImagePropertyPixelWidth] as? CGFloat, let h = props[kCGImagePropertyPixelHeight] as? CGFloat,
           w > 0, h > 0 {
            width = w; height = h
        }
        guard width > 0, height > 0 else { return nil }
        let scale = min(220 / width, 220 / height)
        return CGSize(width: (width * scale).rounded(), height: (height * scale).rounded())
    }

    static func fittedSize(pixelSize: CGSize) -> CGSize? {
        guard pixelSize.width > 0, pixelSize.height > 0 else { return nil }
        let scale = min(220 / pixelSize.width, 220 / pixelSize.height)
        return CGSize(width: (pixelSize.width * scale).rounded(), height: (pixelSize.height * scale).rounded())
    }

    /// 有缩略图时气泡始终显示缩略图（自动下载的原图只进缓存供预览，不在列表里解码大图）。
    private var visualImageURL: URL? {
        part.partType == .image ? (thumbnailURL ?? cachedFileURL) : thumbnailURL
    }

    private var videoBadge: some View {
        V4Icon("play", size: .md)
            .foregroundColor(.white)
            .frame(width: 44, height: 44)
            .background(Circle().fill(Color.black.opacity(0.45)))
    }

    private var audioRow: some View {
        V4VoiceRow(
            seed: attachment?.key ?? "",
            duration: V4VoiceRow.durationText(milliseconds: attachment?.durationMilliseconds),
            isPlaying: playback.isPlaying,
            isLoading: isLoading,
            isOutgoing: isSelf,
            progress: playback.progress
        )
    }

    private var fileRow: some View {
        V4FileRow(
            name: displayName,
            detail: detailText,
            isOutgoing: isSelf,
            iconName: isVisualMedia ? (part.partType == .video ? "video" : "image") : "file"
        ) {
            if isLoading {
                V4Spinner(size: 18)
            } else if errorMessage == nil, autoDownloadBlocked, part.partType != .audio {
                V4Icon("download", size: .sm).foregroundColor(theme.bubbleAccentText(outgoing: isSelf))
            }
        }
    }

    private var attachmentID: String {
        "\(attachment?.key ?? "")|\(attachment?.thumbnailKey ?? "")"
    }

    /// 气泡出现时是否自动下载原文件（判断见 `AttachmentAutoDownloadDecision`）。
    private var shouldAutoDownload: Bool {
        AttachmentAutoDownloadDecision.shouldDownloadOriginal(
            partType: part.partType,
            size: attachment?.size,
            hasThumbnail: attachment?.thumbnailKey != nil,
            isSticker: style.isSticker,
            chat: autoDownloadChat,
            network: autoDownloadNetwork.current,
            policy: autoDownloadPolicy.policy,
            masterEnabled: mediaPreferences.autoDownloadMedia
        )
    }

    /// 不自动下载、还没有原文件也没有缩略图时，显示点击下载的占位（文件 / 语音行同样提示）。
    private var autoDownloadBlocked: Bool {
        AttachmentLoadState.isDownloadBlocked(
            hasThumbnailKey: attachment?.thumbnailKey != nil,
            shouldAutoDownload: shouldAutoDownload,
            hasCachedFile: cachedFileURL != nil
        )
    }

    private var displayName: String {
        attachment?.name?.nilIfEmpty ?? part.partType.attachmentFallbackName
    }

    private var detailText: String {
        let size = attachment?.size.map(\.formattedByteCount)
        let duration = attachment?.durationMilliseconds.map { "\($0 / 1_000)s" }
        return [size, duration]
            .compactMap { $0?.nilIfEmpty }
            .joined(separator: " · ")
    }

    // MARK: - 交互

    private func handleTap() async {
        switch part.partType {
        case .image, .video:
            openPreview()
        case .audio:
            await loadIfNeeded(playAudioWhenReady: true)
        default:
            await loadIfNeeded(playAudioWhenReady: false)
        }
    }

    private func openPreview() {
        guard let attachment else { return }
        let fallback = MediaPreviewItem(
            kind: part.partType == .video ? .video : .image,
            attachment: attachment,
            senderName: previewSenderName,
            date: previewDate
        )
        previewRequest = MediaPreviewRequest.make(
            from: previewMessages, selecting: attachment.key, fallback: fallback,
            senderName: previewSenderNameFor ?? { $0.senderName }
        )
    }

    // MARK: - 加载

    private func loadThumbnail() async {
        guard let attachment, let resolveThumbnail else { return }
        isThumbnailLoading = true
        thumbnailError = nil
        defer { isThumbnailLoading = false }
        do {
            let resolved = try await resolveThumbnail(attachment)
            try Task.checkCancellation()
            guard attachment.key == self.attachment?.key, attachment.thumbnailKey == self.attachment?.thumbnailKey else { return }
            thumbnailURL = resolved
            if let resolved {
                let cacheKey = attachment.thumbnailKey.map { "thumb:\($0)" } ?? resolved.absoluteString
                let decoded = await LocalMediaPreviewCache.shared.load(
                    fileURL: resolved,
                    cacheKey: cacheKey,
                    isVideo: false,
                    maxPixel: LocalMediaPreviewCache.defaultMaxPixel
                )
                guard attachment.key == self.attachment?.key, attachment.thumbnailKey == self.attachment?.thumbnailKey else { return }
                if let decoded {
                    decodedVisual = decoded
                } else {
                    self.thumbnailURL = nil
                    thumbnailError = RedCodeL10n.string("media_thumbnail_undecodable")
                }
            }
        } catch {
            if !Task.isCancelled { thumbnailError = RedCodeUserText.message(for: error) }
        }
    }

    /// 解析附件原文件：本地 file URL > 缓存（仅无解析器时）> 共享下载器（按 object key 去重、限并发）里的注入解析器或签名下载。
    /// 不改动视图状态，自动下载、点击与全屏预览共用，同一附件的在途下载互相复用。
    private func fetchFile(for attachment: ChatMessageAttachment) async throws -> URL? {
        if let localURL = URL(string: attachment.key), localURL.isFileURL {
            return localURL
        }
        guard let token, let mediaAPI, let attachmentCache else {
            return nil
        }
        // 明文路径：缓存命中不进下载队列（行回收后重新出现的气泡直接取缓存）。
        // 注入了解析器（会话页，可能是 E2EE）时不在这里先查缓存：解析器要先核对密钥材料再决定能否返回缓存
        // （`ChatDetailControllerTests.testEncryptedAttachmentChecksKeyMaterialBeforeReturningCachedFile`）。
        if resolveAttachment == nil, let cached = try await attachmentCache.resolve(objectKey: attachment.key) {
            return cached.fileURL
        }
        let roomID = roomID
        let resolveAttachment = resolveAttachment
        return try await AttachmentDownloadCoordinator.shared.fetch(key: attachment.key) {
            if let resolveAttachment {
                return try await resolveAttachment(attachment)
            }
            return try await Self.download(
                attachment: attachment, roomID: roomID, token: token, mediaAPI: mediaAPI, cache: attachmentCache
            )
        }
    }

    private static func download(
        attachment: ChatMessageAttachment,
        roomID: String,
        token: String,
        mediaAPI: any MediaAPIService,
        cache attachmentCache: AttachmentFileCache
    ) async throws -> URL? {
        if let cached = try await attachmentCache.resolve(objectKey: attachment.key) {
            return cached.fileURL
        }
        guard let downloadURL = try await mediaAPI.messageAttachmentDownloadURL(
            roomID: roomID,
            key: attachment.key,
            token: token,
            expiresInSeconds: 600
        ) else {
            return nil
        }
        let tempURL = try await mediaAPI.downloadToFile(from: downloadURL)
        defer { try? FileManager.default.removeItem(at: tempURL) }
        let cached = try await attachmentCache.saveFile(
            objectKey: attachment.key,
            sourceURL: tempURL,
            suggestedExtension: URL(fileURLWithPath: attachment.key).pathExtension,
            mimeType: attachment.mimeType
        )
        return cached.fileURL
    }

    private func loadIfNeeded(playAudioWhenReady: Bool) async {
        guard let attachment else {
            return
        }
        if let cachedFileURL {
            playIfNeeded(url: cachedFileURL, playAudioWhenReady: playAudioWhenReady)
            return
        }
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }
        do {
            if let url = try await fetchFile(for: attachment) {
                cachedFileURL = url
                if part.partType == .image, attachment.thumbnailKey == nil {
                    let decoded = await LocalMediaPreviewCache.shared.load(
                        fileURL: url,
                        cacheKey: attachment.key,
                        isVideo: false,
                        maxPixel: LocalMediaPreviewCache.defaultMaxPixel
                    )
                    if attachment.key == self.attachment?.key { decodedVisual = decoded }
                } else if part.partType == .video, attachment.thumbnailKey == nil, cachedDecodedVisual == nil {
                    let decoded = await LocalMediaPreviewCache.shared.load(
                        fileURL: url,
                        cacheKey: attachment.key,
                        isVideo: true,
                        maxPixel: LocalMediaPreviewCache.defaultMaxPixel
                    )
                    if attachment.key == self.attachment?.key { decodedVisual = decoded }
                }
                playIfNeeded(url: url, playAudioWhenReady: playAudioWhenReady)
            }
        } catch {
            // 网络切换使自动下载不再满足时任务被取消：不当作失败提示，回到点击下载。
            guard AttachmentLoadState.shouldReport(error, taskCancelled: Task.isCancelled) else { return }
            errorMessage = UploadErrorMapper.message(for: error)
        }
    }

    private func playIfNeeded(url: URL, playAudioWhenReady: Bool) {
        guard playAudioWhenReady else {
            return
        }
        do {
            try playback.play(url: url)
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }
}

private extension String {
    var nilIfEmpty: String? {
        let trimmed = trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? nil : trimmed
    }
}

/// 已知等比缩放后的尺寸时用固定宽高，否则沿用 220x220 的最大框。
private struct FittedImageFrame: ViewModifier {
    let size: CGSize?

    func body(content: Content) -> some View {
        if let size {
            content.frame(width: size.width, height: size.height)
        } else {
            content.frame(maxWidth: 220, maxHeight: 220)
        }
    }
}
