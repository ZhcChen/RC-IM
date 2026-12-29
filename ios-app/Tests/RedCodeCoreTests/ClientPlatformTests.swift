import XCTest
@testable import RedCodeCore

/// 018 FR-003：共享包按编译目标上报平台；iOS 取值必须与改造前完全一致。
final class ClientPlatformTests: XCTestCase {
    func testIOSValuesMatchLegacyHardcodedStrings() {
        XCTAssertEqual(ClientPlatform.iOS.identifier, "ios")
        XCTAssertEqual(ClientPlatform.iOS.defaultDeviceName, "iOS")
        XCTAssertEqual(ClientPlatform.iOS.e2eeClientPlatform, "ios")
        XCTAssertEqual(ClientVersionInfo.iosPlatform, "ios")
    }

    func testMacOSValuesMatchServerPlatformContract() {
        // 服务端 `Platform::MacOS` 序列化为 "macos"；E2EE 设备注册只接受 android/ios/h5/desktop。
        XCTAssertEqual(ClientPlatform.macOS.identifier, "macos")
        XCTAssertEqual(ClientPlatform.macOS.defaultDeviceName, "Mac")
        XCTAssertEqual(ClientPlatform.macOS.e2eeClientPlatform, "desktop")
    }

    func testCurrentFollowsCompilationTarget() {
        #if os(iOS)
        XCTAssertEqual(ClientPlatform.current, .iOS)
        XCTAssertEqual(ClientVersionInfo.currentPlatform, "ios")
        #else
        XCTAssertEqual(ClientPlatform.current, .macOS)
        XCTAssertEqual(ClientVersionInfo.currentPlatform, "macos")
        #endif
        XCTAssertEqual(ClientVersionInfo(version: "1", build: "1").platform, ClientPlatform.current.identifier)
    }
}
