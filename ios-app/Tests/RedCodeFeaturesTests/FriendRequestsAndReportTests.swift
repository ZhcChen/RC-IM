import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

// MARK: - 新的朋友

@MainActor
final class FriendRequestsControllerTests: XCTestCase {
    private func request(
        _ id: String, status: FriendRequestStatus, incoming: Bool, at seconds: TimeInterval = 0, message: String? = nil
    ) -> FriendRequestInfo {
        FriendRequestInfo(
            id: id,
            requester: AuthUser(id: incoming ? "other" : "me", username: incoming ? "other" : "me"),
            addressee: AuthUser(id: incoming ? "me" : "other", username: incoming ? "me" : "other"),
            status: status,
            message: message,
            createdAt: Date(timeIntervalSince1970: seconds),
            isIncoming: incoming
        )
    }

    func testRefreshLoadsAllStatusesNewestFirstAndCountsPendingIncoming() async {
        let api = StubFriendAPI(
            incoming: [
                request("a", status: .accepted, incoming: true, at: 10),
                request("b", status: .pending, incoming: true, at: 30),
                request("c", status: .declined, incoming: true, at: 20),
            ],
            outgoing: [request("d", status: .pending, incoming: false, at: 5)]
        )
        let controller = FriendRequestsController(api: api, relationAPI: StubRelationAPI())

        await controller.refresh(token: "tok")

        XCTAssertEqual(controller.incoming.map(\.id), ["b", "c", "a"])
        XCTAssertEqual(controller.outgoing.map(\.id), ["d"])
        XCTAssertEqual(controller.pendingIncomingCount, 1)
        let calls = await api.fetchCalls
        XCTAssertEqual(calls, ["incoming:nil", "outgoing:nil"])
        XCTAssertEqual(controller.activeRequests.map(\.id), ["b", "c", "a"])
        controller.tab = .outgoing
        XCTAssertEqual(controller.activeRequests.map(\.id), ["d"])
        XCTAssertFalse(controller.isRefreshing)
    }

