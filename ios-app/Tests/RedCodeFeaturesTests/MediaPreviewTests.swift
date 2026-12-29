import XCTest
import CoreGraphics
import RedCodeNetworking
@testable import RedCodeFeatures

private func message(_ id: String, sender: String = "Ann", deleted: Bool = false, parts: [ChatMessagePart]) -> ChatMessage {
    ChatMessage(
        id: id, roomID: "r", senderID: "u", senderName: sender, content: "",
        messageType: .mixed, timestamp: Date(timeIntervalSince1970: 1_700_000_000),
        isDeleted: deleted, parts: parts
    )
}

private func part(_ type: ChatMessageType, key: String, position: Int = 0) -> ChatMessagePart {
    ChatMessagePart(position: position, partType: type, attachment: ChatMessageAttachment(key: key))
}

final class MediaPreviewRequestTests: XCTestCase {
    func testCollectsImagesAndVideosInOrderSkippingOthersAndDeleted() {
        let messages = [
            message("m1", parts: [part(.image, key: "a"), part(.file, key: "doc")]),
            message("m2", deleted: true, parts: [part(.image, key: "gone")]),
            message("m3", parts: [part(.audio, key: "voice"), part(.video, key: "v1", position: 1), part(.image, key: "b", position: 0)]),
        ]
        let request = MediaPreviewRequest.make(from: messages, selecting: "v1")
        XCTAssertEqual(request?.items.map(\.id), ["a", "b", "v1"])
        XCTAssertEqual(request?.initialIndex, 2)
        XCTAssertEqual(request?.items[2].kind, .video)
        XCTAssertEqual(request?.items.first?.senderName, "Ann")
    }

    func testFallsBackToSingleItemWhenSelectionNotInMessages() {
        let fallback = MediaPreviewItem(kind: .image, attachment: ChatMessageAttachment(key: "solo"))
        let request = MediaPreviewRequest.make(from: [], selecting: "solo", fallback: fallback)
        XCTAssertEqual(request?.items.map(\.id), ["solo"])
        XCTAssertNil(MediaPreviewRequest.make(from: [], selecting: "x"))
    }

    func testInitialIndexIsClamped() {
        let item = MediaPreviewItem(kind: .image, attachment: ChatMessageAttachment(key: "a"))
        XCTAssertEqual(MediaPreviewRequest(items: [item], initialIndex: 9).initialIndex, 0)
        XCTAssertEqual(MediaPreviewRequest(items: [item], initialIndex: -3).initialIndex, 0)
    }
}

final class MediaZoomMathTests: XCTestCase {
    func testScaleClampAndZoomedThreshold() {
        XCTAssertEqual(MediaZoomMath.clampScale(0.4), 1)
        XCTAssertEqual(MediaZoomMath.clampScale(9), 4)
        XCTAssertFalse(MediaZoomMath.isZoomed(1.005))
        XCTAssertTrue(MediaZoomMath.isZoomed(1.2))
    }

    func testDoubleTapTogglesBetweenFitAndZoom() {
        XCTAssertEqual(MediaZoomMath.doubleTapTarget(currentScale: 1), 2.5)
        XCTAssertEqual(MediaZoomMath.doubleTapTarget(currentScale: 2.5), 1)
    }

    func testPanIsClampedToScaledOverflow() {
        XCTAssertEqual(MediaZoomMath.maxPanOffset(viewport: 400, scale: 1), 0)
        XCTAssertEqual(MediaZoomMath.maxPanOffset(viewport: 400, scale: 2), 200)
        let clamped = MediaZoomMath.clampPan(CGPoint(x: 999, y: -999), viewport: CGSize(width: 400, height: 800), scale: 2)
        XCTAssertEqual(clamped, CGPoint(x: 200, y: -400))
        XCTAssertEqual(MediaZoomMath.clampPan(CGPoint(x: 50, y: 10), viewport: CGSize(width: 400, height: 800), scale: 1), .zero)
    }

    func testPlaybackAndDateFormatting() {
        XCTAssertEqual(formatPlaybackTime(milliseconds: 0), "00:00")
        XCTAssertEqual(formatPlaybackTime(milliseconds: 65_000), "01:05")
        XCTAssertEqual(formatPlaybackTime(milliseconds: 3_725_000), "1:02:05")
        XCTAssertEqual(formatPlaybackTime(milliseconds: -5), "00:00")
        let utc = TimeZone(secondsFromGMT: 0)!
        XCTAssertEqual(formatPreviewDate(Date(timeIntervalSince1970: 1_700_000_000), timeZone: utc), "2023/11/14 22:13")
    }
}

@MainActor
final class MediaPreviewControllerTests: XCTestCase {
    private func request(_ keys: [String], index: Int = 0) -> MediaPreviewRequest {
        MediaPreviewRequest(
            items: keys.map { MediaPreviewItem(kind: .image, attachment: ChatMessageAttachment(key: $0)) },
            initialIndex: index
        )
    }

