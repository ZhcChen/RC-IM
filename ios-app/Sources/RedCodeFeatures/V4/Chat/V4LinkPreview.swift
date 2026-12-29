import Foundation
import SwiftUI
import RedCodeNetworking
import RedCodeStorage

// v4 链接预览（011 FR-022/023，T027 2b）：
// - 输入框识别首个链接 → `POST /link-previews/resolve` → 输入栏上方预览条（可关闭）→ 发送时 text 部件带 `link_preview_token`；
// - 收到的 text 部件 `extra.link_preview` 在气泡里画卡片，封面经 `GET /link-previews/image` 换签名地址后下载并缓存；
// - 本机“链接预览显示”开关关闭时：不请求、不带 token、不画卡片；
// - v3 服务端没有这些接口（404/405）时静默降级：本次运行内不再请求，界面不出现预览。

/// 输入框里的链接识别：取第一个 url 片段（规则同正文可点击片段 `TextEntities`）。
enum V4LinkDetector {
    static func firstURL(in text: String) -> String? {
        TextEntities.find(in: text).lazy.compactMap { $0.kind == .url ? $0.webURL?.absoluteString : nil }.first
    }
}

/// 输入框草稿的链接预览。
@MainActor
final class V4LinkPreviewDraftController: ObservableObject {
    enum State: Equatable {
        case idle
        case loading(url: String)
        case ready(url: String, resolution: LinkPreviewResolution)
    }

    @Published private(set) var state: State = .idle
    /// 服务端没有链接预览接口（v3）：本次运行不再请求。
    @Published private(set) var isUnsupported: Bool

    private let api: (any LinkPreviewAPIService)?
    private let isEnabled: @MainActor () -> Bool
    private let debounceNanoseconds: UInt64
    /// 本次运行内的结果缓存（含失败与无预览，避免反复请求；服务端限流每分钟 30 次）。
    private var cache: [String: LinkPreviewResolution?] = [:]
    /// 用户点 × 去掉预览的网址：同一草稿里不再出现，发送或清空后重置。
    private var dismissed: Set<String> = []
    private var task: Task<Void, Never>?

    init(
        api: (any LinkPreviewAPIService)?,
        isEnabled: @escaping @MainActor () -> Bool = { V4ChatPreferences.shared.linkPreviewDisplay },
        debounceNanoseconds: UInt64 = 600_000_000
    ) {
        self.api = api
        self.isEnabled = isEnabled
        self.debounceNanoseconds = debounceNanoseconds
        isUnsupported = api == nil
    }

    /// 当前显示的预览（只有成功且带 token 的才显示）。
    var resolution: LinkPreviewResolution? {
        if case .ready(_, let resolution) = state { return resolution }
        return nil
    }

    /// 草稿变化：识别首个链接，防抖后解析。`token` 为空（未登录）时不请求。
    func textChanged(_ text: String, token: String?) {
        guard !isUnsupported, isEnabled(), let token, !token.isEmpty,
              let url = V4LinkDetector.firstURL(in: text), !dismissed.contains(url) else {
            cancel()
            if V4LinkDetector.firstURL(in: text) == nil { dismissed.removeAll() }
            return
        }
        switch state {
        case .loading(let current) where current == url: return
        case .ready(let current, _) where current == url: return
        default: break
        }
        task?.cancel()
        if let cached = cache[url] {
            state = cached.map { .ready(url: url, resolution: $0) } ?? .idle
            return
        }
        state = .loading(url: url)
        let delay = debounceNanoseconds
        task = Task { [weak self] in
            if delay > 0 { try? await Task.sleep(nanoseconds: delay) }
            guard !Task.isCancelled else { return }
            await self?.resolve(url: url, token: token)
        }
    }

    /// 测试用：等待当前解析结束。
    func waitForPending() async {
        await task?.value
    }