    func testRefreshFailureShowsLocalizedError() async {
        let api = StubFriendAPI(fetchError: NetworkFailure(kind: .offline, message: "offline"))
        let controller = FriendRequestsController(api: api, relationAPI: nil)

        await controller.refresh(token: "tok")

        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("contacts_request_load_failed"))
        XCTAssertTrue(controller.incoming.isEmpty)
        XCTAssertFalse(controller.isRefreshing)
    }

    func testRespondReplacesStatusInPlaceAndKeepsMessage() async {
        let api = StubFriendAPI(incoming: [request("b", status: .pending, incoming: true, message: "我是小王")])
        let controller = FriendRequestsController(api: api, relationAPI: nil)
        await controller.refresh(token: "tok")

        let updated = await controller.respond(requestID: "b", action: .accept, token: "tok")

        XCTAssertEqual(updated?.status, .accepted)
        XCTAssertEqual(controller.incoming.first?.status, .accepted)
        XCTAssertEqual(controller.incoming.first?.message, "我是小王")
        XCTAssertTrue(controller.incoming.first?.isIncoming ?? false)
        XCTAssertEqual(controller.pendingIncomingCount, 0)
        XCTAssertTrue(controller.submittingIDs.isEmpty)
    }

    func testRespondFailureKeepsPendingAndRecordsError() async {
        let api = StubFriendAPI(
            incoming: [request("b", status: .pending, incoming: true)],
            respondError: NetworkFailure(kind: .server, message: "失败", statusCode: 500)
        )
        let controller = FriendRequestsController(api: api, relationAPI: nil)
        await controller.refresh(token: "tok")

        let updated = await controller.respond(requestID: "b", action: .decline, token: "tok")

        XCTAssertNil(updated)
        XCTAssertEqual(controller.incoming.first?.status, .pending)
        XCTAssertNotNil(controller.errorMessage)
        XCTAssertTrue(controller.submittingIDs.isEmpty)
    }

    func testWithdrawMarksOutgoingRequestWithdrawnAndPostsNotice() async {
        let api = StubFriendAPI(outgoing: [request("d", status: .pending, incoming: false)])
        let controller = FriendRequestsController(api: api, relationAPI: StubRelationAPI())
        await controller.refresh(token: "tok")
        controller.tab = .outgoing

        let updated = await controller.withdraw(requestID: "d", token: "tok")

        XCTAssertEqual(updated?.status, .withdrawn)
        XCTAssertEqual(controller.outgoing.first?.status, .withdrawn)
        XCTAssertFalse(controller.outgoing.first?.isIncoming ?? true)
        XCTAssertEqual(controller.noticeMessage, RedCodeL10n.string("contacts_request_withdrawn_done"))
        controller.consumeNotice()
        XCTAssertNil(controller.noticeMessage)
    }

    func testWithdrawWithoutRelationAPIReportsUnavailable() async {
        let controller = FriendRequestsController(api: StubFriendAPI(), relationAPI: nil)
        let updated = await controller.withdraw(requestID: "d", token: "tok")
        XCTAssertNil(updated)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("contacts_action_unavailable"))
    }

    private func makeSettings(_ api: StubWithdrawSettingsAPI, cachedJSON: String? = nil) throws -> SettingsController {
        let store = GRDBAppConfigStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        if let cachedJSON { try store.saveValue(cachedJSON, forKey: "settings.general") }
        return SettingsController(
            authController: AuthController(
                api: MockAuthAPIForFriendRequests(),
                sessionStore: KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
            ),
            api: api,
            configStore: store
        )
    }

    func testWithdrawPolicyDefaultsToAllowedWithoutSharedSettings() async {
        let controller = FriendRequestsController(api: StubFriendAPI(), relationAPI: StubRelationAPI())
        await controller.refresh(token: "tok")
        XCTAssertTrue(controller.canWithdrawRequests)
    }

    func testWithdrawDisabledBySharedSettingsHidesActionAndSkipsServerCall() async throws {
        let relation = StubRelationAPI()
        let api = StubWithdrawSettingsAPI(result: .success(GeneralSettings(friendRequestWithdrawEnabled: false)))
        let settings = try makeSettings(api)
        let controller = FriendRequestsController(
            api: StubFriendAPI(outgoing: [request("d", status: .pending, incoming: false)]),
            relationAPI: relation,
            settings: settings
        )

        await controller.refresh(token: "tok")

        XCTAssertFalse(controller.canWithdrawRequests)
        let pending = try? XCTUnwrap(controller.outgoing.first)
        XCTAssertEqual(
            pending.map { FriendRequestPresentation.footer(for: $0, canWithdraw: controller.canWithdrawRequests) },
            FriendRequestPresentation.Footer.none
        )
        let updated = await controller.withdraw(requestID: "d", token: "tok")
        XCTAssertNil(updated)
        XCTAssertEqual(controller.outgoing.first?.status, .pending)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("contacts_request_withdraw_disabled"))
        let calls = await relation.withdrawCalls
        XCTAssertTrue(calls.isEmpty)
        let settingsCalls = await api.calls
        XCTAssertEqual(settingsCalls, 1)
    }

    func testEnteringPageReadsCachedFlagImmediatelyAndSkipsFetchWhenFresh() async throws {
        let api = StubWithdrawSettingsAPI(result: .success(GeneralSettings(friendRequestWithdrawEnabled: false)))
        let settings = try makeSettings(
            api,
            cachedJSON: #"{"app_name":"C","message_runtime":{"server_storage_mode":"persist","content_audit_mode":"plaintext"},"friend_request_withdraw_enabled":false}"#
        )
        let controller = FriendRequestsController(api: StubFriendAPI(), relationAPI: StubRelationAPI(), settings: settings)
        // 构造即读到缓存值，无需等待网络。
        XCTAssertFalse(controller.canWithdrawRequests)

        await controller.refresh(token: "tok")
        await controller.refresh(token: "tok")
        let afterTwoEntries = await api.calls
        XCTAssertEqual(afterTwoEntries, 1, "首次进入缓存未经远端确认 → 拉取一次；60s 内再次进入不再请求")
    }

    func testSettingsFailureKeepsLastKnownValues() async throws {
        let failing = StubWithdrawSettingsAPI(result: .failure(NetworkFailure(kind: .offline, message: "offline")))
        let noCache = try makeSettings(failing)
        let controller = FriendRequestsController(
            api: StubFriendAPI(outgoing: [request("d", status: .pending, incoming: false)]),
            relationAPI: StubRelationAPI(),
            settings: noCache
        )
        await controller.refresh(token: "tok")
        XCTAssertTrue(controller.canWithdrawRequests)
        XCTAssertNil(controller.errorMessage)
        XCTAssertEqual(controller.outgoing.map(\.id), ["d"])

        let cachedOff = try makeSettings(
            failing,
            cachedJSON: #"{"app_name":"C","message_runtime":{"server_storage_mode":"persist","content_audit_mode":"plaintext"},"friend_request_withdraw_enabled":false}"#
        )
        let controllerCached = FriendRequestsController(api: StubFriendAPI(), relationAPI: StubRelationAPI(), settings: cachedOff)
        await controllerCached.refresh(token: "tok")
        XCTAssertFalse(controllerCached.canWithdrawRequests, "失败时保留缓存的关闭值，不回退为允许")
    }

    func testControllerReflectsSharedFlagChanges() async throws {
        let api = StubWithdrawSettingsAPI(result: .success(GeneralSettings(friendRequestWithdrawEnabled: false)))
        let settings = try makeSettings(api)
        let controller = FriendRequestsController(api: StubFriendAPI(), relationAPI: StubRelationAPI(), settings: settings)
        XCTAssertTrue(controller.canWithdrawRequests)

        // 其他触发点（前台 / WebSocket 鉴权）刷新共享缓存，页面同步更新。
        try await settings.refreshGeneralSettings()
        XCTAssertFalse(controller.canWithdrawRequests)

        await api.setResult(.success(GeneralSettings(friendRequestWithdrawEnabled: true)))
        try await settings.refreshGeneralSettings()
        XCTAssertTrue(controller.canWithdrawRequests)
    }

    func testWithdraw403DisabledMessageUpdatesSharedSettingsImmediately() async throws {
        for message in ["当前不允许撤回好友申请", "Actualmente no se permite retirar solicitudes de amistad"] {
            let api = StubWithdrawSettingsAPI(result: .success(GeneralSettings(friendRequestWithdrawEnabled: true)))
            let settings = try makeSettings(api)
            try await settings.refreshGeneralSettings()
            let relation = StubRelationAPI(
                withdrawError: NetworkFailure(kind: .forbidden, message: message, statusCode: 403)
            )
            let controller = FriendRequestsController(
                api: StubFriendAPI(outgoing: [request("d", status: .pending, incoming: false)]),
                relationAPI: relation,
                settings: settings
            )
            await controller.refresh(token: "tok")
            XCTAssertTrue(controller.canWithdrawRequests)

            let updated = await controller.withdraw(requestID: "d", token: "tok")

            XCTAssertNil(updated)
            XCTAssertFalse(controller.canWithdrawRequests, message)
            XCTAssertEqual(settings.generalSettings?.friendRequestWithdrawEnabled, false)
            XCTAssertEqual(controller.outgoing.first?.status, .pending)
            XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("contacts_request_withdraw_disabled"))
            let calls = await api.calls
            XCTAssertEqual(calls, 1, "403 快速修正不额外请求设置")
        }
    }

    func testWithdrawOther403KeepsSharedFlag() async throws {
        let api = StubWithdrawSettingsAPI(result: .success(GeneralSettings(friendRequestWithdrawEnabled: true)))
        let settings = try makeSettings(api)
        let controller = FriendRequestsController(
            api: StubFriendAPI(outgoing: [request("d", status: .pending, incoming: false)]),
            relationAPI: StubRelationAPI(withdrawError: NetworkFailure(kind: .forbidden, message: "无权限", statusCode: 403)),
            settings: settings
        )
        await controller.refresh(token: "tok")
        _ = await controller.withdraw(requestID: "d", token: "tok")
        XCTAssertTrue(controller.canWithdrawRequests)
        XCTAssertNotEqual(controller.errorMessage, RedCodeL10n.string("contacts_request_withdraw_disabled"))
    }

    func testContactsControllerFollowsGroupMemberProfileSwitch() async throws {
        let cache = GRDBContactCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        // 缺省（未注入设置）→ 关闭。
        XCTAssertFalse(ContactsController(api: StubFriendAPI(), cacheStore: cache).groupMemberProfileAdminOnly)

        let api = StubWithdrawSettingsAPI(result: .success(GeneralSettings(groupMemberProfileAdminOnly: true)))
        let settings = try makeSettings(api)
        let contacts = ContactsController(api: StubFriendAPI(), cacheStore: cache, settings: settings)
        XCTAssertFalse(contacts.groupMemberProfileAdminOnly, "未拉取前按关闭处理")
        _ = try await settings.refreshGeneralSettings()
        XCTAssertTrue(contacts.groupMemberProfileAdminOnly, "随共享设置刷新开启")
        await api.setResult(.success(GeneralSettings(groupMemberProfileAdminOnly: false)))
        _ = try await settings.refreshGeneralSettings()
        XCTAssertFalse(contacts.groupMemberProfileAdminOnly, "后台关闭后恢复原行为")
    }

    func testContactsControllerReadsCachedGroupMemberProfileSwitch() async throws {
        let cache = GRDBContactCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let settings = try makeSettings(
            StubWithdrawSettingsAPI(result: .success(GeneralSettings())),
            cachedJSON: #"{"app_name":"C","message_runtime":{"server_storage_mode":"persist","content_audit_mode":"plaintext"},"group_member_profile_admin_only":true}"#
        )
        let contacts = ContactsController(api: StubFriendAPI(), cacheStore: cache, settings: settings)
        XCTAssertTrue(contacts.groupMemberProfileAdminOnly, "构造即读到缓存值")
    }

    func testContactsControllerPassesSharedSettingsToFriendRequestsController() async throws {
        let cache = GRDBContactCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let api = StubWithdrawSettingsAPI(result: .success(GeneralSettings(friendRequestWithdrawEnabled: false)))
        let settings = try makeSettings(api)
        let contacts = ContactsController(api: StubFriendAPI(), cacheStore: cache, settings: settings)
        let controller = contacts.makeFriendRequestsController()
        await controller.refresh(token: "tok")
        XCTAssertFalse(controller.canWithdrawRequests)
    }
}

