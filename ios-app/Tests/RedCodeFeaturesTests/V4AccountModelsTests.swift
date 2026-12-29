import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// v4 账号安全 / 设备 / 关于子页的显示逻辑（011 T031）。
final class V4AccountModelsTests: XCTestCase {
    override func setUp() {
        super.setUp()
        RedCodeL10n.override = .spanish
    }

    override func tearDown() {
        RedCodeL10n.override = nil
        super.tearDown()
    }

    // MARK: 列表状态

    func testListPhaseKeepsContentWhenListNotEmpty() {
        XCTAssertEqual(V4AccountListPhase.resolve(isLoading: true, errorMessage: "x", isEmpty: false), .content)
        XCTAssertEqual(V4AccountListPhase.resolve(isLoading: false, errorMessage: "x", isEmpty: false), .content)
    }

    func testListPhaseEmptyListPrefersLoadingThenErrorThenEmpty() {
        XCTAssertEqual(V4AccountListPhase.resolve(isLoading: true, errorMessage: "fallo", isEmpty: true), .loading)
        XCTAssertEqual(V4AccountListPhase.resolve(isLoading: false, errorMessage: "fallo", isEmpty: true), .error("fallo"))
        XCTAssertEqual(V4AccountListPhase.resolve(isLoading: false, errorMessage: "", isEmpty: true), .empty)
        XCTAssertEqual(V4AccountListPhase.resolve(isLoading: false, errorMessage: nil, isEmpty: true), .empty)
    }

    // MARK: 设备图标

    func testDeviceIconByPlatform() {
        XCTAssertEqual(V4DeviceIcon.icon(platform: "iOS"), "smartphone")
        XCTAssertEqual(V4DeviceIcon.icon(platform: "android"), "smartphone")
        XCTAssertEqual(V4DeviceIcon.icon(platform: "macos"), "laptop")
        XCTAssertEqual(V4DeviceIcon.icon(platform: "windows"), "monitor")
        XCTAssertEqual(V4DeviceIcon.icon(platform: "web"), "globe")
        XCTAssertEqual(V4DeviceIcon.icon(platform: nil), "devices")
        XCTAssertEqual(V4DeviceIcon.tint(platform: "unknown"), .gray)
        XCTAssertEqual(V4DeviceIcon.displayName(AuthDeviceInfo(deviceID: "d", deviceName: " Unknown ")), RedCodeL10n.string("unknown_device_name"))
        XCTAssertEqual(V4DeviceIcon.displayName(AuthDeviceInfo(deviceID: "d", deviceName: "Pixel")), "Pixel")
    }

    // MARK: 登录记录

    private var utc: Calendar {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "UTC")!
        return calendar
    }

    private let now = Date(timeIntervalSince1970: 1_795_176_000) // 2026-11-20 12:00 UTC

    func testHistoryGroupsByDayKeepsOrderAndPutsUnknownLast() {
        let records = [
            LoginHistoryRecord(id: "a", loginAt: "2026-11-20T09:41:00Z"),
            LoginHistoryRecord(id: "x", loginAt: nil),
            LoginHistoryRecord(id: "b", loginAt: "2026-11-20T08:00:00Z"),
            LoginHistoryRecord(id: "c", loginAt: "2026-11-19T21:40:00Z"),
            LoginHistoryRecord(id: "d", loginAt: "2026-11-14T18:26:00.123Z"),
        ]
        let groups = V4LoginHistoryGrouping.groups(records, now: now, calendar: utc, language: .spanish)
        XCTAssertEqual(groups.map { $0.records.map(\.id) }, [["a", "b"], ["c"], ["d"], ["x"]])
        XCTAssertEqual(groups[0].title, RedCodeL10n.string("v4_history_today", language: .spanish))
        XCTAssertEqual(groups[1].title, RedCodeL10n.string("mine_time_yesterday", language: .spanish))
        XCTAssertTrue(groups[2].title.contains("14"), groups[2].title)
        XCTAssertEqual(groups[3].title, RedCodeL10n.string("mine_history_time_unknown", language: .spanish))
    }

    func testHistoryFailureCountTagAndTime() {
        let ok = LoginHistoryRecord(id: "a", ipAddress: "1.2.3.4", loginMethod: "password", loginAt: "2026-11-20T09:05:00Z")
        let failed = LoginHistoryRecord(id: "b", loginAt: "2026-11-20T03:12:00Z", success: false, failureReason: "  ")
        let reasoned = LoginHistoryRecord(id: "c", success: false, failureReason: "Contraseña incorrecta")
        XCTAssertEqual(V4LoginHistoryGrouping.failureCount([ok, failed, reasoned]), 2)
        XCTAssertEqual(V4LoginHistoryGrouping.failureTag(failed), RedCodeL10n.string("mine_history_abnormal"))
        XCTAssertEqual(V4LoginHistoryGrouping.failureTag(reasoned), "Contraseña incorrecta")
        XCTAssertEqual(V4LoginHistoryGrouping.timeOfDay(ok, calendar: utc, language: .spanish), "9:05")
        XCTAssertEqual(V4LoginHistoryGrouping.subtitle(ok), "1.2.3.4 · \(RedCodeL10n.string("mine_history_method_password"))")
    }

    // MARK: 加密设备

    func testE2eeSectionsSplitPendingAndOrderCurrentFirstRevokedLast() {
        let devices = [
            E2eeDeviceInfo(id: "r", status: "revoked"),
            E2eeDeviceInfo(id: "a", status: "active"),
            E2eeDeviceInfo(id: "p", status: "pending_approval"),
            E2eeDeviceInfo(id: "me", status: "active"),
            E2eeDeviceInfo(id: "b", status: "active"),
        ]
        let split = V4E2eeDeviceSections.split(devices, currentDeviceID: "me")
        XCTAssertEqual(split.pending.map(\.id), ["p"])
        XCTAssertEqual(split.others.map(\.id), ["me", "a", "b", "r"])
    }

    // MARK: 关于页版本状态

    private func version(mandatory: Bool) -> AppVersionInfo {
        AppVersionInfo(id: "v", platform: "ios", version: "4.1.0", buildNumber: 41000, channel: "stable", downloadKey: "k", mandatory: mandatory, isActive: true)
    }

    func testAboutPhaseResolution() {
        XCTAssertEqual(V4AboutUpdatePhase.resolve(versionCheck: nil, isLoading: true, errorMessage: nil, hasLink: false), .checking)
        XCTAssertEqual(V4AboutUpdatePhase.resolve(versionCheck: nil, isLoading: false, errorMessage: "sin red", hasLink: false), .failed("sin red"))
        XCTAssertEqual(V4AboutUpdatePhase.resolve(versionCheck: VersionCheckResult(hasUpdate: false), isLoading: true, errorMessage: nil, hasLink: false), .upToDate)
        let forced = VersionCheckResult(hasUpdate: true, latest: version(mandatory: true))
        XCTAssertEqual(
            V4AboutUpdatePhase.resolve(versionCheck: forced, isLoading: false, errorMessage: nil, hasLink: true),
            .available(version(mandatory: true), forced: true, hasLink: true)
        )
        // has_update 为 true 但没有版本信息时按已是最新处理（不显示空卡片）。
        XCTAssertEqual(V4AboutUpdatePhase.resolve(versionCheck: VersionCheckResult(hasUpdate: true), isLoading: false, errorMessage: nil, hasLink: false), .upToDate)
    }
}
