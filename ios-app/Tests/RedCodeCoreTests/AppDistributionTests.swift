import XCTest
@testable import RedCodeCore

final class AppDistributionTests: XCTestCase {
    func testEmptyOrUnsubstitutedValueKeepsDirect() {
        XCTAssertEqual(AppDistribution.resolve(nil), .direct)
        XCTAssertEqual(AppDistribution.resolve(""), .direct)
        XCTAssertEqual(AppDistribution.resolve("  "), .direct)
        XCTAssertEqual(AppDistribution.resolve("$(REDCODE_DISTRIBUTION)"), .direct)
        XCTAssertEqual(AppDistribution.resolve(" Direct "), .direct)
    }

    func testAppStoreAliases() {
        XCTAssertEqual(AppDistribution.resolve("appstore"), .appStore)
        XCTAssertEqual(AppDistribution.resolve("AppStore"), .appStore)
        XCTAssertEqual(AppDistribution.resolve("app-store"), .appStore)
        XCTAssertEqual(AppDistribution.resolve("app_store"), .appStore)
    }

    func testUnknownValueFailsClosedToAppStore() {
        // 拼写错误时不能让 App Store 包带出外部安装包入口。
        XCTAssertEqual(AppDistribution.resolve("appstor"), .appStore)
        XCTAssertFalse(AppDistribution.resolve("play").allowsExternalDownload)
    }

    func testCurrentReadsInfoDictionary() {
        XCTAssertEqual(AppDistribution.current(infoDictionary: [AppDistribution.infoPlistKey: "appstore"]), .appStore)
        XCTAssertEqual(AppDistribution.current(infoDictionary: [:]), .direct)
        XCTAssertTrue(AppDistribution.direct.allowsExternalDownload)
        XCTAssertFalse(AppDistribution.appStore.allowsExternalDownload)
    }

    func testVersionChannelMatchesDistribution() {
        XCTAssertEqual(AppDistribution.direct.versionChannel, "stable")
        XCTAssertEqual(AppDistribution.appStore.versionChannel, "app-store")
    }

    func testSubscriptionEntryChannelKeyMatchesDistribution() {
        XCTAssertEqual(AppDistribution.direct.subscriptionEntryChannelKey, "ios_direct")
        XCTAssertEqual(AppDistribution.appStore.subscriptionEntryChannelKey, "ios_appstore")
    }
}