/// 只实现 `fetchGeneralSettings` 的设置接口桩；其他方法不应在好友申请页被调用。
private actor StubWithdrawSettingsAPI: SettingsAPIService {
    private var result: Result<GeneralSettings, Error>
    private(set) var calls = 0

    init(result: Result<GeneralSettings, Error>) { self.result = result }

    func setResult(_ result: Result<GeneralSettings, Error>) { self.result = result }

    func fetchGeneralSettings() async throws -> GeneralSettings {
        calls += 1
        return try result.get()
    }

    func fetchAppName() async throws -> String { throw NetworkFailure(kind: .unknown, message: "unused") }
    func fetchDocument(_ kind: SettingsDocumentKind) async throws -> DocumentContent {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func submitFeedback(token: String, content: String, contact: String?) async throws -> SubmitFeedbackResponse {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func checkLatestVersion(currentVersion: String, channel: String) async throws -> VersionCheckResult {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func fetchVersionDownloadURL(id: String, expiresInSeconds: Int) async throws -> String {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
}

/// `SettingsController` 构造所需的认证桩；好友申请页不应调用其中任何方法。
private actor MockAuthAPIForFriendRequests: AuthAPIService {
    private let user = AuthUser(id: "me", username: "me")
    func register(username: String, password: String, nickname: String?) async throws -> AuthUser { user }
    func login(username: String, password: String) async throws -> AuthSession { AuthSession(token: "t", user: user) }
    func currentUser(token: String) async throws -> AuthUser { user }
    func refresh(refreshToken: String) async throws -> AuthSession { AuthSession(token: "t", user: user) }
    func updateProfile(token: String, nickname: String?, avatarURL: String?, avatarObjectKey: String?) async throws -> AuthUser { user }
    func changePassword(token: String, oldPassword: String, newPassword: String) async throws {}
    func resetPasswordWithSMS(token: String, phone: String, code: String, newPassword: String) async throws -> ResetPasswordWithSMSResponse {
        ResetPasswordWithSMSResponse(success: true, message: "ok")
    }
}

final class FriendRequestPresentationTests: XCTestCase {
    private func make(_ status: FriendRequestStatus, incoming: Bool) -> FriendRequestInfo {
        FriendRequestInfo(
            id: "r", requester: AuthUser(id: "a", username: "a"), addressee: AuthUser(id: "b", username: "b"),
            status: status, isIncoming: incoming
        )
    }

    func testFooterFollowsDirectionAndStatus() {
        XCTAssertEqual(FriendRequestPresentation.footer(for: make(.pending, incoming: true)), .acceptOrIgnore)
        XCTAssertEqual(FriendRequestPresentation.footer(for: make(.pending, incoming: false)), .withdraw)
        XCTAssertEqual(FriendRequestPresentation.footer(for: make(.pending, incoming: false), canWithdraw: false), .none)
        XCTAssertEqual(
            FriendRequestPresentation.footer(for: make(.pending, incoming: true), canWithdraw: false), .acceptOrIgnore
        )
        XCTAssertEqual(
            FriendRequestPresentation.footer(for: make(.withdrawn, incoming: false), canWithdraw: false),
            .result("contacts_request_result_withdrawn")
        )
        XCTAssertEqual(
            FriendRequestPresentation.footer(for: make(.accepted, incoming: true)), .result("contacts_request_result_friend")
        )
        XCTAssertEqual(
            FriendRequestPresentation.footer(for: make(.declined, incoming: true)), .result("contacts_request_result_ignored")
        )
        XCTAssertEqual(
            FriendRequestPresentation.footer(for: make(.withdrawn, incoming: false)), .result("contacts_request_result_withdrawn")
        )
        XCTAssertEqual(FriendRequestPresentation.footer(for: make(.accepted, incoming: false)), .none)
    }

    func testBadgeAndKeysAllResolveInBothLanguages() {
        XCTAssertEqual(FriendRequestPresentation.badge(for: make(.pending, incoming: false)), .sent)
        XCTAssertEqual(FriendRequestPresentation.badge(for: make(.pending, incoming: true)), .pending)
        XCTAssertEqual(FriendRequestPresentation.badge(for: make(.declined, incoming: true)), .ignored)
        let badges: [FriendRequestPresentation.Badge] = [.pending, .sent, .accepted, .ignored, .withdrawn]
        for badge in badges {
            let key = FriendRequestPresentation.badgeKey(badge)
            for language in [AppLanguage.english, .simplifiedChinese] {
                XCTAssertNotEqual(RedCodeL10n.string(key, language: language), key, "\(key) 缺少 \(language)")
            }
        }
    }

    // 申请时间格式改由 `FriendRequestDates` 承担（011 T038），见 FriendRequestDatesTests。

    func testWithdrawnStatusDecodesInsteadOfFallingBackToPending() throws {
        let json = Data(#"{"id":"1","requester":{"id":"a","username":"a"},"addressee":{"id":"b","username":"b"},"status":"withdrawn"}"#.utf8)
        XCTAssertEqual(try JSONDecoder().decode(FriendRequestInfo.self, from: json).status, .withdrawn)
    }
}

// MARK: - 举报

@MainActor
final class ReportControllerTests: XCTestCase {
    private func payload(_ name: String) -> ReportAttachmentPayload {
        ReportAttachmentPayload(fileName: name, contentType: "image/png", data: Data([1]))
    }

    private func fill(_ controller: ReportController) async {
        controller.selectReason(controller.availableReasons[0])
        controller.updateDetail("对方持续骚扰")
        await controller.uploadScreenshots([payload("a.png")], token: "tok")
    }

    func testReasonsDifferByTarget() {
        XCTAssertEqual(ReportReason.reasons(for: .user), [.harassment, .fraud, .inappropriateContent, .other])
        XCTAssertEqual(ReportReason.reasons(for: .room), [.spam, .fraud, .illegal, .other])
        for reason in ReportReason.allCases {
            for language in [AppLanguage.english, .simplifiedChinese] {
                XCTAssertNotEqual(RedCodeL10n.string(reason.localizationKey, language: language), reason.localizationKey)
            }
        }
    }

    func testSelectingReasonOutsideTargetListIsIgnored() {
        let controller = ReportController(target: .user(id: "u", name: "n"), api: StubReportAPI())
        controller.selectReason(.spam)
        XCTAssertNil(controller.reason)
        controller.selectReason(.fraud)
        XCTAssertEqual(controller.reason, .fraud)
    }

    func testCanSubmitRequiresReasonDetailAndScreenshot() async {
        let controller = ReportController(target: .user(id: "u", name: "n"), api: StubReportAPI())
        XCTAssertFalse(controller.canSubmit)
        controller.selectReason(.harassment)
        XCTAssertFalse(controller.canSubmit)
        controller.updateDetail("   ")
        XCTAssertFalse(controller.canSubmit)
        controller.updateDetail("说明")
        XCTAssertFalse(controller.canSubmit)
        await controller.uploadScreenshots([payload("a.png")], token: "tok")
        XCTAssertTrue(controller.canSubmit)
    }

    func testSubmitWithMissingPartsShowsSpecificValidationMessage() async {
        let api = StubReportAPI()
        let controller = ReportController(target: .user(id: "u", name: "n"), api: api)
        await controller.submit(token: "tok")
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("contacts_report_need_reason"))
        controller.selectReason(.fraud)
        await controller.submit(token: "tok")
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("contacts_report_need_detail"))
        controller.updateDetail("x")
        await controller.submit(token: "tok")
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("contacts_report_need_screenshot"))
        let submissions = await api.submissions
        XCTAssertTrue(submissions.isEmpty)
        XCTAssertFalse(controller.isSuccess)
    }

    func testDetailIsCappedAt500Characters() {
        let controller = ReportController(target: .user(id: "u", name: "n"), api: StubReportAPI())
        controller.updateDetail(String(repeating: "字", count: 800))
        XCTAssertEqual(controller.detail.count, ReportController.detailLimit)
    }

    func testUploadKeepsSuccessfulFilesAndReportsFailureForOthers() async {
        let api = StubReportAPI(uploadErrors: ["bad.png": NetworkFailure(kind: .server, message: "格式不支持", statusCode: 400)])
        let controller = ReportController(target: .user(id: "u", name: "n"), api: api)

        await controller.uploadScreenshots([payload("ok.png"), payload("bad.png"), payload("ok2.png")], token: "tok")

        XCTAssertEqual(controller.screenshots.map(\.name), ["ok.png", "ok2.png"])
        // T051：400 + 未映射中文原文 -> 按状态码的分类提示（西语界面不附中文原文）。
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("error_invalid_request"))
        XCTAssertFalse(controller.isUploading)
    }

    func testScreenshotLimitIsFour() async {
        let controller = ReportController(target: .user(id: "u", name: "n"), api: StubReportAPI())
        await controller.uploadScreenshots((1...6).map { payload("p\($0).png") }, token: "tok")
        XCTAssertEqual(controller.screenshots.count, 4)
        XCTAssertEqual(controller.remainingScreenshotSlots, 0)

        await controller.uploadScreenshots([payload("extra.png")], token: "tok")

        XCTAssertEqual(controller.screenshots.count, 4)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("contacts_screenshot_limit_reached"))
    }

    func testRemoveScreenshotByIndex() async {
        let controller = ReportController(target: .user(id: "u", name: "n"), api: StubReportAPI())
        await controller.uploadScreenshots([payload("a.png"), payload("b.png")], token: "tok")
        controller.removeScreenshot(at: 0)
        XCTAssertEqual(controller.screenshots.map(\.name), ["b.png"])
        controller.removeScreenshot(at: 9)
        XCTAssertEqual(controller.screenshots.count, 1)
    }

    func testSubmitUserReportSendsTrimmedContentAndKeys() async {
        let api = StubReportAPI()
        let controller = ReportController(target: .user(id: "user-2", name: "Bob"), api: api)
        await fill(controller)

        await controller.submit(token: "tok")

        XCTAssertTrue(controller.isSuccess)
        XCTAssertNil(controller.errorMessage)
        let submissions = await api.submissions
        XCTAssertEqual(submissions.count, 1)
        XCTAssertEqual(submissions.first?.type, .user)
        XCTAssertEqual(submissions.first?.id, "user-2")
        XCTAssertEqual(submissions.first?.content, "对方持续骚扰")
        XCTAssertEqual(submissions.first?.keys, ["key-a.png"])
    }

    func testSubmitGroupReportUsesRoomTarget() async {
        let api = StubReportAPI()
        let controller = ReportController(target: .group(id: "room-1", name: "测试群", memberCount: 12), api: api)
        XCTAssertEqual(controller.target.subtitle, RedCodeL10n.format("contacts_group_member_count", 12))
        await fill(controller)

        await controller.submit(token: "tok")

        let submissions = await api.submissions
        XCTAssertEqual(submissions.first?.type, .room)
        XCTAssertEqual(submissions.first?.id, "room-1")
        XCTAssertTrue(controller.isSuccess)
    }

    func testSubmitFailureKeepsFormAndShowsServerMessage() async {
        let api = StubReportAPI(submitError: NetworkFailure(kind: .server, message: "不能举报自己", statusCode: 400))
        let controller = ReportController(target: .user(id: "me", name: "我"), api: api)
        await fill(controller)

        await controller.submit(token: "tok")

        XCTAssertFalse(controller.isSuccess)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("error_invalid_request"), "T051：400 -> 分类提示")
        XCTAssertTrue(controller.canSubmit, "失败后应允许重试")
        XCTAssertFalse(controller.isSubmitting)
    }

    func testLegacyReportClientHidesRecentMessagesOption() {
        let controller = ReportController(target: .user(id: "u", name: "n"), api: StubReportAPI())
        XCTAssertFalse(controller.supportsRecentMessages)
        XCTAssertFalse(controller.includeRecentMessages)
        XCTAssertFalse(controller.screenshotsOptional)
        controller.setIncludeRecentMessages(true)
        XCTAssertFalse(controller.includeRecentMessages, "旧接口不能附带聊天记录")
    }

    /// 019 FR-033：勾选“附带最近 20 条聊天记录”（默认勾选）时截图可选，并带上下文提交；取消勾选恢复截图必填。
    func testIncludingRecentMessagesMakesScreenshotsOptional() async {
        let api = StubContextReportAPI()
        let controller = ReportController(target: .group(id: "room-9", name: "群"), api: api)
        XCTAssertTrue(controller.supportsRecentMessages)
        XCTAssertTrue(controller.includeRecentMessages, "默认勾选")
        controller.selectReason(.spam)
        controller.updateDetail("刷广告")
        XCTAssertTrue(controller.screenshotsOptional)
        XCTAssertTrue(controller.canSubmit, "勾选附带记录时不传截图也能提交")

        controller.setIncludeRecentMessages(false)
        XCTAssertFalse(controller.screenshotsOptional)
        XCTAssertFalse(controller.canSubmit)
        await controller.submit(token: "tok")
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("contacts_report_need_screenshot"))

        controller.setIncludeRecentMessages(true)
        await controller.submit(token: "tok")
        XCTAssertTrue(controller.isSuccess)
        let contexts = await api.contexts
        XCTAssertEqual(contexts.count, 1)
        XCTAssertEqual(contexts.first?.includeRecentMessages, true)
        XCTAssertEqual(contexts.first?.roomID, "room-9")
        let legacy = await api.legacySubmissions
        XCTAssertEqual(legacy, 0)
    }

    func testUncheckedRecentMessagesUsesLegacyEndpoint() async {
        let api = StubContextReportAPI()
        let controller = ReportController(target: .user(id: "u-2", name: "Bob"), api: api)
        controller.setIncludeRecentMessages(false)
        await fill(controller)
        await controller.submit(token: "tok")
        XCTAssertTrue(controller.isSuccess)
        let contexts = await api.contexts
        XCTAssertTrue(contexts.isEmpty)
        let legacy = await api.legacySubmissions
        XCTAssertEqual(legacy, 1)
    }

    func testAttachmentPolicyAllowsServerImageTypesOnly() {
        XCTAssertEqual(ReportAttachmentPolicy.format(forTypeIdentifier: "public.jpeg")?.mime, "image/jpeg")
        XCTAssertEqual(ReportAttachmentPolicy.format(forTypeIdentifier: "public.heic")?.mime, "image/heic")
        XCTAssertEqual(ReportAttachmentPolicy.format(forTypeIdentifier: "public.png")?.ext, "png")
        XCTAssertNil(ReportAttachmentPolicy.format(forTypeIdentifier: "public.tiff"))
        XCTAssertTrue(ReportAttachmentPolicy.canUploadOriginal(typeIdentifier: "public.png", byteCount: 1024))
        XCTAssertFalse(ReportAttachmentPolicy.canUploadOriginal(typeIdentifier: "public.png", byteCount: ReportAttachmentPolicy.maxBytes + 1))
        XCTAssertFalse(ReportAttachmentPolicy.canUploadOriginal(typeIdentifier: "public.png", byteCount: 0))
        XCTAssertEqual(ReportAttachmentPolicy.fileName(index: 0, ext: "jpg"), "screenshot-1.jpg")
    }
}

