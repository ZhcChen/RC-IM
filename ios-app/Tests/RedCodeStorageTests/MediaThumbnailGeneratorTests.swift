import XCTest
import CoreGraphics
import ImageIO
import UniformTypeIdentifiers
@testable import RedCodeStorage

final class MediaThumbnailGeneratorTests: XCTestCase {
    func testImageThumbnailDownsamplesAndEncodesJPEGWithoutChangingOriginal() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: root) }
        let url = root.appendingPathComponent("large.png")
        let context = try XCTUnwrap(CGContext(data: nil, width: 1600, height: 800, bitsPerComponent: 8, bytesPerRow: 0,
            space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue))
        context.setFillColor(CGColor(red: 0.2, green: 0.6, blue: 0.8, alpha: 1))
        context.fill(CGRect(x: 0, y: 0, width: 1600, height: 800))
        let image = try XCTUnwrap(context.makeImage())
        let destination = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil))
        CGImageDestinationAddImage(destination, image, nil)
        XCTAssertTrue(CGImageDestinationFinalize(destination))
        let original = try Data(contentsOf: url)
        let file = try MediaUploadPreparer.prepareFile(at: url)
        let thumbnail = try XCTUnwrap(MediaThumbnailGenerator.generate(for: file))
        let source = try XCTUnwrap(CGImageSourceCreateWithData(thumbnail as CFData, nil))
        let decoded = try XCTUnwrap(CGImageSourceCreateImageAtIndex(source, 0, nil))
        XCTAssertEqual(decoded.width, 480)
        XCTAssertEqual(decoded.height, 240)
        XCTAssertEqual(CGImageSourceGetType(source) as String?, UTType.jpeg.identifier)
        XCTAssertLessThanOrEqual(thumbnail.count, MediaThumbnailGenerator.maximumBytes)
        XCTAssertEqual(try Data(contentsOf: url), original)
        XCTAssertEqual(try FileManager.default.contentsOfDirectory(at: root, includingPropertiesForKeys: nil).count, 1)
    }

    func testVideoFirstFrameUsesRealVideoAndBoundedJPEG() throws {
        let repo = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        let url = repo.appendingPathComponent("desktop-flutter/assets/fixtures/sample-video.mp4")
        let file = try MediaUploadPreparer.prepareFile(at: url, kind: .video)
        let thumbnail = try XCTUnwrap(MediaThumbnailGenerator.generate(for: file))
        let source = try XCTUnwrap(CGImageSourceCreateWithData(thumbnail as CFData, nil))
        let image = try XCTUnwrap(CGImageSourceCreateImageAtIndex(source, 0, nil))
        XCTAssertGreaterThan(image.width, 0)
        XCTAssertLessThanOrEqual(max(image.width, image.height), 480)
        XCTAssertLessThanOrEqual(thumbnail.count, MediaThumbnailGenerator.maximumBytes)
    }

    func testNonMediaAndInvalidImageDoNotProduceThumbnail() throws {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try Data("plain".utf8).write(to: url)
        defer { try? FileManager.default.removeItem(at: url) }
        XCTAssertNil(try MediaThumbnailGenerator.generate(for: MediaUploadPreparer.prepareFile(at: url, kind: .file)))
        XCTAssertThrowsError(try MediaThumbnailGenerator.generate(for: MediaUploadPreparer.prepareFile(at: url, kind: .image)))
    }
}
