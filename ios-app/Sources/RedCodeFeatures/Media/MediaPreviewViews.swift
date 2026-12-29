import SwiftUI
import AVKit
import Combine
import RedCodeNetworking

#if canImport(UIKit)
import UIKit
#endif

/// 预览里“转发 / 在聊天中定位 / 删除”的去向，由聊天页注入（`View.mediaPreviewActions`）；没有注入时对应按钮隐藏。
public struct MediaPreviewActions {
    public var onForward: (@MainActor (MediaPreviewItem) -> Void)?
    public var onLocate: (@MainActor (MediaPreviewItem) -> Void)?
    /// 删除这条媒体消息（交给聊天页的删除确认；相册消息整条删除，服务端不支持只删其中一张）。
    public var onDelete: (@MainActor (MediaPreviewItem) -> Void)?
    /// 这一项能否删除（审查发现 6：发送中的本地消息、已不在聊天页列表里的消息不显示“删除”）；nil 表示都可删。
    public var canDelete: (@MainActor (MediaPreviewItem) -> Bool)?

    public init(
        onForward: (@MainActor (MediaPreviewItem) -> Void)? = nil,
        onLocate: (@MainActor (MediaPreviewItem) -> Void)? = nil,
        onDelete: (@MainActor (MediaPreviewItem) -> Void)? = nil,
        canDelete: (@MainActor (MediaPreviewItem) -> Bool)? = nil
    ) {
        self.onForward = onForward
        self.onLocate = onLocate
        self.onDelete = onDelete
        self.canDelete = canDelete
    }

    /// “更多”菜单是否显示“删除”。
    @MainActor
    public func allowsDelete(_ item: MediaPreviewItem?) -> Bool {
        guard let item, !item.messageID.isEmpty, onDelete != nil else { return false }
        return canDelete?(item) ?? true
    }
}

private struct MediaPreviewActionsKey: EnvironmentKey {
    static var defaultValue: MediaPreviewActions? { nil }
}

extension EnvironmentValues {
    var mediaPreviewActions: MediaPreviewActions? {
        get { self[MediaPreviewActionsKey.self] }
        set { self[MediaPreviewActionsKey.self] = newValue }
    }
}

public extension View {
    /// 给子树里的媒体预览提供“转发 / 在聊天中定位”。
    func mediaPreviewActions(_ actions: MediaPreviewActions?) -> some View {
        environment(\.mediaPreviewActions, actions)
    }
}

/// 全屏媒体预览（v4 外观，原型 `mediaView`）：黑底，左右翻页浏览本会话媒体，图片捏合/双击缩放，视频播放控制；
/// 顶栏关闭 · 发送者名（备注优先）与日期 · 更多，底部圆点 + 转发 / 保存 / 在聊天中定位。
/// 加载进度与失败重试沿用原实现。对应 Android `MediaPreviewOverlay`。用法见 `View.mediaPreviewCover`。
public struct MediaPreviewViewer: View {
    @StateObject private var controller: MediaPreviewController
    @StateObject private var saveAction = MediaSaveAction()
    @State private var toast: String?
    @State private var sharedURL: URL?
    @State private var showsMore = false
    private let onClose: () -> Void
    private let actions: MediaPreviewActions?

    public init(
        request: MediaPreviewRequest,
        loader: @escaping MediaPreviewController.Loader,
        actions: MediaPreviewActions? = nil,
        onClose: @escaping () -> Void
    ) {
        _controller = StateObject(wrappedValue: MediaPreviewController(request: request, loader: loader))
        self.actions = actions
        self.onClose = onClose
    }

