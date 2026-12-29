import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

public struct ImageCompressionOptions: Equatable, Sendable {
    /// 长边上限（像素）。
    public var maxLongEdge: Int
    /// JPEG 质量 0...1。
    public var jpegQuality: Double

    public init(maxLongEdge: Int = 1600, jpegQuality: Double = 0.82) {
        self.maxLongEdge = maxLongEdge
        self.jpegQuality = jpegQuality
    }

    public static let `default` = ImageCompressionOptions()
}

/// 发送前图片压缩（对应 Telegram 的“压缩发送”）：
/// - 长边缩到 `maxLongEdge` 以内，保持宽高比，不放大；
/// - EXIF 方向烘焙进像素（输出不再带方向标记，同时丢弃 EXIF/GPS 等元数据）；
/// - 带透明通道的图片输出 PNG，其余输出 JPEG（HEIC/HEIF 一律转 JPEG）；
/// - GIF 与多帧动图（动图 WebP/APNG）原样返回；
/// - 用 ImageIO 缩略图下采样解码，不会把全尺寸位图载入内存；任何失败都回退原文件。
public enum ImageCompressor {
    /// 缩放后的长边：`min(原长边, maxLongEdge)`，永不放大。
    public static func targetLongEdge(width: Int, height: Int, maxLongEdge: Int) -> Int {
        max(1, min(max(width, height), maxLongEdge))
    }

    /// 同步压缩（会做解码/编码，调用方应放到后台队列，或使用 `compressInBackground`）。
    /// 返回值的 `localURL` 与入参相同表示未压缩（跳过或回退）。
    public static func compress(
        _ file: PreparedUploadFile,
        options: ImageCompressionOptions = .default,
        outputDirectory: URL = FileManager.default.temporaryDirectory
    ) -> PreparedUploadFile {
        guard file.kind == .image else { return file }
        let mime = file.contentType.lowercased()
        if mime == "image/gif" { return file }
        guard let source = CGImageSourceCreateWithURL(file.localURL as CFURL, nil),
              CGImageSourceGetCount(source) > 0 else { return file }
        // 多帧（动图 WebP/APNG 等）不压缩；HEIC 序列取首帧属于静态照片，仍走压缩。
        let isHEIF = mime == "image/heic" || mime == "image/heif"
        if CGImageSourceGetCount(source) > 1, !isHEIF { return file }
        guard let properties = CGImageSourceCopyPropertiesAtIndex(source, 0, nil) as? [CFString: Any],
              let rawWidth = (properties[kCGImagePropertyPixelWidth] as? NSNumber)?.intValue,
              let rawHeight = (properties[kCGImagePropertyPixelHeight] as? NSNumber)?.intValue,
              rawWidth > 0, rawHeight > 0 else { return file }

        let target = targetLongEdge(width: rawWidth, height: rawHeight, maxLongEdge: options.maxLongEdge)
        guard let image = CGImageSourceCreateThumbnailAtIndex(source, 0, [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceShouldCacheImmediately: true,
            kCGImageSourceThumbnailMaxPixelSize: target,
        ] as CFDictionary) else { return file }

        let keepsAlpha = hasAlpha(image)
        let outputType: UTType = keepsAlpha ? .png : .jpeg
        let outputMime = keepsAlpha ? "image/png" : "image/jpeg"
        let directory = outputDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
        let outputName = renamed(file.fileName, extension: keepsAlpha ? "png" : "jpg")
        let outputURL = directory.appendingPathComponent(outputName)
        do {
            try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
            guard let destination = CGImageDestinationCreateWithURL(outputURL as CFURL, outputType.identifier as CFString, 1, nil) else {
                try? FileManager.default.removeItem(at: directory)
                return file
            }
            var destinationOptions: [CFString: Any] = [:]
            if !keepsAlpha { destinationOptions[kCGImageDestinationLossyCompressionQuality] = options.jpegQuality }
            CGImageDestinationAddImage(destination, image, destinationOptions as CFDictionary)
            guard CGImageDestinationFinalize(destination) else {
                try? FileManager.default.removeItem(at: directory)
                return file
            }
            let prepared = try MediaUploadPreparer.prepareFile(
                at: outputURL,
                kind: .image,
                fileName: outputName,
                contentType: outputMime,
                width: image.width,
                height: image.height
            )
            // 未缩放且重编码后不更小的 JPEG/PNG/WebP 保留原文件；做过缩放（长边不超限）、HEIC/HEIF（兼容性转 JPEG）始终采用新文件。
            if prepared.size >= file.size, !isHEIF, target >= max(rawWidth, rawHeight) {
                try? FileManager.default.removeItem(at: directory)
                return file
            }
            return prepared
        } catch {
            try? FileManager.default.removeItem(at: directory)
            return file
        }
    }

    /// 后台队列压缩（不阻塞主线程）。
    public static func compressInBackground(
        _ file: PreparedUploadFile,
        options: ImageCompressionOptions = .default,
        outputDirectory: URL = FileManager.default.temporaryDirectory
    ) async -> PreparedUploadFile {
        await Task.detached(priority: .userInitiated) {
            compress(file, options: options, outputDirectory: outputDirectory)
        }.value
    }

    private static func hasAlpha(_ image: CGImage) -> Bool {
        switch image.alphaInfo {
        case .first, .last, .premultipliedFirst, .premultipliedLast, .alphaOnly: true
        case .none, .noneSkipFirst, .noneSkipLast: false
        @unknown default: false
        }
    }

    private static func renamed(_ fileName: String, extension ext: String) -> String {
        let base = (fileName as NSString).deletingPathExtension
        return (base.isEmpty ? "image" : base) + "." + ext
    }
}
