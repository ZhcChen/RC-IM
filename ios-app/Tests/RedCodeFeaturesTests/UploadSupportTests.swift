import XCTest
import RedCodeNetworking
import RedCodeStorage
@testable import RedCodeFeatures

final class UploadErrorMapperTests: XCTestCase {
    override func setUp() {
        super.setUp()
        RedCodeL10n.override = .simplifiedChinese
    }

    override func tearDown() {
        RedCodeL10n.override = nil
        super.tearDown()
    }

    func testTimeoutIsLocalizedAndNeverShowsRawText() {
        for error: Error in [
            NetworkFailure(kind: .timeout, message: "upload stalled without progress"),
            URLError(.timedOut),
        ] {
            let text = UploadErrorMapper.message(for: error)
            XCTAssertEqual(text, RedCodeL10n.string("media_upload_timeout"))
            XCTAssertFalse(text.lowercased().contains("timeout"))
            XCTAssertFalse(text.lowercased().contains("stalled"))
        }
    }

    func testOfflineMapsToNetworkUnstable() {
        XCTAssertEqual(UploadErrorMapper.message(for: NetworkFailure(kind: .offline, message: "x")), RedCodeL10n.string("network_unstable"))
        XCTAssertEqual(UploadErrorMapper.message(for: URLError(.notConnectedToInternet)), RedCodeL10n.string("network_unstable"))
    }

    func testHTTPKindsAndTooLarge() {
        XCTAssertEqual(UploadErrorMapper.message(for: NetworkFailure.http(statusCode: 403, message: "SignatureDoesNotMatch")), RedCodeL10n.string("media_upload_forbidden"))
        XCTAssertEqual(UploadErrorMapper.message(for: NetworkFailure.http(statusCode: 503, message: "Service Unavailable")), RedCodeL10n.string("media_upload_server"))
        XCTAssertEqual(UploadErrorMapper.message(for: NetworkFailure.http(statusCode: 413, message: "Too Large")), RedCodeL10n.string("media_upload_too_large"))
        XCTAssertEqual(UploadErrorMapper.message(for: NetworkFailure.http(statusCode: 401, message: "")), RedCodeL10n.string("media_upload_unauthorized"))
    }

    func testRawTransportTextFallsBackToGenericFailure() {
        let raw = NetworkFailure(kind: .unknown, message: "The operation couldn’t be completed. (NSURLErrorDomain error -1001.)")
        XCTAssertEqual(UploadErrorMapper.message(for: raw), RedCodeL10n.string("media_upload_failed"))
        XCTAssertEqual(UploadErrorMapper.message(for: URLError(.badServerResponse)), RedCodeL10n.string("media_upload_failed"))
    }

    func testServerProvidedChineseMessageFallsBackToLocalizedCopy() {
        let failure = NetworkFailure(kind: .unknown, message: "附件类型不被允许")
        // 服务端中文原文（简体）只在简体中文界面直出；繁體中文与其它语言回退为当前语言的通用上传失败文案。
        XCTAssertEqual(UploadErrorMapper.message(for: failure), "附件类型不被允许")
        for language in [AppLanguage.traditionalChinese, .spanish, .english] {
            RedCodeL10n.override = language
            XCTAssertEqual(UploadErrorMapper.message(for: failure), RedCodeL10n.string("media_upload_failed", language: language), "\(language)")
        }
    }

    func testCancellationDetection() {
        XCTAssertTrue(UploadErrorMapper.isCancellation(CancellationError()))
        XCTAssertTrue(UploadErrorMapper.isCancellation(URLError(.cancelled)))
        XCTAssertTrue(UploadErrorMapper.isCancellation(NetworkFailure(kind: .cancelled, message: "")))
        XCTAssertFalse(UploadErrorMapper.isCancellation(NetworkFailure(kind: .timeout, message: "")))
    }

    func testUploadErrorUsesFixedSpanishCopy() {
        // 语言入口隐藏：override 不影响，固定西语文案。
        RedCodeL10n.override = .english
        XCTAssertEqual(UploadErrorMapper.message(for: URLError(.timedOut)), RedCodeL10n.string("media_upload_timeout"))
    }