    public var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()
            TabView(selection: pageBinding) {
                ForEach(Array(controller.request.items.enumerated()), id: \.element.id) { index, item in
                    MediaPreviewPage(
                        item: item,
                        state: controller.state(for: item),
                        onRetry: { controller.retry(index: index) },
                        onZoomChanged: { controller.setZoomed($0, forPage: index) },
                        onTap: onClose,
                        isCurrent: index == controller.currentIndex
                    )
                    .tag(index)
                }
            }
            #if canImport(UIKit)
            .tabViewStyle(.page(indexDisplayMode: .never))
            #endif
            .ignoresSafeArea()
            chrome
        }
        .onAppear { controller.select(index: controller.request.initialIndex) }
        .onDisappear { controller.cancelAll() }
        .v4Toast($toast)
        .v4PermissionGuide(.photos, isPresented: $saveAction.permissionGuideVisible)
        // “更多”用 v4 玻璃底部菜单（原型 `K.sheet`），不用系统 confirmationDialog（011 T052）。
        .v4ActionSheet(isPresented: $showsMore, actions: moreActions)
        #if canImport(UIKit)
        .sheet(isPresented: Binding(get: { sharedURL != nil }, set: { if !$0 { sharedURL = nil } })) {
            if let sharedURL { ActivityShareSheet(items: [sharedURL]) }
        }
        #endif
        // 容器标识不覆盖子元素（关闭 / 更多按钮原来查不到自己的标识）。
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("media.preview")
    }

    /// “更多”菜单：保存到相册、复制图片（仅图片）、用其他应用打开、在聊天中定位、删除（危险色）。
    private var moreActions: [V4SheetAction] {
        let item = controller.currentItem
        let hasMessage = item?.messageID.isEmpty == false
        return MediaPreviewMoreMenu.items(
            isReady: currentReadyURL != nil,
            isImage: item?.kind == .image,
            canLocate: actions?.onLocate != nil && hasMessage,
            canDelete: actions?.allowsDelete(item) ?? false
        ).map { entry in
            switch entry {
            case .save: V4SheetAction(RedCodeL10n.string("media_save_to_photos"), icon: "download") { save() }
            case .copyImage: V4SheetAction(RedCodeL10n.string("v4_media_copy_image"), icon: "copy") { copyImage() }
            case .openExternal: V4SheetAction(RedCodeL10n.string("media_open_external"), icon: "share") { sharedURL = currentReadyURL }
            case .locate: V4SheetAction(RedCodeL10n.string("v4_media_locate"), icon: "chats") { locate() }
            case .delete: V4SheetAction(RedCodeL10n.string("chat_delete"), icon: "trash", danger: true) { delete() }
            }
        }
    }

    private func copyImage() {
        guard let url = currentReadyURL else { return }
        #if canImport(UIKit)
        guard let data = try? Data(contentsOf: url), let image = UIImage(data: data) else {
            toast = RedCodeL10n.string("v4_media_copy_failed")
            return
        }
        UIPasteboard.general.image = image
        toast = RedCodeL10n.string("v4_media_image_copied")
        #endif
    }

    private func delete() {
        guard let item = controller.currentItem, let onDelete = actions?.onDelete else { return }
        onClose()
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4) { onDelete(item) }
    }

    private var pageBinding: Binding<Int> {
        Binding(get: { controller.currentIndex }, set: { controller.select(index: $0) })
    }

    private var currentReadyURL: URL? {
        guard let item = controller.currentItem, case .ready(let url) = controller.state(for: item) else { return nil }
        return url
    }

    private var chrome: some View {
        let item = controller.currentItem
        return V4MediaPreviewChrome(
            senderName: item?.senderName,
            dateText: item?.date.map { formatPreviewDate($0) },
            counter: controller.request.items.count > 1 ? controller.counterText : nil,
            pageCount: controller.request.items.count,
            currentIndex: controller.currentIndex,
            canSave: currentReadyURL != nil && !saveAction.isSaving,
            onClose: onClose,
            onMore: { showsMore = true },
            onForward: actions?.onForward != nil && item?.messageID.isEmpty == false ? { forward() } : nil,
            onSave: { save() },
            onLocate: actions?.onLocate != nil && item?.messageID.isEmpty == false ? { locate() } : nil
        )
        .background(
            VStack(spacing: 0) {
                LinearGradient(colors: [Color.black.opacity(0.6), Color.black.opacity(0)], startPoint: .top, endPoint: .bottom)
                    .frame(height: 110)
                Spacer(minLength: 0)
                LinearGradient(colors: [Color.black.opacity(0), Color.black.opacity(0.6)], startPoint: .top, endPoint: .bottom)
                    .frame(height: 150)
            }
            .ignoresSafeArea()
            .allowsHitTesting(false)
        )
    }

    private func save() {
        guard let url = currentReadyURL, let item = controller.currentItem else { return }
        Task {
            if let message = await saveAction.save(fileURL: url, kind: item.kind) { toast = message }
        }
    }

    /// 转发 / 定位：先关闭预览，等全屏层收起后再交给聊天页（收起动画期间推入页面会被系统丢弃）。
    private func forward() {
        guard let item = controller.currentItem, let onForward = actions?.onForward else { return }
        onClose()
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4) { onForward(item) }
    }

    private func locate() {
        guard let item = controller.currentItem, let onLocate = actions?.onLocate else { return }
        onClose()
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4) { onLocate(item) }
    }
}