    private func resolve(url: String, token: String) async {
        guard let api else { return }
        do {
            let result = try await api.resolveLinkPreview(url: url, token: token)
            guard !Task.isCancelled else { return }
            let usable = result.isUsable ? result : nil
            cache[url] = .some(usable)
            if case .loading(let current) = state, current == url {
                state = usable.map { .ready(url: url, resolution: $0) } ?? .idle
            }
        } catch {
            guard !Task.isCancelled else { return }
            if let failure = error as? NetworkFailure, failure.isMissingEndpoint {
                isUnsupported = true
            } else if !(error is CancellationError) {
                // 限流、网络错误、400 链接不合法：本次草稿静默不显示（不缓存，换个时间再输入还能重试）。
            }
            if case .loading(let current) = state, current == url { state = .idle }
        }
    }

    /// 用户关掉预览条：这条草稿不带预览。
    func dismiss() {
        if case .ready(let url, _) = state { dismissed.insert(url) }
        if case .loading(let url) = state { dismissed.insert(url) }
        cancel()
    }

    /// 发送时带的 token：预览仍显示、开关开着、且正文仍包含这个网址。
    func tokenForSending(text: String) -> String? {
        guard isEnabled(), case .ready(let url, let resolution) = state,
              V4LinkDetector.firstURL(in: text) == url else { return nil }
        return resolution.previewToken
    }

    /// 发送后清空。
    func reset() {
        cancel()
        dismissed.removeAll()
    }

    private func cancel() {
        task?.cancel()
        task = nil
        state = .idle
    }
}

/// 链接预览封面：快照 `image_key` → 签名地址（缓存 50 分钟，签名 1 小时）→ 磁盘缓存 + 内存缓存（在途请求合并）。
@MainActor
public final class V4LinkPreviewImageStore {
    private let api: (any LinkPreviewAPIService)?
    private let diskCache: FileResourceCache?
    private let download: @Sendable (URL) async throws -> Data
    private let now: @Sendable () -> Date
    private var signed: [String: (url: URL, expires: Date)] = [:]
    private var images: [String: Data] = [:]
    private var order: [String] = []
    private var inFlight: [String: Task<Data?, Never>] = [:]
    private let capacity: Int
    /// 404/405：服务端没有封面接口，不再请求。
    private var unsupported = false

    public init(
        api: (any LinkPreviewAPIService)?,
        diskCache: FileResourceCache? = nil,
        capacity: Int = 60,
        download: @escaping @Sendable (URL) async throws -> Data = { url in try await URLSession.shared.data(from: url).0 },
        now: @escaping @Sendable () -> Date = Date.init
    ) {
        self.api = api
        self.diskCache = diskCache
        self.capacity = capacity
        self.download = download
        self.now = now
    }

    /// 预置图片（快照测试、草稿预览已下载的封面）。
    func store(_ data: Data, for key: String) {
        remember(data, for: key)
    }

    func cachedImage(for key: String) -> Data? { images[key] }

    func signedURL(for key: String, token: String) async throws -> URL? {
        if let entry = signed[key], entry.expires > now() { return entry.url }
        guard let api, !unsupported else { return nil }
        do {
            let url = try await api.linkPreviewImageURL(key: key, token: token)
            signed[key] = (url, now().addingTimeInterval(50 * 60))
            return url
        } catch let failure as NetworkFailure where failure.isMissingEndpoint {
            unsupported = true
            return nil
        }
    }

    /// 快照封面；优先内存 → 磁盘 → 在途去重网络下载；失败返回 nil（卡片不画封面）。
    func image(for key: String, token: String?) async -> Data? {
        if let data = images[key] { return data }
        if let task = inFlight[key] { return await task.value }
        let diskCache = self.diskCache
        let task = Task<Data?, Never> { [weak self] in
            guard let self else { return nil }
            if let diskCache,
               let entry = try? await diskCache.resolve(cacheKey: "lp:\(key)", objectKey: key),
               let diskData = try? Data(contentsOf: entry.fileURL),
               !diskData.isEmpty {
                self.remember(diskData, for: key)
                return diskData
            }
            guard let token, let url = try? await self.signedURL(for: key, token: token) else { return nil }
            guard let data = try? await self.download(url), !data.isEmpty else {
                self.signed[key] = nil
                return nil
            }
            self.remember(data, for: key)
            if let diskCache {
                let ext = URL(fileURLWithPath: key).pathExtension
                _ = try? await diskCache.save(
                    cacheKey: "lp:\(key)",
                    objectKey: key,
                    data: data,
                    suggestedExtension: ext.isEmpty ? "jpg" : ext,
                    mimeType: "image/jpeg"
                )
            }
            return data
        }
        inFlight[key] = task
        let result = await task.value
        inFlight[key] = nil
        return result
    }

