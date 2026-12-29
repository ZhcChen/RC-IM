import XCTest
@testable import RedCodeFeatures

/// 021 FR-030：拖入条目的读取类型。
final class V4DropPlanTests: XCTestCase {
    func testMoviePreferredOverImage() {
        let plan = V4DropPlan.plan(registeredTypes: ["public.jpeg", "com.apple.quicktime-movie"], allowFiles: true)
        XCTAssertEqual(plan, V4DropPlan(typeIdentifier: "com.apple.quicktime-movie", kind: .video))
    }

    func testImage() {
        XCTAssertEqual(V4DropPlan.plan(registeredTypes: ["public.png"], allowFiles: false)?.kind, .image)
    }

    func testFilesOnlyWhenAllowed() {
        XCTAssertNil(V4DropPlan.plan(registeredTypes: ["com.adobe.pdf"], allowFiles: false), "相册路径不收普通文件")
        XCTAssertEqual(V4DropPlan.plan(registeredTypes: ["com.adobe.pdf"], allowFiles: true)?.kind, .file)
    }

    func testPlainTextSnippetOrLinkIsNotAFile() {
        XCTAssertNil(V4DropPlan.plan(registeredTypes: ["public.utf8-plain-text"], allowFiles: true))
        XCTAssertNil(V4DropPlan.plan(registeredTypes: ["public.url"], allowFiles: true))
    }

    func testNamedTextFileIsAFile() {
        let plan = V4DropPlan.plan(registeredTypes: ["public.plain-text"], allowFiles: true, hasFileName: true)
        XCTAssertEqual(plan?.kind, .file)
    }

    /// Safari / 富文本编辑器拖选文字常带网页归档、RTFD，排在纯文本前；没有文件名时不当文件。
    func testSelectedRichContentIsNotAFile() {
        XCTAssertNil(V4DropPlan.plan(registeredTypes: ["com.apple.webarchive", "public.utf8-plain-text"], allowFiles: true))
        XCTAssertNil(V4DropPlan.plan(registeredTypes: ["com.apple.flat-rtfd", "public.rtf"], allowFiles: true))
    }

    func testNamedWebArchiveFileIsAFile() {
        let plan = V4DropPlan.plan(registeredTypes: ["com.apple.webarchive"], allowFiles: true, hasFileName: true)
        XCTAssertEqual(plan?.kind, .file)
    }

    /// Safari 拖出的链接常带网页标题作名字，仍不当文件。
    func testNamedLinkIsNotAFile() {
        XCTAssertNil(V4DropPlan.plan(registeredTypes: ["public.url"], allowFiles: true, hasFileName: true))
        XCTAssertNil(V4DropPlan.plan(registeredTypes: ["public.url", "public.plain-text"], allowFiles: true, hasFileName: true))
    }

    func testDroppedFileName() {
        XCTAssertEqual(V4DropPlan.fileName("设计稿", ext: "png"), "设计稿.png")
        XCTAssertEqual(V4DropPlan.fileName("a.PNG", ext: "png"), "a.PNG")
        XCTAssertEqual(V4DropPlan.fileName("IMG_1.HEIC", ext: "jpeg"), "IMG_1.jpeg", "转码后替换扩展名")
        XCTAssertEqual(V4DropPlan.fileName("a.jpeg", ext: "jpg"), "a.jpeg", "同一格式别名保留原名")
        XCTAssertEqual(V4DropPlan.fileName("v1.2 final", ext: "mov"), "v1.2 final.mov", "非媒体扩展名照常追加")
    }

    func testUnsupportedWarningRules() {
        XCTAssertTrue(V4DropPlan.shouldWarnUnsupported(allowFiles: true, unsupportedCount: 1, hadSpecificError: false))
        XCTAssertFalse(V4DropPlan.shouldWarnUnsupported(allowFiles: true, unsupportedCount: 0, hadSpecificError: false), "全部支持不提示")
        XCTAssertFalse(V4DropPlan.shouldWarnUnsupported(allowFiles: true, unsupportedCount: 2, hadSpecificError: true), "已有具体错误不覆盖")
        XCTAssertFalse(V4DropPlan.shouldWarnUnsupported(allowFiles: false, unsupportedCount: 1, hadSpecificError: false), "相册选取不走拖放提示")
    }
}