/// 媒体预览“更多”菜单项（纯逻辑，便于单测）。
enum MediaPreviewMoreMenu: Equatable {
    case save, copyImage, openExternal, locate, delete

    static func items(isReady: Bool, isImage: Bool, canLocate: Bool, canDelete: Bool) -> [MediaPreviewMoreMenu] {
        var items: [MediaPreviewMoreMenu] = []
        if isReady {
            items.append(.save)
            if isImage { items.append(.copyImage) }
            #if canImport(UIKit)
            items.append(.openExternal)
            #endif
        }
        if canLocate { items.append(.locate) }
        if canDelete { items.append(.delete) }
        return items
    }
}

private struct MediaPreviewPage: View {
    @Environment(\.v4Theme) private var theme
    let item: MediaPreviewItem
    let state: MediaPreviewPageState
    let onRetry: () -> Void
    let onZoomChanged: (Bool) -> Void
    let onTap: () -> Void
    let isCurrent: Bool

    var body: some View {
        ZStack {
            switch state {
            case .loading:
                VStack(spacing: 12) {
                    ProgressView().progressViewStyle(CircularProgressViewStyle(tint: .white))
                    Text(verbatim: RedCodeL10n.string("caching_attachment"))
                        .font(theme.font(.md))
                        .foregroundColor(.white)
                }
                .contentShape(Rectangle())
                .onTapGesture(perform: onTap)
            case .failed(let message):
                VStack(spacing: 12) {
                    Image(systemName: "exclamationmark.triangle")
                        .font(.system(size: 32))
                        .foregroundColor(Color.white.opacity(0.7))
                    Text(verbatim: message)
                        .font(theme.font(.md))
                        .foregroundColor(.white)
                        .multilineTextAlignment(.center)
                        .padding(.horizontal, 32)
                    V4Button(RedCodeL10n.string("retry"), icon: "refresh", kind: .ghost, action: onRetry)
                        .frame(width: 140)
                        .accessibilityIdentifier("media.preview.retry")
                }
            case .ready(let url):
                switch item.kind {
                case .image:
                    ImagePreviewPage(url: url, name: item.attachment.name, onZoomChanged: onZoomChanged, onTap: onTap)
                case .video:
                    VideoPreviewPage(url: url, isCurrent: isCurrent)
                }
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }
}

private struct ImagePreviewPage: View {
    @Environment(\.v4Theme) private var theme
    let url: URL
    let name: String?
    let onZoomChanged: (Bool) -> Void
    let onTap: () -> Void

    var body: some View {
        #if canImport(UIKit)
        if let image = UIImage(contentsOfFile: url.path) {
            ZoomableImageView(image: image, onZoomChanged: onZoomChanged, onSingleTap: onTap)
                .ignoresSafeArea()
                .accessibilityLabel(Text(verbatim: name ?? ""))
        } else {
            undecodable
        }
        #else
        if let image = platformImage(from: url) {
            image.resizable().scaledToFit().onTapGesture(perform: onTap)
        } else {
            undecodable
        }
        #endif
    }

    private var undecodable: some View {
        VStack(spacing: 8) {
            Image(systemName: "photo")
                .font(.system(size: 44))
                .foregroundColor(Color.white.opacity(0.7))
            Text(verbatim: name ?? "")
                .font(theme.font(.md))
                .foregroundColor(.white)
        }
        .onTapGesture(perform: onTap)
    }
}

/// 视频页：原生 AVKit 控件（播放/暂停/进度/静音），打开即播放，翻走或关闭即暂停；解码失败显示“视频无法播放”。
@MainActor
private final class VideoPageModel: ObservableObject {
    let player: AVPlayer
    @Published var failed = false
    private var cancellable: AnyCancellable?

    init(url: URL) {
        let item = AVPlayerItem(url: url)
        player = AVPlayer(playerItem: item)
        cancellable = item.publisher(for: \.status)
            .receive(on: DispatchQueue.main)
            .sink { [weak self] status in
                if status == .failed { self?.failed = true }
            }
    }

    deinit { player.pause() }
}

private struct VideoPreviewPage: View {
    @Environment(\.v4Theme) private var theme
    @StateObject private var model: VideoPageModel
    let isCurrent: Bool

    init(url: URL, isCurrent: Bool) {
        _model = StateObject(wrappedValue: VideoPageModel(url: url))
        self.isCurrent = isCurrent
    }

    var body: some View {
        ZStack {
            VideoPlayer(player: model.player)
                // 避免 iOS 15 下视频控制条落入状态栏、Home 指示条或顶部关闭/更多按钮下方。
                .safeAreaInset(edge: .top, spacing: 0) { Color.clear.frame(height: 56) }
                .safeAreaInset(edge: .bottom, spacing: 0) { Color.clear.frame(height: 28) }
            if model.failed {
                Text(verbatim: RedCodeL10n.string("video_unplayable"))
                    .font(theme.font(.md))
                    .foregroundColor(.white)
                    .padding(16)
                    .background(Color.black.opacity(0.6))
                    .clipShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
            }
        }
        .onAppear { if isCurrent { model.player.play() } }
        .onChange(of: isCurrent) { current in
            if current { model.player.play() } else { model.player.pause() }
        }
        .onDisappear { model.player.pause() }
    }
}

#if canImport(UIKit)
/// UIScrollView 承载的缩放图片：捏合缩放（1...4x）、双击切换 2.5x、放大后拖动平移；
/// 单击回调（未放大时用于关闭，放大时还原）。UIScrollView 自带边界约束，等价于 Android 的 `clampPan`。
struct ZoomableImageView: UIViewRepresentable {
    let image: UIImage
    let onZoomChanged: (Bool) -> Void
    let onSingleTap: () -> Void

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    final class ZoomScrollView: UIScrollView {
        var onLayout: (() -> Void)?
        private var lastBoundsSize: CGSize = .zero

        override func layoutSubviews() {
            super.layoutSubviews()
            if bounds.size != lastBoundsSize {
                lastBoundsSize = bounds.size
                onLayout?()
            }
        }
    }

    func makeUIView(context: Context) -> ZoomScrollView {
        let scrollView = ZoomScrollView()
        scrollView.delegate = context.coordinator
        scrollView.minimumZoomScale = 1
        scrollView.maximumZoomScale = MediaZoomMath.maxZoom
        scrollView.showsVerticalScrollIndicator = false
        scrollView.showsHorizontalScrollIndicator = false
        scrollView.bouncesZoom = true
        scrollView.backgroundColor = .clear
        scrollView.contentInsetAdjustmentBehavior = .never
        scrollView.onLayout = { [weak coordinator = context.coordinator] in
            coordinator?.layoutImage()
        }

        let imageView = UIImageView(image: image)
        imageView.contentMode = .scaleAspectFit
        imageView.isUserInteractionEnabled = true
        scrollView.addSubview(imageView)
        context.coordinator.imageView = imageView
        context.coordinator.scrollView = scrollView

        let doubleTap = UITapGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.handleDoubleTap(_:)))
        doubleTap.numberOfTapsRequired = 2
        let singleTap = UITapGestureRecognizer(target: context.coordinator, action: #selector(Coordinator.handleSingleTap(_:)))
        singleTap.require(toFail: doubleTap)
        scrollView.addGestureRecognizer(doubleTap)
        scrollView.addGestureRecognizer(singleTap)
        return scrollView
    }

    func updateUIView(_ scrollView: ZoomScrollView, context: Context) {
        context.coordinator.parent = self
        if context.coordinator.imageView?.image !== image {
            context.coordinator.imageView?.image = image
            scrollView.zoomScale = 1
            context.coordinator.resetZoomState()
        }
        context.coordinator.layoutImage()
    }

    final class Coordinator: NSObject, UIScrollViewDelegate {
        var parent: ZoomableImageView
        weak var imageView: UIImageView?
        weak var scrollView: UIScrollView?
        private var lastZoomed = false

        init(_ parent: ZoomableImageView) { self.parent = parent }

        func resetZoomState() {
            guard lastZoomed else { return }
            lastZoomed = false
            let callback = parent.onZoomChanged
            DispatchQueue.main.async {
                callback(false)
            }
        }

        func layoutImage() {
            guard let scrollView, let imageView, scrollView.zoomScale == 1,
                  scrollView.bounds.width > 0, scrollView.bounds.height > 0 else { return }
            if imageView.frame != scrollView.bounds {
                imageView.frame = scrollView.bounds
            }
            if scrollView.contentSize != scrollView.bounds.size {
                scrollView.contentSize = scrollView.bounds.size
            }
        }

        func viewForZooming(in scrollView: UIScrollView) -> UIView? { imageView }

        func scrollViewDidZoom(_ scrollView: UIScrollView) {
            let zoomed = MediaZoomMath.isZoomed(scrollView.zoomScale)
            if zoomed != lastZoomed {
                lastZoomed = zoomed
                parent.onZoomChanged(zoomed)
            }
        }

        @objc func handleDoubleTap(_ gesture: UITapGestureRecognizer) {
            guard let scrollView else { return }
            let target = MediaZoomMath.doubleTapTarget(currentScale: scrollView.zoomScale)
            if target == 1 {
                scrollView.setZoomScale(1, animated: true)
            } else {
                let point = gesture.location(in: imageView)
                let size = scrollView.bounds.size
                let width = size.width / target
                let height = size.height / target
                scrollView.zoom(to: CGRect(x: point.x - width / 2, y: point.y - height / 2, width: width, height: height), animated: true)
            }
        }

        @objc func handleSingleTap(_ gesture: UITapGestureRecognizer) {
            guard let scrollView else { return }
            if MediaZoomMath.isZoomed(scrollView.zoomScale) {
                scrollView.setZoomScale(1, animated: true)
            } else {
                parent.onSingleTap()
            }
        }
    }
}

struct ActivityShareSheet: UIViewControllerRepresentable {
    let items: [Any]

