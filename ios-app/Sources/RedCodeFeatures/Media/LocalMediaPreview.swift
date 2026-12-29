import AVFoundation
import CoreGraphics
import Foundation
import ImageIO
import SwiftUI

/// 本地图片/视频首帧的缩略图（已按目标像素下采样，内存与原图大小无关）。
public final class LocalPreviewImage: @unchecked Sendable {
    public let image: CGImage
    public var pixelSize: CGSize { CGSize(width: image.width, height: image.height) }

    init(image: CGImage) { self.image = image }

    var cost: Int { image.width * image.height * 4 }
}

/// 上传中气泡的本地预览缓存：
/// - 图片用 ImageIO 直接对文件下采样（不把原图整张解码进内存）；
/// - 视频用 `AVAssetImageGenerator` 取首帧；
/// - 上传完成后用对象 key 做别名，服务端消息替换本地消息时同步命中缓存，气泡不闪烁、不重复加载。
public final class LocalMediaPreviewCache: @unchecked Sendable {
    public static let shared = LocalMediaPreviewCache()
    /// 220pt 气泡 @3x。
    public static let defaultMaxPixel = 660

    private let cache = NSCache<NSString, LocalPreviewImage>()

    public init(totalCostLimit: Int = 64 * 1_048_576, countLimit: Int = 256) {
        cache.totalCostLimit = totalCostLimit
        cache.countLimit = countLimit
    }

    public func removeAll() {
        cache.removeAllObjects()
    }

    @MainActor
    public static func handleMemoryWarning() {
        shared.removeAll()
        V4EmojiAssets.resetCache()
    }

    public func cached(forKey key: String) -> LocalPreviewImage? {
        cache.object(forKey: key as NSString)
    }

    public func cachedSwiftUIImage(forKey key: String) -> Image? {
        cached(forKey: key).map { Image(decorative: $0.image, scale: 1) }
    }

    public func alias(objectKey: String, to localKey: String) {
        guard let image = cached(forKey: localKey) else { return }
        cache.setObject(image, forKey: objectKey as NSString, cost: image.cost)
    }

    /// 加载（命中缓存直接返回）。解码在后台线程完成。
    public func load(fileURL: URL, cacheKey: String? = nil, isVideo: Bool = false, maxPixel: Int = defaultMaxPixel) async -> LocalPreviewImage? {
        let key = cacheKey ?? fileURL.absoluteString
        if let hit = cached(forKey: key) { return hit }
        let decoded = await Task.detached(priority: .userInitiated) { () -> LocalPreviewImage? in
            isVideo
                ? Self.decodeVideoFrame(url: fileURL, maxPixel: maxPixel)
                : Self.decodeImage(url: fileURL, maxPixel: maxPixel)
        }.value
        if let decoded { cache.setObject(decoded, forKey: key as NSString, cost: decoded.cost) }
        return decoded
    }

    /// 从内存字节后台降采样解码并写入缓存（链接预览封面等）。
    public func loadData(_ data: Data, cacheKey: String, maxPixel: Int = defaultMaxPixel) async -> LocalPreviewImage? {
        if let hit = cached(forKey: cacheKey) { return hit }
        let decoded = await Task.detached(priority: .userInitiated) { () -> LocalPreviewImage? in
            Self.decodeData(data, maxPixel: maxPixel)
        }.value
        if let decoded { cache.setObject(decoded, forKey: cacheKey as NSString, cost: decoded.cost) }
        return decoded
    }

    static func decodeData(_ data: Data, maxPixel: Int) -> LocalPreviewImage? {
        guard let source = CGImageSourceCreateWithData(data as CFData, [kCGImageSourceShouldCache: false] as CFDictionary),
              let image = CGImageSourceCreateThumbnailAtIndex(source, 0, [
                kCGImageSourceCreateThumbnailFromImageAlways: true,
                kCGImageSourceCreateThumbnailWithTransform: true,
                kCGImageSourceShouldCacheImmediately: true,
                kCGImageSourceThumbnailMaxPixelSize: maxPixel,
              ] as CFDictionary) else { return nil }
        return LocalPreviewImage(image: image)
    }

    static func decodeImage(url: URL, maxPixel: Int) -> LocalPreviewImage? {
        guard let source = CGImageSourceCreateWithURL(url as CFURL, [kCGImageSourceShouldCache: false] as CFDictionary),
              let image = CGImageSourceCreateThumbnailAtIndex(source, 0, [
                kCGImageSourceCreateThumbnailFromImageAlways: true,
                kCGImageSourceCreateThumbnailWithTransform: true,
                kCGImageSourceShouldCacheImmediately: true,
                kCGImageSourceThumbnailMaxPixelSize: maxPixel,
              ] as CFDictionary) else { return nil }
        return LocalPreviewImage(image: image)
    }

    static func decodeVideoFrame(url: URL, maxPixel: Int) -> LocalPreviewImage? {
        let generator = AVAssetImageGenerator(asset: AVURLAsset(url: url))
        generator.appliesPreferredTrackTransform = true
        generator.maximumSize = CGSize(width: maxPixel, height: maxPixel)
        // 少数视频 0 秒是黑帧：先取 0.1s，失败再取首帧。
        for seconds in [0.1, 0.0] {
            if let image = try? generator.copyCGImage(at: CMTime(seconds: seconds, preferredTimescale: 600), actualTime: nil) {
                return LocalPreviewImage(image: image)
            }
        }
        return nil
    }
}