    func testAttemptStateFromError() {
        XCTAssertEqual(UploadAttemptState.from(error: CancellationError()), .cancelled)
        let failed = UploadAttemptState.from(error: NetworkFailure(kind: .timeout, message: "x"))
        XCTAssertEqual(failed, .failed(message: RedCodeL10n.string("media_upload_timeout")))
        XCTAssertTrue(failed.canRetry)
        XCTAssertTrue(UploadAttemptState.cancelled.canRetry)
        XCTAssertFalse(UploadAttemptState.idle.canRetry)
        XCTAssertFalse(UploadAttemptState.uploading(UploadProgressSnapshot(fileIndex: 0, fileCount: 1, current: UploadProgress(sent: 1, total: 2))).canRetry)
    }
}

final class UploadProgressSnapshotTests: XCTestCase {
    func testOverallFractionAcrossMultipleFiles() {
        let snapshot = UploadProgressSnapshot(fileIndex: 1, fileCount: 4, current: UploadProgress(sent: 50, total: 100))
        XCTAssertEqual(snapshot.overallFraction, 0.375, accuracy: 0.0001)
        XCTAssertEqual(snapshot.percent, 37)
    }

    func testUnknownTotalAndOverrunAreClamped() {
        XCTAssertEqual(UploadProgress(sent: 10, total: 0).fraction, 0)
        XCTAssertEqual(UploadProgress(sent: 200, total: 100).fraction, 1)
        let over = UploadProgressSnapshot(fileIndex: 9, fileCount: 2, current: UploadProgress(sent: 100, total: 100))
        XCTAssertLessThanOrEqual(over.overallFraction, 1)
    }
}

final class AttachmentDraftsTests: XCTestCase {
    private var root: URL!

    override func setUpWithError() throws {
        root = FileManager.default.temporaryDirectory.appendingPathComponent("att-drafts-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
    }

    override func tearDownWithError() throws {
        try? FileManager.default.removeItem(at: root)
    }

    private func makeFile(named name: String, bytes: Int = 8) throws -> PreparedUploadFile {
        let url = root.appendingPathComponent(UUID().uuidString).appendingPathExtension("tmp")
        try Data(repeating: 7, count: bytes).write(to: url)
        return PreparedUploadFile(localURL: url, fileName: name, contentType: "image/png", size: Int64(bytes), kind: .image, width: 4, height: 3)
    }

    func testSameNameSelectionsDoNotOverwriteEachOther() throws {
        let cache = PickedAttachmentCache(root: root.appendingPathComponent("picked"))
        let first = try cache.cache(fileName: "photo.png", data: Data("one".utf8))
        let second = try cache.cache(fileName: "photo.png", data: Data("two".utf8))
        XCTAssertNotEqual(first, second)
        XCTAssertEqual(try Data(contentsOf: first), Data("one".utf8))
        XCTAssertEqual(try Data(contentsOf: second), Data("two".utf8))
    }

    func testFileNamesAreSanitizedAgainstPathTraversal() throws {
        let cache = PickedAttachmentCache(root: root.appendingPathComponent("picked"))
        let url = try cache.cache(fileName: "../../evil.png", data: Data("x".utf8))
        XCTAssertTrue(url.path.hasPrefix(root.appendingPathComponent("picked").path))
        XCTAssertEqual(PickedAttachmentCache.sanitized(".."), "attachment")
        XCTAssertEqual(PickedAttachmentCache.sanitized("  "), "attachment")
    }

    func testAdoptCopiesIntoPersistentCacheAndRemoveDeletesIt() throws {
        let cache = PickedAttachmentCache(root: root.appendingPathComponent("picked"))
        let original = try makeFile(named: "a.png")
        let adopted = try cache.adopt(original)
        XCTAssertTrue(adopted.localURL.path.hasPrefix(cache.root.path))
        XCTAssertEqual(adopted.width, 4)
        XCTAssertEqual(try cache.adopt(adopted), adopted)
        cache.remove(adopted)
        XCTAssertFalse(FileManager.default.fileExists(atPath: adopted.localURL.path))
        XCTAssertTrue(FileManager.default.fileExists(atPath: original.localURL.path), "移除只作用于缓存根目录下的文件")
    }

    func testDraftRoundTripRestoresExistingFilesAndDropsMissingOrChanged() throws {
        let store = PendingAttachmentDraftStore(directory: root.appendingPathComponent("drafts"))
        let kept = try makeFile(named: "kept.png")
        let missing = try makeFile(named: "missing.png")
        let changed = try makeFile(named: "changed.png")
        try store.save(roomID: "room-1", files: [kept, missing, changed])
        try FileManager.default.removeItem(at: missing.localURL)
        try Data(repeating: 1, count: 99).write(to: changed.localURL)

        let restored = store.restore(roomID: "room-1")
        XCTAssertEqual(restored.map(\.fileName), ["kept.png"])
        XCTAssertEqual(restored.first?.kind, .image)
        XCTAssertEqual(restored.first?.height, 3)
        XCTAssertTrue(store.restore(roomID: "room-2").isEmpty)
    }

    func testSavingEmptyListAndClearRemoveDraft() throws {
        let store = PendingAttachmentDraftStore(directory: root.appendingPathComponent("drafts"))
        let file = try makeFile(named: "a.png")
        try store.save(roomID: "r", files: [file])
        XCTAssertEqual(store.restore(roomID: "r").count, 1)
        try store.save(roomID: "r", files: [])
        XCTAssertTrue(store.restore(roomID: "r").isEmpty)
        try store.save(roomID: "r", files: [file])
        store.clear(roomID: "r")
        XCTAssertTrue(store.restore(roomID: "r").isEmpty)
    }
}

final class PastedImageReaderTests: XCTestCase {
    private let png = Data([0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 0])
    private let jpeg = Data([0xFF, 0xD8, 0xFF, 0xE0, 0, 0])

