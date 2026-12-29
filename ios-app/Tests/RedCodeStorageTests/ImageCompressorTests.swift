import XCTest
import CoreGraphics
import ImageIO
import UniformTypeIdentifiers
@testable import RedCodeStorage

final class ImageCompressorTests: XCTestCase {
    private var root: URL!

    override func setUpWithError() throws {
        root = FileManager.default.temporaryDirectory.appendingPathComponent("compress-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
    }

    override func tearDownWithError() throws {
        try? FileManager.default.removeItem(at: root)
    }

    /// 生成带噪声的位图（让 PNG 体积足够大，压缩后才有明显差异）。
    private func makeImage(width: Int, height: Int, alpha: Bool = false, noisy: Bool = true) throws -> CGImage {
        let info = alpha ? CGImageAlphaInfo.premultipliedLast.rawValue : CGImageAlphaInfo.noneSkipLast.rawValue
        let context = try XCTUnwrap(CGContext(
            data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0,
            space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: info
        ))
        context.setFillColor(CGColor(red: 0.2, green: 0.5, blue: 0.8, alpha: alpha ? 0.5 : 1))
        context.fill(CGRect(x: 0, y: 0, width: width, height: height))
        if noisy, let data = context.data {
            // 逐像素随机噪声（类似照片的高熵内容），PNG 体积大、JPEG 明显更小。
            let stride = context.bytesPerRow
            let bytes = data.bindMemory(to: UInt8.self, capacity: stride * height)
            var generator = SystemRandomNumberGenerator()
            let colorMax: UInt8 = alpha ? 128 : 255
            for row in 0..<height {
                for pixel in 0..<width {
                    let base = row * stride + pixel * 4
                    bytes[base] = .random(in: 0...colorMax, using: &generator)
                    bytes[base + 1] = .random(in: 0...colorMax, using: &generator)
                    bytes[base + 2] = .random(in: 0...colorMax, using: &generator)
                    bytes[base + 3] = alpha ? 128 : 255
                }
            }
        }
        return try XCTUnwrap(context.makeImage())
    }

    private func write(
        _ image: CGImage, type: UTType, name: String, orientation: Int? = nil, quality: Double? = nil
    ) throws -> PreparedUploadFile {
        let url = root.appendingPathComponent(name)
        let destination = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, type.identifier as CFString, 1, nil))
        var options: [CFString: Any] = [:]
        if let orientation { options[kCGImagePropertyOrientation] = orientation }
        if let quality { options[kCGImageDestinationLossyCompressionQuality] = quality }
        CGImageDestinationAddImage(destination, image, options as CFDictionary)
        XCTAssertTrue(CGImageDestinationFinalize(destination))
        return try MediaUploadPreparer.prepareFile(at: url, kind: .image)
    }

    private func pixelSize(_ url: URL) throws -> (Int, Int) {
        let source = try XCTUnwrap(CGImageSourceCreateWithURL(url as CFURL, nil))
        let props = try XCTUnwrap(CGImageSourceCopyPropertiesAtIndex(source, 0, nil) as? [CFString: Any])
        return (
            try XCTUnwrap((props[kCGImagePropertyPixelWidth] as? NSNumber)?.intValue),
            try XCTUnwrap((props[kCGImagePropertyPixelHeight] as? NSNumber)?.intValue)
        )
    }

    func testTargetLongEdgeScalesDownKeepsRatioAndNeverUpscales() {
        XCTAssertEqual(ImageCompressor.targetLongEdge(width: 4000, height: 3000, maxLongEdge: 1600), 1600)
        XCTAssertEqual(ImageCompressor.targetLongEdge(width: 3000, height: 4000, maxLongEdge: 1600), 1600)
        XCTAssertEqual(ImageCompressor.targetLongEdge(width: 800, height: 600, maxLongEdge: 1600), 800)
        XCTAssertEqual(ImageCompressor.targetLongEdge(width: 1600, height: 100, maxLongEdge: 1600), 1600)
        XCTAssertEqual(ImageCompressionOptions.default.maxLongEdge, 1600)
        XCTAssertEqual(ImageCompressionOptions.default.jpegQuality, 0.82, accuracy: 0.0001)
    }

    func testLargePhotoIsScaledToLongEdge1600AndEncodedAsSmallerJPEG() throws {
        let original = try write(makeImage(width: 2400, height: 1800), type: .png, name: "big.png")
        let result = ImageCompressor.compress(original, outputDirectory: root)

        XCTAssertNotEqual(result.localURL, original.localURL)
        XCTAssertEqual(result.contentType, "image/jpeg")
        XCTAssertTrue(result.fileName.hasSuffix(".jpg"))
        XCTAssertEqual(result.kind, .image)
        XCTAssertLessThan(result.size, original.size)
        let (width, height) = try pixelSize(result.localURL)
        XCTAssertEqual(max(width, height), 1600)
        XCTAssertEqual(Double(width) / Double(height), 2400.0 / 1800.0, accuracy: 0.01)
        XCTAssertEqual(result.width, width)
        XCTAssertEqual(result.height, height)
        // size/hash 取压缩后的数据
        XCTAssertEqual(result.size, Int64(try Data(contentsOf: result.localURL).count))
        XCTAssertEqual(result.hashValue, MediaUploadPreparer.sha256Hex(data: try Data(contentsOf: result.localURL)))
        XCTAssertNotEqual(result.hashValue, original.hashValue)
    }

    func testSmallImageIsNotUpscaled() throws {
        let original = try write(makeImage(width: 800, height: 600), type: .png, name: "small.png")
        let result = ImageCompressor.compress(original, outputDirectory: root)
        if result.localURL != original.localURL {
            let (width, height) = try pixelSize(result.localURL)
            XCTAssertEqual(max(width, height), 800)
            XCTAssertEqual(min(width, height), 600)
        }
        // 不论是否重编码，结果都不会比原图大。
        XCTAssertLessThanOrEqual(result.size, original.size)
    }

    func testExifOrientationIsBakedIntoPixels() throws {
        // 原始像素 600x300，EXIF 方向 6（顺时针 90 度）：显示尺寸 300x600。
        let original = try write(
            makeImage(width: 600, height: 300), type: .jpeg, name: "rot.jpg", orientation: 6, quality: 1.0
        )
        var options = ImageCompressionOptions.default
        options.maxLongEdge = 400
        let result = ImageCompressor.compress(original, options: options, outputDirectory: root)

        XCTAssertNotEqual(result.localURL, original.localURL)
        let (width, height) = try pixelSize(result.localURL)
        XCTAssertEqual(height, 400)
        XCTAssertEqual(width, 200)
        let source = try XCTUnwrap(CGImageSourceCreateWithURL(result.localURL as CFURL, nil))
        let props = try XCTUnwrap(CGImageSourceCopyPropertiesAtIndex(source, 0, nil) as? [CFString: Any])
        let orientation = (props[kCGImagePropertyOrientation] as? NSNumber)?.intValue ?? 1
        XCTAssertEqual(orientation, 1, "输出不应再带方向标记")
    }

    func testTransparentPNGStaysPNGButIsScaled() throws {
        let original = try write(makeImage(width: 2400, height: 1600, alpha: true), type: .png, name: "alpha.png")
        let result = ImageCompressor.compress(original, outputDirectory: root)

        XCTAssertEqual(result.contentType, "image/png")
        XCTAssertTrue(result.fileName.hasSuffix(".png"))
        let (width, height) = try pixelSize(result.localURL)
        XCTAssertEqual(max(width, height), 1600)
        let source = try XCTUnwrap(CGImageSourceCreateWithURL(result.localURL as CFURL, nil))
        let decoded = try XCTUnwrap(CGImageSourceCreateImageAtIndex(source, 0, nil))
        XCTAssertTrue([.first, .last, .premultipliedFirst, .premultipliedLast].contains(decoded.alphaInfo))
    }

    func testGIFIsSkipped() throws {
        let original = try write(makeImage(width: 2400, height: 1800), type: .gif, name: "anim.gif")
        let result = ImageCompressor.compress(original, outputDirectory: root)
        XCTAssertEqual(result, original)
        XCTAssertEqual(result.contentType, "image/gif")
    }

    func testUndecodableImageFallsBackToOriginal() throws {
        let url = root.appendingPathComponent("broken.jpg")
        try Data("not an image".utf8).write(to: url)
        let original = try MediaUploadPreparer.prepareFile(at: url, kind: .image)
        XCTAssertEqual(ImageCompressor.compress(original, outputDirectory: root), original)
    }

    func testNonImageKindIsReturnedUntouched() throws {
        let url = root.appendingPathComponent("doc.pdf")
        try Data("pdf".utf8).write(to: url)
        let original = try MediaUploadPreparer.prepareFile(at: url)
        XCTAssertEqual(original.kind, .file)
        XCTAssertEqual(ImageCompressor.compress(original, outputDirectory: root), original)
    }

    func testCompressInBackgroundMatchesSynchronousResult() async throws {
        let original = try write(makeImage(width: 2400, height: 1200), type: .png, name: "bg.png")
        let result = await ImageCompressor.compressInBackground(original, outputDirectory: root)
        XCTAssertEqual(result.contentType, "image/jpeg")
        XCTAssertEqual(try pixelSize(result.localURL).0, 1600)
    }
}