    private func waitUntil(_ condition: @MainActor () -> Bool, file: StaticString = #filePath, line: UInt = #line) async {
        for _ in 0..<200 {
            if condition() { return }
            try? await Task.sleep(nanoseconds: 5_000_000)
        }
        XCTFail("condition not met", file: file, line: line)
    }

    func testSelectLoadsCurrentAndPrefetchesNeighbours() async {
        var requested: [String] = []
        let controller = MediaPreviewController(request: request(["a", "b", "c", "d"], index: 1)) { attachment in
            requested.append(attachment.key)
            return URL(fileURLWithPath: "/tmp/\(attachment.key)")
        }
        controller.select(index: 1)
        await waitUntil { requested.count == 3 }
        XCTAssertEqual(Set(requested), ["a", "b", "c"])
        XCTAssertEqual(controller.state(for: controller.request.items[1]), .ready(URL(fileURLWithPath: "/tmp/b")))
        XCTAssertEqual(controller.counterText, "2/4")
    }

    func testFailureThenRetrySucceeds() async {
        var attempts = 0
        let controller = MediaPreviewController(request: request(["a"])) { _ in
            attempts += 1
            if attempts == 1 { throw URLError(.notConnectedToInternet) }
            return URL(fileURLWithPath: "/tmp/a")
        }
        controller.select(index: 0)
        await waitUntil { if case .failed = controller.state(for: controller.request.items[0]) { return true } else { return false } }
        controller.retry(index: 0)
        await waitUntil { controller.state(for: controller.request.items[0]) == .ready(URL(fileURLWithPath: "/tmp/a")) }
        XCTAssertEqual(attempts, 2)
    }

    func testNilResultIsReportedAsFailure() async {
        let controller = MediaPreviewController(request: request(["a"])) { _ in nil }
        controller.select(index: 0)
        await waitUntil { if case .failed = controller.state(for: controller.request.items[0]) { return true } else { return false } }
    }

    func testZoomStateOnlyTracksCurrentPageAndResetsOnPaging() async {
        let controller = MediaPreviewController(request: request(["a", "b"])) { _ in URL(fileURLWithPath: "/tmp/x") }
        controller.setZoomed(true, forPage: 1)
        XCTAssertFalse(controller.isZoomed, "非当前页的缩放状态不应禁用翻页")
        controller.setZoomed(true, forPage: 0)
        XCTAssertTrue(controller.isZoomed)
        controller.select(index: 1)
        XCTAssertFalse(controller.isZoomed)
        controller.select(index: 9)
        XCTAssertEqual(controller.currentIndex, 1)
    }

    func testLoadIsNotDuplicatedWhileInFlight() async {
        var calls = 0
        let controller = MediaPreviewController(request: request(["a"])) { _ in
            calls += 1
            try? await Task.sleep(nanoseconds: 30_000_000)
            return URL(fileURLWithPath: "/tmp/a")
        }
        controller.load(index: 0)
        controller.load(index: 0)
        await waitUntil { controller.state(for: controller.request.items[0]) == .ready(URL(fileURLWithPath: "/tmp/a")) }
        XCTAssertEqual(calls, 1)
    }
}

private struct FakePhotoSaver: PhotoLibrarySaving {
    let error: Error?
    func save(fileURL: URL, kind: MediaPreviewItem.Kind) async throws {
        if let error { throw error }
    }
}

@MainActor
final class MediaSaveActionTests: XCTestCase {
    func testSuccessReturnsSavedMessage() async {
        let action = MediaSaveAction(saver: FakePhotoSaver(error: nil))
        let message = await action.save(fileURL: URL(fileURLWithPath: "/tmp/a.png"), kind: .image)
        XCTAssertEqual(message, RedCodeL10n.string("media_saved_to_photos"))
        XCTAssertFalse(action.isSaving)
    }

    /// v4（T031）：相册权限被拒改为打开权限引导页，不再给轻提示。
    func testPermissionDeniedOpensPermissionGuide() async {
        let action = MediaSaveAction(saver: FakePhotoSaver(error: PhotoSaveError.permissionDenied))
        let message = await action.save(fileURL: URL(fileURLWithPath: "/tmp/a.mp4"), kind: .video)
        XCTAssertNil(message)
        XCTAssertTrue(action.permissionGuideVisible)
        XCTAssertFalse(action.isSaving)
    }

    func testRawFailureNeverLeaksSystemText() async {
        let action = MediaSaveAction(saver: FakePhotoSaver(error: PhotoSaveError.failed("PHPhotosErrorDomain 3302")))
        let message = await action.save(fileURL: URL(fileURLWithPath: "/tmp/a.png"), kind: .image)
        XCTAssertEqual(message, RedCodeL10n.string("media_save_failed"))
    }
}