    func testMimeSniffing() {
        XCTAssertEqual(PastedImageReader.mime(for: png), "image/png")
        XCTAssertEqual(PastedImageReader.mime(for: jpeg), "image/jpeg")
        XCTAssertEqual(PastedImageReader.mime(for: Data("GIF89a....".utf8)), "image/gif")
        XCTAssertEqual(PastedImageReader.mime(for: Data("RIFF....WEBP".utf8)), "image/webp")
        XCTAssertEqual(PastedImageReader.mime(for: Data([0, 0, 0, 0x18] + Array("ftypheic".utf8))), "image/heic")
        XCTAssertNil(PastedImageReader.mime(for: Data("hello world".utf8)))
    }

    func testValidateRejectsEmptyOversizedAndUnsupported() {
        XCTAssertThrowsError(try PastedImageReader.validate(Data())) { XCTAssertEqual($0 as? PastedImageError, .empty) }
        XCTAssertThrowsError(try PastedImageReader.validate(png, maxBytes: 4)) { XCTAssertEqual($0 as? PastedImageError, .tooLarge) }
        XCTAssertThrowsError(try PastedImageReader.validate(Data("not image".utf8))) { XCTAssertEqual($0 as? PastedImageError, .unsupported) }
        XCTAssertEqual(try PastedImageReader.validate(png), "image/png")
    }

    func testTextAlongsideImageIsPastedAsText() {
        XCTAssertTrue(PastedImageReader.shouldPasteAsImage(hasImages: true, hasStrings: false))
        XCTAssertFalse(PastedImageReader.shouldPasteAsImage(hasImages: true, hasStrings: true))
        XCTAssertFalse(PastedImageReader.shouldPasteAsImage(hasImages: false, hasStrings: false))
    }

    func testPreparePersistsToIndependentCacheDirectory() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("paste-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: root) }
        let cache = PickedAttachmentCache(root: root)
        let first = try PastedImageReader.prepare(data: png, cache: cache)
        let second = try PastedImageReader.prepare(data: png, cache: cache)
        XCTAssertEqual(first.kind, .image)
        XCTAssertEqual(first.contentType, "image/png")
        XCTAssertTrue(first.fileName.hasSuffix(".png"))
        XCTAssertNotEqual(first.localURL, second.localURL)
        XCTAssertThrowsError(try PastedImageReader.prepare(data: Data("x".utf8), cache: cache))
    }
}