final class ContactsL10nTests: XCTestCase {
    func testContactsTableHasSameKeysInBothLanguagesAndNoMissingLookup() throws {
        func keys(_ language: AppLanguage) throws -> Set<String> {
            let bundle = try XCTUnwrap(RedCodeL10n.bundle(for: language))
            let path = try XCTUnwrap(bundle.path(forResource: "L10nContacts", ofType: "strings"))
            let dict = try XCTUnwrap(NSDictionary(contentsOfFile: path) as? [String: String])
            return Set(dict.keys)
        }
        let zh = try keys(.simplifiedChinese)
        let en = try keys(.english)
        XCTAssertEqual(zh, en)
        XCTAssertGreaterThan(zh.count, 80)
        for key in zh {
            XCTAssertNotEqual(RedCodeL10n.string(key, language: .english), key, key)
        }
    }

    func testContactsKeysDoNotCollideWithGeneralTable() throws {
        let bundle = try XCTUnwrap(RedCodeL10n.bundle(for: .english))
        let general = try XCTUnwrap(bundle.path(forResource: "Localizable", ofType: "strings"))
        let generalKeys = Set((NSDictionary(contentsOfFile: general) as? [String: String] ?? [:]).keys)
        let contacts = try XCTUnwrap(bundle.path(forResource: "L10nContacts", ofType: "strings"))
        let contactKeys = Set((NSDictionary(contentsOfFile: contacts) as? [String: String] ?? [:]).keys)
        XCTAssertTrue(generalKeys.isDisjoint(with: contactKeys))
    }
}

/// 同时实现旧接口与 019 带上下文接口的举报客户端桩。
actor StubContextReportAPI: ReportAPIService, ReportContextAPIService {
    private(set) var contexts: [ReportContextOptions] = []
    private(set) var legacySubmissions = 0

    func uploadAttachment(_ payload: ReportAttachmentPayload, token: String) async throws -> String {
        "key-" + payload.fileName
    }

    func createReport(
        targetType: ReportTargetType, targetID: String, content: String, attachmentKeys: [String], token: String
    ) async throws -> String {
        legacySubmissions += 1
        return "ok"
    }

    func createReport(
        targetType: ReportTargetType,
        targetID: String,
        content: String,
        attachmentKeys: [String],
        context: ReportContextOptions,
        token: String
    ) async throws -> String {
        contexts.append(context)
        return "ok"
    }
}
