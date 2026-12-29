import CoreGraphics
import Foundation
import Combine
import RedCodeNetworking

/// 预览条目：一条消息里的一张图片或一个视频。
public struct MediaPreviewItem: Equatable, Identifiable, Sendable {
    public enum Kind: Equatable, Sendable { case image, video }

    public let kind: Kind
    public let attachment: ChatMessageAttachment
    public let messageID: String
    public let senderName: String?
    public let date: Date?

    public var id: String { attachment.key }

    public init(kind: Kind, attachment: ChatMessageAttachment, messageID: String = "", senderName: String? = nil, date: Date? = nil) {
        self.kind = kind
        self.attachment = attachment
        self.messageID = messageID
        self.senderName = senderName
        self.date = date
    }
}

/// 一次预览请求：本会话可浏览的全部媒体 + 起始下标。
public struct MediaPreviewRequest: Equatable, Identifiable, Sendable {
    public let items: [MediaPreviewItem]
    public let initialIndex: Int
    public var id: String { "\(items.map(\.id).joined(separator: "|"))#\(initialIndex)" }

    public init(items: [MediaPreviewItem], initialIndex: Int) {
        self.items = items
        self.initialIndex = items.isEmpty ? 0 : min(max(0, initialIndex), items.count - 1)
    }

    /// 从会话消息构造：按消息顺序展开所有图片/视频分片；已删除消息跳过；起点按附件 key 定位。
    /// 找不到起点附件时返回只含该附件本身的请求（调用方单独传入 `fallback`）。
    /// `senderName` 解析每条消息的发送者显示名（群聊：好友备注 > 昵称 > 账号，V23-30）；缺省用消息原值。
    public static func make(
        from messages: [ChatMessage],
        selecting attachmentKey: String,
        fallback: MediaPreviewItem? = nil,
        senderName: (ChatMessage) -> String = { $0.senderName }
    ) -> MediaPreviewRequest? {
        var items: [MediaPreviewItem] = []
        for message in messages where !message.isDeleted {
            for part in message.parts.sorted(by: { $0.position < $1.position }) {
                guard let attachment = part.attachment else { continue }
                let kind: MediaPreviewItem.Kind
                switch part.partType {
                case .image: kind = .image
                case .video: kind = .video
                default: continue
                }
                items.append(MediaPreviewItem(
                    kind: kind, attachment: attachment, messageID: message.id,
                    senderName: senderName(message), date: message.timestamp
                ))
            }
        }
        if let index = items.firstIndex(where: { $0.attachment.key == attachmentKey }) {
            return MediaPreviewRequest(items: items, initialIndex: index)
        }
        if let fallback { return MediaPreviewRequest(items: [fallback], initialIndex: 0) }
        return nil
    }
}

/// 缩放/平移数学（对应 Android `maxPanOffset` / `clampPan` / 双击缩放）。
public enum MediaZoomMath {
    public static let maxZoom: CGFloat = 4
    public static let doubleTapZoom: CGFloat = 2.5
    /// 超过该倍数视为“已放大”（此时禁用翻页，单击还原）。
    public static let zoomedThreshold: CGFloat = 1.01

    public static func clampScale(_ scale: CGFloat) -> CGFloat {
        min(max(scale, 1), maxZoom)
    }

    public static func isZoomed(_ scale: CGFloat) -> Bool { scale > zoomedThreshold }

    /// 双击：已放大则还原为 1，否则放大到 `doubleTapZoom`。
    public static func doubleTapTarget(currentScale: CGFloat) -> CGFloat {
        isZoomed(currentScale) ? 1 : doubleTapZoom
    }

    /// 放大后允许的最大平移量（单侧）：缩放多出部分的一半。
    public static func maxPanOffset(viewport: CGFloat, scale: CGFloat) -> CGFloat {
        max(0, viewport * (scale - 1) / 2)
    }

    public static func clampPan(_ offset: CGPoint, viewport: CGSize, scale: CGFloat) -> CGPoint {
        let maxX = maxPanOffset(viewport: viewport.width, scale: scale)
        let maxY = maxPanOffset(viewport: viewport.height, scale: scale)
        return CGPoint(x: min(max(offset.x, -maxX), maxX), y: min(max(offset.y, -maxY), maxY))
    }
}

