import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking

@MainActor
final class MineAccountSecurityControllerTests: XCTestCase {
    private let session = AuthSession(
        token: "tok",
        refreshToken: "ref",
        user: AuthUser(id: "u1", username: "bear", nickname: "Bear")
    )

    private func provider(_ session: AuthSession?) -> MineSessionProvider {
        { session }
    }

    // MARK: 登录设备

    func testDevicesRefreshLoadsAndFiltersActive() async {
        let api = FakeSecurityAPI(devices: [
            AuthDeviceInfo(deviceID: "d1", deviceName: "iOS", platform: "ios", isCurrent: true),
            AuthDeviceInfo(deviceID: "d2", deviceName: "Pixel", platform: "android"),
            AuthDeviceInfo(deviceID: "d3", deviceName: "Old", platform: "android", revokedAt: "2026-11-01T00:00:00Z"),
        ])
        let controller = LoginDevicesController(api: api, currentSession: provider(session))

        await controller.refresh()

        XCTAssertEqual(controller.devices.count, 3)
        XCTAssertEqual(controller.activeDevices.map(\.deviceID), ["d1", "d2"])
        XCTAssertNil(controller.errorMessage)
        XCTAssertFalse(controller.isLoading)
        let tokens = await api.tokens
        XCTAssertEqual(tokens, ["tok"])
    }

