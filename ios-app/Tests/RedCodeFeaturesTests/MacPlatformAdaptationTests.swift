import AVFoundation
import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
#if canImport(AppKit) && !canImport(UIKit)
import AppKit
#endif

/// 018 FR-003 / FR-006：Mac 上的平台映射与空实现补齐。
final class MacPlatformAdaptationTests: XCTestCase {
    func testLoginHistoryMapsMacOSPlatform() {
        let record = LoginHistoryRecord(id: "m1", deviceInfo: .object(["platform": .string("macos")]))
        XCTAssertEqual(LoginHistoryPresentation.deviceLabel(record, language: .english), "macOS client")
        let ios = LoginHistoryRecord(id: "i1", deviceInfo: .object(["platform": .string("ios")]))
        XCTAssertEqual(LoginHistoryPresentation.deviceLabel(ios, language: .english), "iOS client")
    }

    func testMicrophoneAuthorizationMapping() {
        XCTAssertEqual(MicrophonePermission.status(for: .authorized), .granted)
        XCTAssertEqual(MicrophonePermission.status(for: .denied), .denied)
        XCTAssertEqual(MicrophonePermission.status(for: .restricted), .denied)
        XCTAssertEqual(MicrophonePermission.status(for: .notDetermined), .undetermined)
    }

    func testMacSystemSettingsURLsTryNotificationPaneFirst() {
        let urls = SystemNotificationPermissionAccess.macSystemSettingsURLs(bundleIdentifier: "com.imchatly.redcodeim.mac")
        XCTAssertEqual(urls.map(\.absoluteString), [
            "x-apple.systempreferences:com.apple.Notifications-Settings.extension?id=com.imchatly.redcodeim.mac",
            "x-apple.systempreferences:com.apple.Notifications-Settings.extension",
            "x-apple.systempreferences:",
        ])
        let withoutBundle = SystemNotificationPermissionAccess.macSystemSettingsURLs(bundleIdentifier: "  ")
        XCTAssertEqual(withoutBundle.count, 2)
    }

    #if canImport(AppKit) && !canImport(UIKit)
    @MainActor
    func testPasteboardKeepsPNGBytes() throws {
        let pasteboard = NSPasteboard(name: NSPasteboard.Name("redcode-test-\(UUID().uuidString)"))
        defer { pasteboard.releaseGlobally() }
        let png = try makePNG()
        pasteboard.clearContents()
        pasteboard.setData(png, forType: .png)

        XCTAssertTrue(PastedImageReader.pasteboardHasImage(pasteboard))
        XCTAssertEqual(PastedImageReader.pasteboardImageData(pasteboard), png)
    }

    @MainActor
    func testPasteboardConvertsTIFFToPNG() throws {
        let pasteboard = NSPasteboard(name: NSPasteboard.Name("redcode-test-\(UUID().uuidString)"))
        defer { pasteboard.releaseGlobally() }
        let rep = try XCTUnwrap(NSBitmapImageRep(data: try makePNG()))
        let tiff = try XCTUnwrap(rep.tiffRepresentation)
        pasteboard.clearContents()
        pasteboard.setData(tiff, forType: .tiff)

        let data = try XCTUnwrap(PastedImageReader.pasteboardImageData(pasteboard))
        XCTAssertEqual(PastedImageReader.mime(for: data), "image/png")
    }

    @MainActor
    func testPasteboardWithOnlyTextHasNoImage() {
        let pasteboard = NSPasteboard(name: NSPasteboard.Name("redcode-test-\(UUID().uuidString)"))
        defer { pasteboard.releaseGlobally() }
        pasteboard.clearContents()
        pasteboard.setString("hola", forType: .string)

        XCTAssertFalse(PastedImageReader.pasteboardHasImage(pasteboard))
        XCTAssertNil(PastedImageReader.pasteboardImageData(pasteboard))
    }

    private func makePNG() throws -> Data {
        let rep = try XCTUnwrap(NSBitmapImageRep(
            bitmapDataPlanes: nil, pixelsWide: 2, pixelsHigh: 2, bitsPerSample: 8, samplesPerPixel: 4,
            hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0
        ))
        return try XCTUnwrap(rep.representation(using: .png, properties: [:]))
    }
    #endif
}