/// 播放时间：不足一小时 `mm:ss`，否则 `h:mm:ss`；负值按 0 处理。
public func formatPlaybackTime(milliseconds: Int) -> String {
    let totalSeconds = max(0, milliseconds) / 1_000
    let hours = totalSeconds / 3_600
    let minutes = (totalSeconds % 3_600) / 60
    let seconds = totalSeconds % 60
    return hours > 0
        ? String(format: "%d:%02d:%02d", hours, minutes, seconds)
        : String(format: "%02d:%02d", minutes, seconds)
}

/// 预览顶栏日期：`yyyy/MM/dd HH:mm`，数字格式不随语言变形。
public func formatPreviewDate(_ date: Date, timeZone: TimeZone = .current) -> String {
    let formatter = DateFormatter()
    formatter.locale = Locale(identifier: "en_US_POSIX")
    formatter.timeZone = timeZone
    formatter.dateFormat = "yyyy/MM/dd HH:mm"
    return formatter.string(from: date)
}

/// 单页加载状态。
public enum MediaPreviewPageState: Equatable, Sendable {
    case loading
    case ready(URL)
    case failed(String)
}

/// 预览控制器：每页独立加载（当前页 + 相邻页预取）、失败可重试，加载由外部闭包提供（沿用现有签名下载 + 缓存）。
@MainActor
public final class MediaPreviewController: ObservableObject {
    public typealias Loader = @MainActor (ChatMessageAttachment) async throws -> URL?

    public let request: MediaPreviewRequest
    @Published public private(set) var currentIndex: Int
    @Published public private(set) var pages: [String: MediaPreviewPageState] = [:]
    @Published public private(set) var isZoomed = false

    private let loader: Loader
    private var tasks: [String: Task<Void, Never>] = [:]

    public init(request: MediaPreviewRequest, loader: @escaping Loader) {
        self.request = request
        self.currentIndex = request.initialIndex
        self.loader = loader
    }

    public var currentItem: MediaPreviewItem? {
        request.items.indices.contains(currentIndex) ? request.items[currentIndex] : nil
    }

    /// 顶栏计数 “当前/总数”。
    public var counterText: String { "\(currentIndex + 1)/\(request.items.count)" }

    public func state(for item: MediaPreviewItem) -> MediaPreviewPageState {
        pages[item.id] ?? .loading
    }

    public func select(index: Int) {
        guard request.items.indices.contains(index) else { return }
        if currentIndex != index { isZoomed = false }
        currentIndex = index
        load(index: index)
        // 预取相邻页，翻页时尽量已就绪。
        for neighbor in [index - 1, index + 1] where request.items.indices.contains(neighbor) {
            load(index: neighbor)
        }
    }

    public func setZoomed(_ zoomed: Bool, forPage index: Int) {
        guard index == currentIndex else { return }
        isZoomed = zoomed
    }

    public func load(index: Int) {
        guard request.items.indices.contains(index) else { return }
        let item = request.items[index]
        if case .ready = pages[item.id] { return }
        guard tasks[item.id] == nil else { return }
        pages[item.id] = .loading
        let loader = self.loader
        tasks[item.id] = Task { [weak self] in
            do {
                if let url = try await loader(item.attachment) {
                    self?.finish(item.id, .ready(url))
                } else {
                    self?.finish(item.id, .failed(RedCodeL10n.string("media_preview_load_failed")))
                }
            } catch {
                if Task.isCancelled { return }
                self?.finish(item.id, .failed(RedCodeUserText.message(for: error)))
            }
        }
    }

    public func retry(index: Int) {
        guard request.items.indices.contains(index) else { return }
        let id = request.items[index].id
        tasks[id]?.cancel()
        tasks[id] = nil
        pages[id] = nil
        load(index: index)
    }

    public func cancelAll() {
        tasks.values.forEach { $0.cancel() }
        tasks = [:]
    }

    private func finish(_ id: String, _ state: MediaPreviewPageState) {
        tasks[id] = nil
        pages[id] = state
    }
}