    func testDevicesRefreshFailureShowsErrorAndKeepsList() async {
        let api = FakeSecurityAPI(listError: NetworkFailure(kind: .offline, message: "网络不可用"))
        let controller = LoginDevicesController(api: api, currentSession: provider(session))

        await controller.refresh()

        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("network_unstable"))
        XCTAssertTrue(controller.devices.isEmpty)
        XCTAssertFalse(controller.isLoading)
    }

    func testDevicesRequireSession() async {
        let controller = LoginDevicesController(api: FakeSecurityAPI(), currentSession: provider(nil))

        await controller.refresh()

        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("mine_not_signed_in"))
    }

    func testRevokeRemovesDeviceAndSetsSuccess() async {
        let api = FakeSecurityAPI(devices: [
            AuthDeviceInfo(deviceID: "d1", isCurrent: true),
            AuthDeviceInfo(deviceID: "d2"),
        ])
        let controller = LoginDevicesController(api: api, currentSession: provider(session))
        await controller.refresh()

        await controller.revoke(deviceID: "d2")

        XCTAssertEqual(controller.devices.map(\.deviceID), ["d1"])
        XCTAssertEqual(controller.successMessage, RedCodeL10n.string("mine_devices_revoked_ok"))
        XCTAssertNil(controller.operatingDeviceID)
        let revoked = await api.revoked
        XCTAssertEqual(revoked, ["d2"])
    }

    func testRevokeIgnoresCurrentAndUnknownDevices() async {
        let api = FakeSecurityAPI(devices: [AuthDeviceInfo(deviceID: "d1", isCurrent: true)])
        let controller = LoginDevicesController(api: api, currentSession: provider(session))
        await controller.refresh()

        await controller.revoke(deviceID: "d1")
        await controller.revoke(deviceID: "nope")

        let revoked = await api.revoked
        XCTAssertTrue(revoked.isEmpty)
        XCTAssertEqual(controller.devices.count, 1)
    }

    func testRevokeFailureKeepsDeviceAndShowsError() async {
        let api = FakeSecurityAPI(
            devices: [AuthDeviceInfo(deviceID: "d2")],
            revokeError: NetworkFailure(kind: .server, message: "撤销失败")
        )
        let controller = LoginDevicesController(api: api, currentSession: provider(session))
        await controller.refresh()

        await controller.revoke(deviceID: "d2")

        XCTAssertEqual(controller.devices.map(\.deviceID), ["d2"])
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("error_server"))
        XCTAssertNil(controller.successMessage)
        XCTAssertNil(controller.operatingDeviceID)
    }

    // MARK: 登录记录

    func testHistoryRefreshUsesCurrentUserID() async {
        let api = FakeSecurityAPI(history: [LoginHistoryRecord(id: "h1", loginMethod: "password")])
        let controller = LoginHistoryController(api: api, currentSession: provider(session))

        await controller.refresh()

        XCTAssertEqual(controller.records.map(\.id), ["h1"])
        let users = await api.historyUserIDs
        XCTAssertEqual(users, ["u1"])
    }

    func testHistoryFailureSetsError() async {
        let api = FakeSecurityAPI(historyError: NetworkFailure(kind: .timeout, message: "超时"))
        let controller = LoginHistoryController(api: api, currentSession: provider(session))

        await controller.refresh()

        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("network_request_timeout"))
        XCTAssertTrue(controller.records.isEmpty)
    }

    func testHistoryPresentationLabels() {
        let phone = LoginHistoryRecord(
            id: "h1",
            ipAddress: "1.2.3.4",
            loginMethod: "password",
            loginAt: "2026-11-05T01:00:00Z",
            success: true,
            deviceInfo: .object(["device_name": .string("iPhone 15")]),
            locationInfo: .object(["city": .string("上海")])
        )
        XCTAssertEqual(LoginHistoryPresentation.deviceLabel(phone, language: .english), "iPhone 15")
        XCTAssertEqual(LoginHistoryPresentation.meta(phone, language: .english), "上海 · Password · Signed in")

        let failed = LoginHistoryRecord(
            id: "h2",
            ipAddress: "9.9.9.9",
            loginMethod: "weird",
            success: false,
            failureReason: "bad password",
            deviceInfo: .object(["platform": .string("ios")])
        )
        XCTAssertEqual(LoginHistoryPresentation.deviceLabel(failed, language: .english), "iOS client")
        XCTAssertEqual(LoginHistoryPresentation.meta(failed, language: .english), "9.9.9.9 · weird · bad password")
        XCTAssertEqual(LoginHistoryPresentation.timeLabel(failed, language: .english), "Unknown time")
        XCTAssertEqual(
            LoginHistoryPresentation.deviceLabel(LoginHistoryRecord(id: "h3"), language: .english),
            "Unknown device"
        )
        XCTAssertEqual(LoginHistoryPresentation.platformLabel("macOS"), "macOS")
    }

    func testActivityTimeBuckets() {
        let now = MineActivityTime.parse("2026-11-05T12:00:00Z")!
        func format(_ iso: String) -> String {
            MineActivityTime.format(iso, now: now, timeZone: TimeZone(identifier: "UTC")!, language: .english)
        }
        XCTAssertEqual(format("2026-11-05T11:59:30Z"), "Just now")
        XCTAssertEqual(format("2026-11-05T11:45:00Z"), "15 min ago")
        XCTAssertEqual(format("2026-11-05T09:00:00Z"), "3 h ago")
        XCTAssertEqual(format("2026-11-04T09:00:00Z"), "Yesterday")
        XCTAssertEqual(format("2026-11-01T08:30:00Z"), "11-01 08:30")
        // 带微秒的服务端时间也能解析；无法解析时原样返回。
        XCTAssertEqual(format("2026-11-05T11:59:30.123456Z"), "Just now")
        XCTAssertEqual(format("not-a-date"), "not-a-date")
    }

    // MARK: 黑名单

    func testBlockedRefreshAndUnblock() async {
        let api = FakeSecurityAPI(blocked: [
            BlockedUserInfo(userID: "b1", username: "bob"),
            BlockedUserInfo(userID: "b2", username: "carol"),
        ])
        let controller = BlockedUsersController(api: api, currentSession: provider(session))
        await controller.refresh()
        XCTAssertEqual(controller.users.map(\.userID), ["b1", "b2"])

        await controller.unblock(userID: "b1")

        XCTAssertEqual(controller.users.map(\.userID), ["b2"])
        XCTAssertEqual(controller.successMessage, RedCodeL10n.string("mine_blocked_unblocked"))
        let unblocked = await api.unblocked
        XCTAssertEqual(unblocked, ["b1"])
    }

    func testBlockedUnblockFailureKeepsUser() async {
        let api = FakeSecurityAPI(
            blocked: [BlockedUserInfo(userID: "b1", username: "bob")],
            unblockError: NetworkFailure(kind: .server, message: "解除失败")
        )
        let controller = BlockedUsersController(api: api, currentSession: provider(session))
        await controller.refresh()

        await controller.unblock(userID: "b1")

        XCTAssertEqual(controller.users.count, 1)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("error_server"))
        XCTAssertNil(controller.operatingUserID)
    }

    func testBlockedUnblockIgnoresUnknownUser() async {
        let api = FakeSecurityAPI(blocked: [BlockedUserInfo(userID: "b1", username: "bob")])
        let controller = BlockedUsersController(api: api, currentSession: provider(session))
        await controller.refresh()

        await controller.unblock(userID: "ghost")

        let unblocked = await api.unblocked
        XCTAssertTrue(unblocked.isEmpty)
    }

    func testBlockedRefreshFailure() async {
        let api = FakeSecurityAPI(blockedError: NetworkFailure(kind: .offline, message: "离线"))
        let controller = BlockedUsersController(api: api, currentSession: provider(session))

        await controller.refresh()

        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("network_unstable"))
    }

    // MARK: 注销账号

    func testDeactivateRequiresPhraseAndAgreement() async {
        let api = FakeSecurityAPI()
        let controller = DeactivateAccountController(api: api, currentSession: provider(session), language: .english)
        XCTAssertEqual(controller.confirmationPhrase, "Delete account")
        XCTAssertFalse(controller.canSubmit)

        controller.setConfirmation("Delete account")
        XCTAssertFalse(controller.canSubmit)
        controller.setAgreed(true)
        XCTAssertTrue(controller.canSubmit)

        controller.setConfirmation("Delete accoun")
        XCTAssertFalse(controller.canSubmit)
        await controller.submit()
        let count = await api.deactivateCount
        XCTAssertEqual(count, 0)
    }

    /// 入口实际是永久删除账号（App Store 审核按“删除账号”核对）：各语言入口名与确认短语一致，且不再出现“停用”语义。
    func testDeleteAccountCopyUsesDeleteWordingInEveryLanguage() {
        let expected: [AppLanguage: String] = [
            .spanish: "Eliminar cuenta",
            .english: "Delete account",
            .simplifiedChinese: "注销账号",
            .traditionalChinese: "註銷帳號",
            .german: "Konto löschen",
            .french: "Supprimer le compte",
            .japanese: "アカウントを削除",
            .russian: "Удалить аккаунт",
            .hindi: "खाता हटाएँ",
        ]
        XCTAssertEqual(Set(expected.keys), Set(AppLanguage.allCases))
        let keys = [
            "deactivate_account", "deactivate_account_description", "mine_deactivate_agree",
            "mine_deactivate_confirm_action", "mine_deactivate_confirm_body", "mine_deactivate_confirm_title",
            "mine_deactivate_done_body", "mine_deactivate_done_title", "mine_deactivate_failed",
            "mine_deactivate_input_prompt", "mine_deactivate_phrase", "mine_deactivate_submit",
            "mine_deactivate_submitting", "mine_deactivate_warning_body", "mine_deactivate_warning_title",
        ]
        let banned = try! NSRegularExpression(pattern: "deactivat|desactiv|deaktiv|désactiv|निष्क्रिय|退会|деактив|登出", options: [.caseInsensitive])
        for (language, phrase) in expected {
            let controller = DeactivateAccountController(api: FakeSecurityAPI(), currentSession: provider(session), language: language)
            XCTAssertEqual(controller.confirmationPhrase, phrase, "\(language) 确认短语")
            XCTAssertEqual(RedCodeL10n.string("deactivate_account", language: language), phrase, "\(language) 入口名")
            XCTAssertLessThanOrEqual(phrase.count, 20, "\(language) 确认短语须在输入上限内")
            for key in keys {
                let text = RedCodeL10n.string(key, language: language)
                XCTAssertNotEqual(text, key, "\(language)/\(key) 缺失")
                let range = NSRange(text.startIndex..., in: text)
                XCTAssertNil(banned.firstMatch(in: text, range: range), "\(language)/\(key) 仍含停用语义：\(text)")
            }
        }

        let spanish = DeactivateAccountController(api: FakeSecurityAPI(), currentSession: provider(session), language: .spanish)
        spanish.setConfirmation("Desactivar cuenta")
        spanish.setAgreed(true)
        XCTAssertFalse(spanish.canSubmit)
        spanish.setConfirmation("Eliminar cuenta")
        XCTAssertTrue(spanish.canSubmit)
    }

    func testDeactivateLimitsConfirmationLength() {
        let controller = DeactivateAccountController(api: FakeSecurityAPI(), currentSession: provider(session))
        controller.setConfirmation(String(repeating: "a", count: 21))
        XCTAssertEqual(controller.confirmation, "")
        controller.setConfirmation(String(repeating: "a", count: 20))
        XCTAssertEqual(controller.confirmation.count, 20)
    }

    func testDeactivateSuccessMarksCompleted() async {
        let api = FakeSecurityAPI()
        let controller = DeactivateAccountController(api: api, currentSession: provider(session), language: .english)
        controller.setConfirmation("Delete account")
        controller.setAgreed(true)

        await controller.submit()

        XCTAssertTrue(controller.isSuccess)
        XCTAssertNil(controller.errorMessage)
        XCTAssertFalse(controller.isSubmitting)
        let count = await api.deactivateCount
        XCTAssertEqual(count, 1)
    }

    func testDeactivateFailureKeepsAccountStateAndShowsError() async {
        let api = FakeSecurityAPI(deactivateError: NetworkFailure(kind: .server, message: "服务端拒绝"))
        let controller = DeactivateAccountController(api: api, currentSession: provider(session), language: .english)
        controller.setConfirmation("Delete account")
        controller.setAgreed(true)

        await controller.submit()

        XCTAssertFalse(controller.isSuccess)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("error_server"))
        XCTAssertFalse(controller.isSubmitting)
        // 失败后可再次提交。
        XCTAssertTrue(controller.canSubmit)
    }
}