    public func removeMemoryCache() {
        images.removeAll()
        order.removeAll()
    }

    private func remember(_ data: Data, for key: String) {
        if images[key] == nil { order.append(key) }
        images[key] = data
        while order.count > capacity {
            images[order.removeFirst()] = nil
        }
    }
}

/// 气泡里画链接卡片需要的服务（聊天页注入）。
struct V4LinkPreviewServices {
    var token: String?
    var imageStore: V4LinkPreviewImageStore?
    /// 本机“链接预览显示”开关。
    var displayEnabled: Bool

    static let disabled = V4LinkPreviewServices(token: nil, imageStore: nil, displayEnabled: false)
}

private struct V4LinkPreviewServicesKey: EnvironmentKey {
    static let defaultValue = V4LinkPreviewServices(token: nil, imageStore: nil, displayEnabled: true)
}

extension EnvironmentValues {
    var v4LinkPreviewServices: V4LinkPreviewServices {
        get { self[V4LinkPreviewServicesKey.self] }
        set { self[V4LinkPreviewServicesKey.self] = newValue }
    }
}

/// 卡片要画的内容（快照与草稿预览共用）。
struct V4LinkPreviewContent: Equatable {
    let url: String
    let siteName: String?
    let title: String?
    let description: String?
    let imageKey: String?
    let prefersLargeImage: Bool

    init(snapshot: ChatLinkPreviewSnapshot) {
        url = snapshot.url
        siteName = snapshot.siteName
        title = snapshot.title
        description = snapshot.description
        imageKey = snapshot.imageKey
        prefersLargeImage = snapshot.prefersLargeImage
    }

    /// 站点名缺省时用网址主机名（去掉 www.）。
    var siteLabel: String {
        if let siteName, !siteName.isEmpty { return siteName }
        let host = URL(string: url)?.host ?? url
        return host.hasPrefix("www.") ? String(host.dropFirst(4)) : host
    }

    /// 气泡里画不画卡片：开关打开且快照可显示。
    static func displayable(_ message: ChatMessage, enabled: Bool) -> V4LinkPreviewContent? {
        guard enabled, let snapshot = message.linkPreview, snapshot.isDisplayable else { return nil }
        return V4LinkPreviewContent(snapshot: snapshot)
    }
}

