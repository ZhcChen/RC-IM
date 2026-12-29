import AVFoundation
import Foundation
import RedCodeCore
import ImageIO
import UniformTypeIdentifiers

/// 只生成预览字节，不创建持久临时文件；原附件始终保留。
public enum MediaThumbnailGenerator {
    public static let maximumDimension = 480
    public static let maximumBytes = 1_048_576

    public static func generate(for file: PreparedUploadFile) throws -> Data? {
        let image: CGImage
        switch file.kind {
        case .image:
            guard let source = CGImageSourceCreateWithURL(file.localURL as CFURL, nil),
                  let decoded = CGImageSourceCreateThumbnailAtIndex(source, 0, [
                    kCGImageSourceCreateThumbnailFromImageAlways: true,
                    kCGImageSourceCreateThumbnailWithTransform: true,
                    kCGImageSourceThumbnailMaxPixelSize: maximumDimension,
                    kCGImageSourceShouldCacheImmediately: true,
                  ] as CFDictionary) else { throw RedCodeError.storage("图片预览图无法生成") }
            image = decoded
        case .video:
            let generator = AVAssetImageGenerator(asset: AVURLAsset(url: file.localURL))
            generator.appliesPreferredTrackTransform = true
            generator.maximumSize = CGSize(width: maximumDimension, height: maximumDimension)
            image = try generator.copyCGImage(at: .zero, actualTime: nil)
        default:
            return nil
        }
        let output = NSMutableData()
        guard let destination = CGImageDestinationCreateWithData(output, UTType.jpeg.identifier as CFString, 1, nil) else { throw RedCodeError.storage("预览图编码器不可用") }
        CGImageDestinationAddImage(destination, image, [kCGImageDestinationLossyCompressionQuality: 0.7] as CFDictionary)
        guard CGImageDestinationFinalize(destination), output.length > 0, output.length <= maximumBytes else { throw RedCodeError.storage("预览图无法编码或大小超出限制") }
        return output as Data
    }
}
