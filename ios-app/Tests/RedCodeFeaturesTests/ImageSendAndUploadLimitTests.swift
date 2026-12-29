import XCTest
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage
@testable import RedCodeFeatures

final class ImageSendAndUploadLimitTests: XCTestCase {
    private func file(_ name: String, size: Int64, kind: PreparedUploadKind = .image) -> PreparedUploadFile {
        PreparedUploadFile(
            localURL: URL(fileURLWithPath: "/tmp/\(name)"), fileName: name, contentType: "image/jpeg",
            size: size, kind: kind
        )
    }

    // MARK: RedCodeUserText

    func testServerFileSizeMessageWithNumberIsLocalizedWithLimit() {
        let text = RedCodeUserText.sanitize("文件大小超出限制，最大允许30MB")
        XCTAssertEqual(text, RedCodeL10n.format("media_upload_limit_file", 30))
        XCTAssertTrue(text.contains("30"))
        XCTAssertFalse(RedCodeUserText.containsCJK(RedCodeL10n.format("media_upload_limit_file", 30, language: .spanish)))
    }

    func testServerUnsupportedMimeMessageKeepsMimeInLocalizedText() {
        let text = RedCodeUserText.sanitize("不支持的文件类型: application/x-msdownload")
        XCTAssertEqual(text, RedCodeL10n.format("media_upload_mime_unsupported", "application/x-msdownload"))
        XCTAssertTrue(text.contains("application/x-msdownload"))
    }

    func testTotalAndCountTemplatesAreLocalized() {
        XCTAssertEqual(
            RedCodeUserText.sanitize("附件总大小超出限制，最大允许2048MB"),
            RedCodeL10n.format("media_upload_limit_total", 2048)
        )
        XCTAssertEqual(
            RedCodeUserText.sanitize("单条消息最多可发送 9 个附件"),
            RedCodeL10n.format("media_upload_limit_count", 9)
        )
    }

    func testNetworkFailureWith400ValidationMessageMapsThroughUploadErrorMapper() {
        let failure = NetworkFailure.http(statusCode: 400, message: "文件大小超出限制，最大允许30MB")
        XCTAssertEqual(UploadErrorMapper.message(for: failure), RedCodeL10n.format("media_upload_limit_file", 30))
        XCTAssertEqual(RedCodeUserText.message(for: failure), RedCodeL10n.format("media_upload_limit_file", 30))
        let server = NetworkFailure(kind: .server, message: "不支持的文件类型: video/x-foo")
        XCTAssertEqual(UploadErrorMapper.message(for: server), RedCodeL10n.format("media_upload_mime_unsupported", "video/x-foo"))
    }

    func testLocalPreflightViolationMessageContainsLimit() {
        let error = UploadPolicyViolationError(.fileTooLarge(partType: .image, maxMB: 30))
        XCTAssertEqual(RedCodeUserText.message(for: error), RedCodeL10n.format("media_upload_limit_file", 30))
        XCTAssertEqual(UploadErrorMapper.message(for: error), RedCodeL10n.format("media_upload_limit_file", 30))
        XCTAssertEqual(
            RedCodeUserText.message(for: UploadPolicyViolation.totalTooLarge(maxMB: 2048)),
            RedCodeL10n.format("media_upload_limit_total", 2048)
        )
    }

    func testUnrelatedChineseMessageStillFallsBackToGenericText() {
        let text = RedCodeUserText.sanitize("某个未收录的中文错误", fallbackKey: "error_generic")
        XCTAssertFalse(RedCodeUserText.containsCJK(text) && RedCodeL10n.effectiveLanguage != .simplifiedChinese)
    }

    // MARK: 原图 / 压缩版本切换

    func testVariantsSwitchBetweenCompressedAndOriginal() {
        let original = file("a.heic", size: 6_000_000)
        let compressed = file("a.jpg", size: 400_000)
        let doc = file("b.pdf", size: 10, kind: .file)
        var variants = ImageSendVariants()
        variants.register(original: original, compressed: compressed)

        let pending = [compressed, doc]
        XCTAssertTrue(variants.hasSwitchableImage(in: pending))
        XCTAssertEqual(variants.originalBytes(in: pending), 6_000_000)
        XCTAssertEqual(variants.resolve(pending, sendOriginal: true), [original, doc])
        XCTAssertEqual(variants.resolve([original, doc], sendOriginal: false), [compressed, doc])
    }

    func testVariantsIgnoreUncompressedAndPruneRemovedFiles() {
        let gif = file("a.gif", size: 100)
        var variants = ImageSendVariants()
        variants.register(original: gif, compressed: gif)
        XCTAssertFalse(variants.hasSwitchableImage(in: [gif]))

        let original = file("o.png", size: 9_000_000)
        let compressed = file("o.jpg", size: 300_000)
        variants.register(original: original, compressed: compressed)
        XCTAssertTrue(variants.pruned(keeping: [compressed]).hasSwitchableImage(in: [compressed]))
        XCTAssertFalse(variants.pruned(keeping: []).hasSwitchableImage(in: [compressed]))
    }

    func testOversizedOriginalsAreReportedAgainstImageLimit() {
        let big = file("big.heic", size: 101 * 1_048_576)
        let ok = file("ok.heic", size: 5 * 1_048_576)
        var variants = ImageSendVariants()
        variants.register(original: big, compressed: file("big.jpg", size: 500_000))
        variants.register(original: ok, compressed: file("ok.jpg", size: 400_000))
        let pending = [file("big.jpg", size: 500_000), file("ok.jpg", size: 400_000)]
        let over = variants.oversizedOriginals(in: pending, maxBytes: UploadPolicy.fallback.maxBytes(for: .image))
        XCTAssertEqual(over.map(\.fileName), ["big.heic"])
    }
}