    func makeUIViewController(context: Context) -> UIActivityViewController {
        UIActivityViewController(activityItems: items, applicationActivities: nil)
    }

    func updateUIViewController(_ controller: UIActivityViewController, context: Context) {}
}
#endif

public extension View {
    /// 全屏媒体预览入口：给 `request` 赋值即打开，`loader` 负责按附件解析本地文件（沿用现有签名下载 + 缓存）。
    func mediaPreviewCover(
        request: Binding<MediaPreviewRequest?>,
        loader: @escaping MediaPreviewController.Loader
    ) -> some View {
        modifier(MediaPreviewCoverModifier(request: request, loader: loader))
    }
}

private struct MediaPreviewCoverModifier: ViewModifier {
    @Binding var request: MediaPreviewRequest?
    let loader: MediaPreviewController.Loader
    /// 在这里读取再显式传入：全屏层不一定继承自定义环境值。
    @Environment(\.mediaPreviewActions) private var actions
    @Environment(\.v4Theme) private var theme

    func body(content: Content) -> some View {
        #if canImport(UIKit)
        content.fullScreenCover(item: $request) { value in
            MediaPreviewViewer(request: value, loader: loader, actions: actions, onClose: { request = nil })
                .v4Theme(theme)
        }
        #else
        content.sheet(item: $request) { value in
            MediaPreviewViewer(request: value, loader: loader, actions: actions, onClose: { request = nil })
                .v4Theme(theme)
        }
        #endif
    }
}