// MARK: - Fake

private actor FakeSecurityAPI: AccountSecurityAPIService {
    var devices: [AuthDeviceInfo]
    var history: [LoginHistoryRecord]
    var blocked: [BlockedUserInfo]
    let listError: Error?
    let revokeError: Error?
    let historyError: Error?
    let blockedError: Error?
    let unblockError: Error?
    let deactivateError: Error?
    private(set) var tokens: [String] = []
    private(set) var revoked: [String] = []
    private(set) var historyUserIDs: [String] = []
    private(set) var unblocked: [String] = []
    private(set) var deactivateCount = 0

    init(
        devices: [AuthDeviceInfo] = [],
        history: [LoginHistoryRecord] = [],
        blocked: [BlockedUserInfo] = [],
        listError: Error? = nil,
        revokeError: Error? = nil,
        historyError: Error? = nil,
        blockedError: Error? = nil,
        unblockError: Error? = nil,
        deactivateError: Error? = nil
    ) {
        self.devices = devices
        self.history = history
        self.blocked = blocked
        self.listError = listError
        self.revokeError = revokeError
        self.historyError = historyError
        self.blockedError = blockedError
        self.unblockError = unblockError
        self.deactivateError = deactivateError
    }

    func listAuthDevices(token: String) async throws -> [AuthDeviceInfo] {
        tokens.append(token)
        if let listError { throw listError }
        return devices
    }

    func revokeAuthDevice(token: String, deviceID: String) async throws {
        if let revokeError { throw revokeError }
        revoked.append(deviceID)
    }

    func loginHistory(token: String, userID: String, limit: Int) async throws -> [LoginHistoryRecord] {
        historyUserIDs.append(userID)
        if let historyError { throw historyError }
        return history
    }

    func listBlockedUsers(token: String, limit: Int) async throws -> [BlockedUserInfo] {
        if let blockedError { throw blockedError }
        return blocked
    }

    func unblockUser(token: String, userID: String) async throws {
        if let unblockError { throw unblockError }
        unblocked.append(userID)
    }

    func deactivateAccount(token: String) async throws -> String {
        if let deactivateError { throw deactivateError }
        deactivateCount += 1
        return "ok"
    }
}
