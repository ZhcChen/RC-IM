import XCTest
import RedCodeCore
@testable import RedCodeNetworking

/// 018 FR-003：Networking 各默认平台参数统一取 `ClientPlatform.current`（iOS 构建为 ios，macOS 为 macos）。
final class ClientPlatformDefaultsTests: XCTestCase {
    private var expected: String {
        #if os(iOS)
        "ios"
        #else
        "macos"
        #endif
    }

    func testVersionEndpointsDefaultToCurrentPlatform() {
        let latest = SettingsAPIEndpoint.latestVersion()
        XCTAssertEqual(latest.queryItems.first { $0.name == "platform" }?.value, expected)
        let download = SettingsAPIEndpoint.latestVersionDownloadURL()
        XCTAssertEqual(download.queryItems.first { $0.name == "platform" }?.value, expected)
    }

    func testPushRegistrationDefaultsToCurrentPlatform() throws {
        let request = try RegisterPushDeviceRequest(deviceID: "d1", deviceToken: "tok")
        XCTAssertEqual(request.platform, expected)
    }

    func testAuthDefaultDeviceNameFollowsPlatform() {
        #if os(iOS)
        XCTAssertEqual(AuthAPIClient.defaultDeviceName, "iOS")
        #else
        XCTAssertEqual(AuthAPIClient.defaultDeviceName, "Mac")
        #endif
    }

    func testExplicitPlatformStillOverridesDefault() {
        let endpoint = SettingsAPIEndpoint.latestVersion(platform: "ios")
        XCTAssertEqual(endpoint.queryItems.first { $0.name == "platform" }?.value, "ios")
    }
}
