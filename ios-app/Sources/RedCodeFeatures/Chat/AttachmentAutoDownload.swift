import Foundation
#if canImport(Network)
import Network
#endif
import RedCodeNetworking

/// 019 FR-031：聊天气泡出现时是否自动下载附件原文件（缩略图始终加载，不受矩阵影响）。
///
/// 规则（对齐 Android `ChatDetailScreen` 的自动下载）：
/// - “自动下载媒体”总开关关闭（或矩阵全关时被同步关闭）→ 不下载；
/// - 贴纸：有缩略图只用缩略图，无缩略图时随总开关下载（贴纸很小，不进矩阵）；
/// - 不在会话气泡里（`chat == nil`，如聊天资料页媒体网格）→ 保持旧行为：仅无缩略图的图片随总开关下载；
/// - 离线 / 网络未知（含冷启动时网络监听首个回调之前）→ 不下载；
/// - 文件 / 视频大小未知 → 不自动下载（下载整块进内存，未知大小不冒险，点击仍可下载）；
/// - 否则按矩阵“网络类型 × 会话类型 × 媒体类型”与文件 / 视频大小上限（`AutoDownloadPolicy.shouldAutoDownload`）。
public enum AttachmentAutoDownloadDecision {
    public static func shouldDownloadOriginal(
        partType: ChatMessageType,
        size: Int64?,
        hasThumbnail: Bool,
        isSticker: Bool,
        chat: AutoDownloadChatKind?,
        network: AutoDownloadNetwork?,
        policy: AutoDownloadPolicy,
        masterEnabled: Bool
    ) -> Bool {
        guard masterEnabled else { return false }
        if isSticker { return !hasThumbnail }
        guard let chat else { return partType == .image && !hasThumbnail }
        guard let network, let media = AutoDownloadMedia.from(partType: partType) else { return false }
        if size == nil, media == .file || media == .video { return false }
        return policy.shouldAutoDownload(network: network, chat: chat, media: media, size: size)
    }
}

extension AutoDownloadNetwork {
    /// 网络路径归类：不可用 → nil；计费（蜂窝、个人热点）、低数据模式（`isConstrained`）或走蜂窝接口
    /// → 移动网络；其它可用网络 → Wi‑Fi。
    public static func classify(
        satisfied: Bool,
        isExpensive: Bool,
        isConstrained: Bool = false,
        usesCellular: Bool
    ) -> AutoDownloadNetwork? {
        guard satisfied else { return nil }
        return isExpensive || isConstrained || usesCellular ? .cellular : .wifi
    }
}

/// 当前网络类型（供自动下载判断）；网络切换时发布新值，气泡据此重新判断（蜂窝 → Wi‑Fi 后补下）。
/// 生产初值为 nil（未知不下载），等 `NWPathMonitor` 首个回调后才按真实网络判断，避免冷启动时蜂窝网按 Wi‑Fi 规则下载。
@MainActor
public final class AutoDownloadNetworkStatus: ObservableObject {
    public static let shared = AutoDownloadNetworkStatus()

    @Published public private(set) var current: AutoDownloadNetwork?

    #if canImport(Network)
    private let monitor: NWPathMonitor?
    #endif

    /// `startMonitoring: false` 供测试注入固定值。
    public init(initial: AutoDownloadNetwork? = nil, startMonitoring: Bool = true) {
        current = initial
        #if canImport(Network)
        if startMonitoring {
            let monitor = NWPathMonitor()
            self.monitor = monitor
            // 回调直接在主队列：按主 actor 隔离同步更新，不再经 Task 跳转。
            monitor.pathUpdateHandler = { [weak self] path in
                let network = AutoDownloadNetwork.classify(
                    satisfied: path.status == .satisfied,
                    isExpensive: path.isExpensive,
                    isConstrained: path.isConstrained,
                    usesCellular: path.usesInterfaceType(.cellular)
                )
                MainActor.assumeIsolated { self?.update(network) }
            }
            monitor.start(queue: .main)
        } else {
            monitor = nil
        }
        #endif
    }

    deinit {
        #if canImport(Network)
        monitor?.cancel()
        #endif
    }

    /// 测试与路径回调共用：更新当前网络类型（相同值不重复发布）。
    public func update(_ network: AutoDownloadNetwork?) {
        if current != network { current = network }
    }
}

/// 气泡附件的加载状态与判断（`AttachmentContentView` 的 `.task` 逻辑抽出，便于单测）。
struct AttachmentLoadState: Equatable {
    /// 当前状态对应的附件标识（key|thumbnailKey）。
    private(set) var attachmentID: String?
    var cachedFileURL: URL?
    var thumbnailURL: URL?
    var thumbnailError: String?

    /// 进入一次加载：附件换了才清空已下载原文件与缩略图；同一附件因网络 / 矩阵变化重跑时保留。
    /// 返回是否清空了状态。
    @discardableResult
    mutating func begin(attachmentID: String) -> Bool {
        guard self.attachmentID != attachmentID else { return false }
        self.attachmentID = attachmentID
        cachedFileURL = nil
        thumbnailURL = nil
        thumbnailError = nil
        return true
    }

    func needsThumbnail(hasThumbnailKey: Bool) -> Bool {
        hasThumbnailKey && thumbnailURL == nil
    }

    /// 自动下载判断为真且还没有原文件时预取。
    func needsOriginal(shouldAutoDownload: Bool) -> Bool {
        shouldAutoDownload && cachedFileURL == nil
    }

    /// 不自动下载、还没有原文件也没有缩略图时，显示点击下载的占位（文件行同样提示）。
    static func isDownloadBlocked(hasThumbnailKey: Bool, shouldAutoDownload: Bool, hasCachedFile: Bool) -> Bool {
        !hasThumbnailKey && !shouldAutoDownload && !hasCachedFile
    }

    /// 下载失败是否提示：任务被取消（网络切换、气泡离屏）不提示。
    static func shouldReport(_ error: Error, taskCancelled: Bool) -> Bool {
        !taskCancelled && !(error is CancellationError)
    }
}

/// 自动下载矩阵的进程内共享副本：设置页改动后气泡立即按新矩阵判断（存储仍是 `AutoDownloadPolicyStore`）。
@MainActor
public final class AutoDownloadPolicyState: ObservableObject {
    public static let shared = AutoDownloadPolicyState()

    @Published public private(set) var policy: AutoDownloadPolicy

    public init(store: AutoDownloadPolicyStore = AutoDownloadPolicyStore()) {
        policy = store.load()
    }

    public func update(_ policy: AutoDownloadPolicy) {
        if self.policy != policy { self.policy = policy }
    }
}