final class MimeTypeGuesserTests: XCTestCase {
    func testCommonExtensionsMapToExpectedMime() {
        let expected: [String: String] = [
            "jpg": "image/jpeg", "JPEG": "image/jpeg", "png": "image/png", "gif": "image/gif", "webp": "image/webp",
            "heic": "image/heic", "mp4": "video/mp4", "mov": "video/quicktime", "webm": "video/webm",
            "mkv": "video/x-matroska", "avi": "video/x-msvideo", "mp3": "audio/mpeg", "m4a": "audio/mp4",
            "aac": "audio/aac", "wav": "audio/wav", "ogg": "audio/ogg", "flac": "audio/flac",
            "pdf": "application/pdf", "doc": "application/msword",
            "docx": "application/vnd.openxmlformats-officedocument.wordprocessingml.document",
            "xls": "application/vnd.ms-excel",
            "xlsx": "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
            "ppt": "application/vnd.ms-powerpoint",
            "pptx": "application/vnd.openxmlformats-officedocument.presentationml.presentation",
            "txt": "text/plain", "csv": "text/csv", "zip": "application/zip", "rar": "application/vnd.rar",
            "7z": "application/x-7z-compressed", "gz": "application/gzip", "tar": "application/x-tar",
        ]
        for (ext, mime) in expected {
            XCTAssertEqual(MimeTypeGuesser.mimeType(forExtension: ext), mime, ext)
        }
        XCTAssertNil(MimeTypeGuesser.mimeType(forExtension: ""))
        XCTAssertEqual(MimeTypeGuesser.mimeType(forFileName: "noext"), "application/octet-stream")
    }