/// 气泡里的链接卡片（Telegram 网页预览样式）：左侧 2pt 主色竖线，站点名（主色粗体）· 标题（粗体）· 描述（最多 3 行）；
/// 横图铺满在下方，其它封面为右上角 56pt 小方图。点卡片打开链接（沿用正文链接的打开方式）。
struct V4LinkPreviewCard: View {
    let content: V4LinkPreviewContent
    let isOutgoing: Bool
    let width: CGFloat

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4LinkPreviewServices) private var services
    @Environment(\.v4MessageTapGuard) private var shouldSuppressTap
    @Environment(\.openURL) private var openURL
    @State private var imageData: Data?
    @State private var decodedPreview: LocalPreviewImage?

    private var accent: Color { theme.bubbleAccentText(outgoing: isOutgoing) }

    var body: some View {
        Button {
            guard !shouldSuppressTap() else { return }
            if let url = URL(string: content.url) { openURL(url) }
        } label: {
            HStack(alignment: .top, spacing: 8) {
                VStack(alignment: .leading, spacing: 2) {
                    Text(verbatim: content.siteLabel)
                        .font(theme.font(.sm, weight: .semibold))
                        .foregroundColor(accent)
                        .lineLimit(1)
                    if let title = content.title {
                        Text(verbatim: title)
                            .font(theme.font(.sm, weight: .semibold))
                            .foregroundColor(theme.bubbleText(outgoing: isOutgoing))
                            .lineLimit(2)
                    }
                    if let description = content.description {
                        Text(verbatim: description)
                            .font(theme.font(.sm))
                            .foregroundColor(theme.bubbleText(outgoing: isOutgoing))
                            .lineLimit(3)
                    }
                    if content.prefersLargeImage, let image = platformImage {
                        image.resizable().scaledToFill()
                            .frame(width: width - 18, height: (width - 18) * 0.52)
                            .clipShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
                            .padding(.top, 4)
                    }
                }
                .frame(maxWidth: .infinity, alignment: .leading)
                if !content.prefersLargeImage, let image = platformImage {
                    image.resizable().scaledToFill()
                        .frame(width: 56, height: 56)
                        .clipShape(RoundedRectangle(cornerRadius: 6, style: .continuous))
                }
            }
            .multilineTextAlignment(.leading)
            .padding(.leading, 9)
            .padding(.vertical, 5)
            .padding(.trailing, 7)
            .frame(width: width, alignment: .leading)
            .background(
                RoundedRectangle(cornerRadius: 6, style: .continuous).fill(accent.opacity(0.1))
            )
            .overlay(alignment: .leading) {
                accent.frame(width: 3).clipShape(RoundedRectangle(cornerRadius: 1.5))
            }
            .clipShape(RoundedRectangle(cornerRadius: 6, style: .continuous))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier("message-link-preview")
        .task(id: content.imageKey) { await loadImage() }
    }

    private var platformImage: Image? {
        if let decoded = decodedPreview ?? content.imageKey.flatMap({ LocalMediaPreviewCache.shared.cached(forKey: "lp:\($0)") }) {
            return Image(decorative: decoded.image, scale: 1)
        }
        guard let imageData = imageData ?? content.imageKey.flatMap({ services.imageStore?.cachedImage(for: $0) }) else { return nil }
        #if canImport(UIKit)
        return UIImage(data: imageData).map(Image.init(uiImage:))
        #elseif canImport(AppKit)
        return NSImage(data: imageData).map(Image.init(nsImage:))
        #else
        return nil
        #endif
    }

    private func loadImage() async {
        guard let store = services.imageStore else { return }
        if let key = content.imageKey {
            let cacheKey = "lp:\(key)"
            if let hit = LocalMediaPreviewCache.shared.cached(forKey: cacheKey) {
                decodedPreview = hit
                return
            }
            let data: Data?
            if let cached = store.cachedImage(for: key) {
                data = cached
            } else {
                data = await store.image(for: key, token: services.token)
            }
            if let data {
                if let decoded = await LocalMediaPreviewCache.shared.loadData(data, cacheKey: cacheKey, maxPixel: 600) {
                    decodedPreview = decoded
                } else {
                    imageData = data
                }
            }
        }
    }
}

/// 卡片宽度：气泡最大宽度减去内边距，最多 280（短文字也能放下完整卡片）。
enum V4LinkPreviewMetrics {
    static func cardWidth(contentWidth: CGFloat) -> CGFloat {
        min(280, V4BubbleMetrics.maxWidth(contentWidth: contentWidth) - 20)
    }
}

/// 输入栏上方的草稿预览条：链接图标 + 标题 + 描述（或网址）+ 关闭，样式同引用条。
struct V4LinkPreviewComposerBar: View {
    let resolution: LinkPreviewResolution
    let onClose: () -> Void

    var body: some View {
        V4ComposerBar(
            icon: "link",
            title: resolution.title ?? resolution.siteName ?? resolution.url,
            text: resolution.description ?? resolution.url,
            closeIdentifier: "composer-link-preview-close",
            onClose: onClose
        )
        .accessibilityIdentifier("composer-link-preview")
    }
}