    func testResolveKeepsDeclaredMimeButGuessesWhenUnknown() {
        XCTAssertEqual(MimeTypeGuesser.resolve(declared: "image/png", fileName: "a.jpg"), "image/png")
        XCTAssertEqual(MimeTypeGuesser.resolve(declared: nil, fileName: "clip.MKV"), "video/x-matroska")
        XCTAssertEqual(MimeTypeGuesser.resolve(declared: "application/octet-stream", fileName: "a.7z"), "application/x-7z-compressed")
        XCTAssertEqual(MimeTypeGuesser.resolve(declared: "  ", fileName: "a.heic"), "image/heic")
    }

    func testPrepareFileGuessesMimeFromExtensionAndStreamsHash() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        let url = dir.appendingPathComponent("clip.mkv")
        // 超过一个读块（1 MiB）验证分块哈希与整体哈希一致。
        let data = Data((0..<(2 * 1_048_576 + 17)).map { UInt8($0 % 251) })
        try data.write(to: url)
        let prepared = try MediaUploadPreparer.prepareFile(at: url, contentType: "application/octet-stream")
        XCTAssertEqual(prepared.contentType, "video/x-matroska")
        XCTAssertEqual(prepared.kind, .video)
        XCTAssertEqual(prepared.hashValue, MediaUploadPreparer.sha256Hex(data: data))
    }
}
