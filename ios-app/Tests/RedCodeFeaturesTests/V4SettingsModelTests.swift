import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// v4 设置与我的（011 T030）纯逻辑与控制器单测：用户设置读取 / 乐观更新 / 失败回滚 / WebSocket 合并（新者胜）/
/// 重置 / v3 服务端 404 降级；会话分组编辑校验（名称 1～24、图标、上限 20、位标记）、增删改与排序（乐观 + 回滚）；
/// 设置首页入口按版本形态与服务端能力显示；聊天背景选项映射；“我的”页手机号。
@MainActor
final class V4SettingsModelTests: XCTestCase {
    override func setUp() async throws {
        RedCodeL10n.override = .spanish
    }

    override func tearDown() async throws {
        RedCodeL10n.override = nil
    }

    private func date(_ seconds: TimeInterval) -> Date { Date(timeIntervalSince1970: 1_800_000_000 + seconds) }

    // MARK: 用户设置：读取与降级

    func testLoadMarksSupportedAndKeepsServerValues() async {
        let api = V4StubUserSettingsAPI()
        await api.enqueueFetch(.success(UserSettings(phoneVisibility: .nobody, readReceiptsEnabled: false, updatedAt: date(0))))
        let controller = V4UserSettingsController(api: api, token: { "tok" })
        XCTAssertEqual(controller.support, .unknown)
        XCTAssertFalse(controller.showsServerSettings)
        await controller.load()
        XCTAssertEqual(controller.support, .supported)
        XCTAssertTrue(controller.showsServerSettings)
        XCTAssertEqual(controller.settings?.phoneVisibility, .nobody)
        XCTAssertEqual(controller.settings?.readReceiptsEnabled, false)
    }

    /// v3 服务端没有 `/users/me/settings`：404（无业务码）或 405 记为不支持，服务端设置项隐藏。
    func testLoadOnV3ServerHidesServerSettings() async {
        for status in [404, 405] {
            let api = V4StubUserSettingsAPI()
            await api.enqueueFetch(.failure(NetworkFailure.http(statusCode: status, message: "Not Found")))
            let controller = V4UserSettingsController(api: api, token: { "tok" })
            await controller.load()
            XCTAssertEqual(controller.support, .unsupported, "\(status)")
            XCTAssertNil(controller.settings)
            XCTAssertFalse(controller.showsServerSettings)
            // 不支持时修改是空操作，不发请求。
            let saved = await controller.update(UserSettingsPatch(notifyGroup: false))
            XCTAssertFalse(saved)
            let patches = await api.patches
            XCTAssertTrue(patches.isEmpty)
        }
    }

    func testLoadNetworkErrorKeepsUnknownAndLastValue() async {
        let api = V4StubUserSettingsAPI()
        await api.enqueueFetch(.success(UserSettings(notifyGroup: false, updatedAt: date(0))))
        await api.enqueueFetch(.failure(NetworkFailure(kind: .offline, message: "offline")))
        let controller = V4UserSettingsController(api: api, token: { "tok" })
        await controller.load()
        await controller.load()
        XCTAssertEqual(controller.support, .supported)
        XCTAssertEqual(controller.settings?.notifyGroup, false, "断网不清掉已知值")

        let fresh = V4UserSettingsController(api: V4StubUserSettingsAPI(failing: NetworkFailure(kind: .timeout, message: "t")), token: { "tok" })
        await fresh.load()
        XCTAssertEqual(fresh.support, .unknown)
    }

    func testControllerWithoutAPIIsUnsupported() async {
        let controller = V4UserSettingsController(api: nil, token: { "tok" })
        XCTAssertEqual(controller.support, .unsupported)
        await controller.load()
        XCTAssertNil(controller.settings)
    }

    // MARK: 用户设置：乐观更新与回滚

    func testOptimisticUpdateAppliesImmediatelyThenTakesServerResponse() async {
        let api = V4StubUserSettingsAPI()
        await api.enqueueFetch(.success(UserSettings(updatedAt: date(0))))
        let controller = V4UserSettingsController(api: api, token: { "tok" })
        await controller.load()
        await api.holdPatches()
        let task = Task { await controller.update(UserSettingsPatch(lastSeenVisibility: .nobody)) }
        await api.waitForPendingPatch()
        XCTAssertEqual(controller.settings?.lastSeenVisibility, .nobody, "请求返回前界面已改")
        await api.releasePatch(.success(UserSettings(lastSeenVisibility: .nobody, notifyPrivate: false, updatedAt: date(5))))
        let saved = await task.value
        XCTAssertTrue(saved)
        XCTAssertEqual(controller.settings?.notifyPrivate, false, "以服务端返回的完整设置为准")
        XCTAssertEqual(controller.settings?.updatedAt, date(5))
        let patches = await api.patches
        XCTAssertEqual(patches, [UserSettingsPatch(lastSeenVisibility: .nobody)])
        XCTAssertNil(controller.message)
    }

    func testFailedUpdateRollsBackAndShowsMessage() async {
        let api = V4StubUserSettingsAPI()
        await api.enqueueFetch(.success(UserSettings(readReceiptsEnabled: true, updatedAt: date(0))))
        await api.enqueuePatch(.failure(NetworkFailure(kind: .server, message: "boom", statusCode: 500)))
        let controller = V4UserSettingsController(api: api, token: { "tok" })
        await controller.load()
        let saved = await controller.update(UserSettingsPatch(readReceiptsEnabled: false))
        XCTAssertFalse(saved)
        XCTAssertEqual(controller.settings?.readReceiptsEnabled, true, "失败回滚到原值")
        XCTAssertEqual(controller.message, RedCodeL10n.string("v4_settings_save_failed"))
        controller.clearMessage()
        XCTAssertNil(controller.message)
    }

    /// 保存期间其它设备改了同一字段（WS 推送更新）：失败回滚不覆盖较新的值；未被覆盖的字段照常回滚。
    func testRollbackDoesNotClobberNewerRemoteValue() {
        let previous = UserSettings(phoneVisibility: .contacts, notifyGroup: true, updatedAt: date(0))
        let patch = UserSettingsPatch(phoneVisibility: .nobody, notifyGroup: false)
        let optimistic = previous.applying(patch)
        var current = optimistic
        current.phoneVisibility = .everyone // 其它端写入的新值
        let reverted = V4UserSettingsController.rollback(current: current, optimistic: optimistic, previous: previous, patch: patch)
        XCTAssertEqual(reverted.phoneVisibility, .everyone)
        XCTAssertEqual(reverted.notifyGroup, true)
    }

    func testRollbackOnlyTouchesPatchedFields() {
        let previous = UserSettings(notifyPrivate: true, notifyShowPreview: true)
        let patch = UserSettingsPatch(notifyShowPreview: false)
        let optimistic = previous.applying(patch)
        var current = optimistic
        current.notifyPrivate = false
        let reverted = V4UserSettingsController.rollback(current: current, optimistic: optimistic, previous: previous, patch: patch)
        XCTAssertEqual(reverted.notifyShowPreview, true)
        XCTAssertEqual(reverted.notifyPrivate, false, "未在本次修改里的字段不动")
    }

    // MARK: 用户设置：多端合并

    func testWebSocketMergeNewerWinsOlderIgnored() async {
        let api = V4StubUserSettingsAPI()
        await api.enqueueFetch(.success(UserSettings(notifyGroup: true, updatedAt: date(10))))
        let controller = V4UserSettingsController(api: api, token: { "tok" })
        await controller.load()
        controller.apply(event: UserSettingsUpdateEvent(settings: UserSettings(notifyGroup: false, updatedAt: date(5)), roomNotificationsReset: false))
        XCTAssertEqual(controller.settings?.notifyGroup, true, "旧事件不覆盖")
        controller.apply(event: UserSettingsUpdateEvent(settings: UserSettings(notifyGroup: false, updatedAt: date(20)), roomNotificationsReset: false))
        XCTAssertEqual(controller.settings?.notifyGroup, false, "新事件覆盖")
        XCTAssertEqual(controller.settings?.updatedAt, date(20))
    }

    func testMergeRules() {
        let older = UserSettings(notifyGroup: false, updatedAt: date(1))
        let newer = UserSettings(notifyGroup: true, updatedAt: date(2))
        let undated = UserSettings(notifyGroup: false)
        XCTAssertEqual(V4UserSettingsController.merged(current: nil, incoming: older), older)
        XCTAssertEqual(V4UserSettingsController.merged(current: older, incoming: newer), newer)
        XCTAssertEqual(V4UserSettingsController.merged(current: newer, incoming: older), newer)
        XCTAssertEqual(V4UserSettingsController.merged(current: newer, incoming: newer), newer, "相同时间取后到的")
        XCTAssertEqual(V4UserSettingsController.merged(current: newer, incoming: undated), newer, "没有时间的默认值不覆盖已保存的")
        XCTAssertEqual(V4UserSettingsController.merged(current: undated, incoming: older), older)
    }

    func testEventWithNotificationResetTriggersChatListRefresh() async {
        let controller = V4UserSettingsController(api: V4StubUserSettingsAPI(), token: { "tok" })
        var resets = 0
        controller.onRoomNotificationsReset = { resets += 1 }
        controller.apply(event: UserSettingsUpdateEvent(settings: UserSettings(updatedAt: date(1)), roomNotificationsReset: true))
        controller.apply(event: UserSettingsUpdateEvent(settings: UserSettings(updatedAt: date(2)), roomNotificationsReset: false))
        XCTAssertEqual(resets, 1)
        XCTAssertEqual(controller.support, .supported, "收到事件即说明服务端支持")
    }

    func testLinkPreviewSendingMirrorFollowsSettings() async {
        let api = V4StubUserSettingsAPI()
        await api.enqueueFetch(.success(UserSettings(linkPreviewEnabled: false, updatedAt: date(0))))
        await api.enqueuePatch(.failure(NetworkFailure(kind: .offline, message: "x")))
        let controller = V4UserSettingsController(api: api, token: { "tok" })
        var values: [Bool] = []
        controller.onLinkPreviewEnabledChange = { values.append($0) }
        await controller.load()
        await controller.update(UserSettingsPatch(linkPreviewEnabled: true))
        XCTAssertEqual(values, [false, true, false], "读取 → 乐观开启 → 失败回滚")
    }

    func testResetNotificationsAppliesResultAndNotifies() async {
        let api = V4StubUserSettingsAPI()
        await api.enqueueFetch(.success(UserSettings(notifyPrivate: false, notifyGroup: false, updatedAt: date(0))))
        await api.setResetResult(.success(UserSettingsResetResult(settings: UserSettings(updatedAt: date(1)), roomsReset: 3)))
        let controller = V4UserSettingsController(api: api, token: { "tok" })
        var resets = 0
        controller.onRoomNotificationsReset = { resets += 1 }
        await controller.load()
        let ok = await controller.resetNotifications()
        XCTAssertTrue(ok)
        XCTAssertEqual(controller.settings?.notifyPrivate, true)
        XCTAssertEqual(controller.settings?.notifyGroup, true)
        XCTAssertEqual(resets, 1)
        XCTAssertEqual(controller.message, RedCodeL10n.string("v4_notifications_reset_done"))
    }

    func testLogoutResetClearsSettings() async {
        let api = V4StubUserSettingsAPI()
        await api.enqueueFetch(.success(UserSettings(updatedAt: date(0))))
        let controller = V4UserSettingsController(api: api, token: { "tok" })
        await controller.load()
        controller.reset()
        XCTAssertNil(controller.settings)
        XCTAssertEqual(controller.support, .unknown)
    }

    // MARK: 分组编辑校验

    func testFolderNameValidation() {
        XCTAssertEqual(V4ChatFolderRules.validate(ChatFolderDraft(name: "   ")), .nameEmpty)
        XCTAssertNil(V4ChatFolderRules.validate(ChatFolderDraft(name: String(repeating: "a", count: 24))))
        XCTAssertEqual(V4ChatFolderRules.validate(ChatFolderDraft(name: String(repeating: "a", count: 25))), .nameTooLong)
        // 首尾空白不计入。
        XCTAssertNil(V4ChatFolderRules.validate(ChatFolderDraft(name: "  " + String(repeating: "ñ", count: 24) + "  ")))
        // 按 Unicode 标量计（与服务端 Rust `chars().count()` 一致）：👨‍👩‍👧 是 5 个标量。
        XCTAssertEqual(V4ChatFolderRules.length("👨‍👩‍👧"), 5)
        XCTAssertEqual(V4ChatFolderRules.validate(ChatFolderDraft(name: String(repeating: "👨‍👩‍👧", count: 5))), .nameTooLong)
        XCTAssertNil(V4ChatFolderRules.validate(ChatFolderDraft(name: "Trabajo", emoji: String(repeating: "💼", count: 16))))
        XCTAssertEqual(V4ChatFolderRules.validate(ChatFolderDraft(name: "Trabajo", emoji: String(repeating: "💼", count: 17))), .emojiTooLong)
        let manyRooms = (0...200).map { "r\($0)" }
        XCTAssertEqual(V4ChatFolderRules.validate(ChatFolderDraft(name: "A", includeRoomIDs: manyRooms)), .tooManyRooms)
        XCTAssertEqual(V4ChatFolderRules.validate(ChatFolderDraft(name: "A", excludeRoomIDs: manyRooms)), .tooManyRooms)
    }

    func testFolderLimitAndBitFlags() {
        XCTAssertTrue(V4ChatFolderRules.canCreate(existing: 19, max: 20))
        XCTAssertFalse(V4ChatFolderRules.canCreate(existing: 20, max: 20))
        XCTAssertEqual(V4ChatFolderRules.defaultMaxFolders, 20)
        // 位标记与服务端一致：1 私聊、2 群聊、4 未读、8 客户、16 已静音；排除 1 已静音、2 已读、4 已归档。
        XCTAssertEqual(V4ChatFolderRules.includeOptions.map(\.0.rawValue), [1, 2, 4, 8, 16])
        XCTAssertEqual(V4ChatFolderRules.excludeOptions.map(\.0.rawValue), [1, 2, 4])
        var draft = ChatFolderDraft(name: "A")
        draft.includeTypes.formSymmetricDifference(.groups)
        draft.includeTypes.formSymmetricDifference(.customers)
        XCTAssertEqual(draft.includeTypes.rawValue, 10)
        draft.includeTypes.formSymmetricDifference(.groups)
        XCTAssertEqual(draft.includeTypes.rawValue, 8)
        XCTAssertTrue(V4ChatFolderRules.hasNoInclusion(ChatFolderDraft(name: "A", excludeFlags: [.archived])))
        XCTAssertFalse(V4ChatFolderRules.hasNoInclusion(ChatFolderDraft(name: "A", includeRoomIDs: ["r"])))
        XCTAssertEqual(V4ChatFolderRules.Issue.limitReached(20).message, "Puedes crear hasta 20 carpetas.")
    }

    func testFolderSummary() {
        XCTAssertEqual(V4ChatFolderRules.summary(of: ChatFolderDraft(name: "A")), "Sin condiciones")
        let draft = ChatFolderDraft(
            name: "A", includeTypes: [.privateChats, .groups], includeRoomIDs: ["r1", "r2"], excludeFlags: [.muted, .archived]
        )
        XCTAssertEqual(V4ChatFolderRules.summary(of: draft), "Chats privados, Grupos · 2 chats · Excluye Silenciados, Archivados")
    }

    func testMovingMatchesOnMoveSemantics() {
        let ids = ["a", "b", "c", "d"]
        XCTAssertEqual(V4ChatFolderRules.moving(ids, from: [0], to: 3), ["b", "c", "a", "d"])
        XCTAssertEqual(V4ChatFolderRules.moving(ids, from: [3], to: 0), ["d", "a", "b", "c"])
        XCTAssertEqual(V4ChatFolderRules.moving(ids, from: [1], to: 4), ["a", "c", "d", "b"])
        XCTAssertEqual(V4ChatFolderRules.moving(ids, from: [2], to: 2), ids)
    }

    // MARK: 分组增删改与排序

    private func makeFolderManager(
        folders: [ChatFolder],
        api: V4StubFolderAPI = V4StubFolderAPI()
    ) async throws -> (V4ChatFolderManager, ChatListController, V4StubAPI, V4StubFolderAPI) {
        let listAPI = V4StubAPI()
        await listAPI.enqueueFolders(.success(ChatFoldersPage(folders: folders, serverTime: "T1", maxFolders: 20)))
        let list = ChatListController(
            api: V4StubChatAPI(),
            cacheStore: GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            v4API: listAPI
        )
        await list.refreshFolders(token: "tok")
        return (V4ChatFolderManager(listController: list, api: api, token: { "tok" }), list, listAPI, api)
    }

    private func folder(_ id: String, _ position: Int, updated: TimeInterval = 0) -> ChatFolder {
        ChatFolder(id: id, name: id.uppercased(), position: position, updatedAt: date(updated))
    }

    func testCreateAppliesToChatListAndCountsTowardLimit() async throws {
        let api = V4StubFolderAPI()
        await api.setCreateResult(.success(ChatFolder(id: "n", name: "Nuevo", includeTypes: [.groups], position: 2, updatedAt: date(9))))
        let (manager, list, _, _) = try await makeFolderManager(folders: [folder("a", 0), folder("b", 1)], api: api)
        let failure = await manager.create(ChatFolderDraft(name: " Nuevo ", includeTypes: [.groups]))
        XCTAssertNil(failure)
        XCTAssertEqual(list.folders.map(\.id), ["a", "b", "n"], "会话列表的分组胶囊立即出现")
        let created = await api.created
        XCTAssertEqual(created.first?.name, " Nuevo ")
    }

    func testCreateBlockedLocallyAtLimitAndOnServerLimit() async throws {
        let full = (0..<20).map { folder("f\($0)", $0) }
        let (manager, _, _, api) = try await makeFolderManager(folders: full)
        XCTAssertFalse(manager.canCreate)
        let local = await manager.create(ChatFolderDraft(name: "X"))
        XCTAssertEqual(local, .invalid(.limitReached(20)))
        let calls = await api.created
        XCTAssertTrue(calls.isEmpty, "到上限时不发请求")

        let serverAPI = V4StubFolderAPI()
        await serverAPI.setCreateResult(.failure(NetworkFailure(kind: .unknown, message: "limit", statusCode: 422, serverCode: 50001)))
        let (other, _, _, _) = try await makeFolderManager(folders: [folder("a", 0)], api: serverAPI)
        let remote = await other.create(ChatFolderDraft(name: "X"))
        XCTAssertEqual(remote, .invalid(.limitReached(20)), "另一台设备已建满时服务端 50001")
    }

    func testCreateRejectsInvalidNameWithoutRequest() async throws {
        let (manager, _, _, api) = try await makeFolderManager(folders: [])
        let failure = await manager.create(ChatFolderDraft(name: ""))
        XCTAssertEqual(failure, .invalid(.nameEmpty))
        let calls = await api.created
        XCTAssertTrue(calls.isEmpty)
    }

    func testUpdateOfFolderDeletedElsewhereRefreshesList() async throws {
        let api = V4StubFolderAPI()
        await api.setUpdateResult(.failure(NetworkFailure(kind: .notFound, message: "x", statusCode: 404, serverCode: 40401)))
        let (manager, list, listAPI, _) = try await makeFolderManager(folders: [folder("a", 0), folder("b", 1)], api: api)
        await listAPI.enqueueFolders(.success(ChatFoldersPage(
            folders: [ChatFolder(id: "b", name: "B", position: 1, updatedAt: date(3), deletedAt: date(3))],
            serverTime: "T2"
        )))
        let failure = await manager.update(id: "b", draft: ChatFolderDraft(name: "B2"))
        XCTAssertEqual(failure, .notFound)
        XCTAssertEqual(list.folders.map(\.id), ["a"], "已重新同步并移除")
    }

    func testDeleteRemovesFolder() async throws {
        let api = V4StubFolderAPI()
        await api.setDeleteResult(.success(ChatFolder(id: "a", name: "A", updatedAt: date(4), deletedAt: date(4))))
        let (manager, list, _, _) = try await makeFolderManager(folders: [folder("a", 0), folder("b", 1)], api: api)
        let failure = await manager.delete(id: "a")
        XCTAssertNil(failure)
        XCTAssertEqual(list.folders.map(\.id), ["b"])
    }

    func testMoveIsOptimisticAndRollsBackOnFailure() async throws {
        let api = V4StubFolderAPI()
        await api.holdReorder()
        let (manager, list, _, _) = try await makeFolderManager(folders: [folder("a", 0), folder("b", 1), folder("c", 2)], api: api)
        let task = Task { await manager.move(from: [0], to: 3) }
        await api.waitForPendingReorder()
        XCTAssertEqual(list.folders.map(\.id), ["b", "c", "a"], "请求返回前已按新顺序显示")
        XCTAssertEqual(V4ChatFolderFilter.list(folders: list.folders, support: .supported).suffix(3).map(\.id), [
            "folder-b", "folder-c", "folder-a",
        ], "会话列表胶囊顺序同步变化")
        await api.releaseReorder(.failure(NetworkFailure(kind: .offline, message: "offline")))
        let failure = await task.value
        XCTAssertNotNil(failure)
        XCTAssertEqual(list.folders.map(\.id), ["a", "b", "c"], "失败回滚")
        let orders = await api.orders
        XCTAssertEqual(orders, [["b", "c", "a"]])
    }

    func testMoveTakesServerOrder() async throws {
        let api = V4StubFolderAPI()
        await api.setReorderResult(.success([folder("c", 0, updated: 5), folder("a", 1, updated: 5), folder("b", 2)]))
        let (manager, list, _, _) = try await makeFolderManager(folders: [folder("a", 0), folder("b", 1), folder("c", 2)], api: api)
        let failure = await manager.move(from: [2], to: 0)
        XCTAssertNil(failure)
        XCTAssertEqual(list.folders.map(\.id), ["c", "a", "b"])
        XCTAssertEqual(list.folders.map(\.position), [0, 1, 2])
    }

    func testFolderManagerOnV3ServerReportsUnsupported() async throws {
        let api = V4StubFolderAPI()
        await api.setCreateResult(.failure(NetworkFailure.http(statusCode: 405, message: "Method Not Allowed")))
        let (manager, _, _, _) = try await makeFolderManager(folders: [], api: api)
        let failure = await manager.create(ChatFolderDraft(name: "A"))
        XCTAssertEqual(failure, .unsupported)
        let noAPI = V4ChatFolderManager(listController: manager.listController, api: nil, token: { "tok" })
        let missing = await noAPI.create(ChatFolderDraft(name: "A"))
        XCTAssertEqual(missing, .unsupported)
    }

    // MARK: 设置首页入口

    func testLanguageEntryOnlyInNormalEdition() {
        let normal = V4SettingsEntry.visibleSections(edition: .normal, foldersSupport: .supported, hasFavorites: true, hasNetworkDiagnostics: true)
        XCTAssertTrue(normal.joined().contains(.language))
        let spanish = V4SettingsEntry.visibleSections(
            edition: .spanishFixed, foldersSupport: .supported, hasFavorites: true, hasNetworkDiagnostics: true
        )
        XCTAssertFalse(spanish.joined().contains(.language), "西语固定版没有语言入口")
        XCTAssertEqual(Set(normal.joined()).subtracting(spanish.joined()), [.language])
    }

    func testServerDependentEntriesHideOnV3Server() {
        for support in [V4ChatServerSupport.unsupported, .unknown] {
            let sections = V4SettingsEntry.visibleSections(edition: .normal, foldersSupport: support, hasFavorites: false, hasNetworkDiagnostics: false)
            let entries = Array(sections.joined())
            XCTAssertFalse(entries.contains(.folders))
            XCTAssertFalse(entries.contains(.favorites))
            XCTAssertFalse(entries.contains(.networkDiagnostics))
            // 本机项与现有入口照常。
            for entry in [V4SettingsEntry.notifications, .privacy, .data, .appearance, .accountSecurity, .about] {
                XCTAssertTrue(entries.contains(entry), "\(entry)")
            }
            XCTAssertFalse(sections.contains { $0.isEmpty })
        }
    }

    /// 019 FR-030：自动翻译入口只在权益开通时显示，位置在语言之后。
    func testAutoTranslationEntryFollowsEntitlement() {
        let hidden = V4SettingsEntry.visibleSections(edition: .normal, foldersSupport: .supported, hasFavorites: true, hasNetworkDiagnostics: true)
        XCTAssertFalse(hidden.joined().contains(.autoTranslate), "默认（未开通）不显示")
        let shown = V4SettingsEntry.visibleSections(
            edition: .normal, foldersSupport: .supported, hasFavorites: true, hasNetworkDiagnostics: true, hasAutoTranslation: true
        )
        let entries = Array(shown.joined())
        XCTAssertEqual(entries.firstIndex(of: .autoTranslate), entries.firstIndex(of: .language).map { $0 + 1 })
        XCTAssertEqual(Set(entries).subtracting(hidden.joined()), [.autoTranslate])
    }

    func testEntriesHaveIconsAndLocalizedTitles() {
        for entry in V4SettingsEntry.allCases {
            XCTAssertNotNil(V4IconPaths.all[entry.iconName], entry.iconName)
            XCTAssertNotEqual(entry.title, entry.titleKey, "\(entry) 缺少文案")
        }
        XCTAssertEqual(Set(V4SettingsEntry.sections.joined()), Set(V4SettingsEntry.allCases))
    }

    // MARK: 外观与我的

    func testWallpaperOptionRoundTrip() {
        for option in V4ChatWallpaperOption.allCases {
            XCTAssertEqual(V4ChatWallpaperOption.from(option.preference), option)
        }
        XCTAssertEqual(V4ChatWallpaperOption.classic.preference, .default)
        XCTAssertNil(V4ChatWallpaperOption.from(ChatBackgroundPreference(kind: .preset, value: "blue")), "v3 纯色预设沿用 v3 画法")
        XCTAssertNil(V4ChatWallpaperOption.from(ChatBackgroundPreference(kind: .customImage, value: "x")))
        XCTAssertNil(V4ChatWallpaperOption.from(ChatBackgroundPreference(kind: .preset, value: "v4_unknown")))
    }

    func testFontScaleSlider() {
        XCTAssertEqual(V4FontScale.fromSlider(-1), .small)
        XCTAssertEqual(V4FontScale.fromSlider(1.4), .standard)
        XCTAssertEqual(V4FontScale.fromSlider(2.6), .extraLarge)
        XCTAssertEqual(V4FontScale.fromSlider(9), .extraLarge)
        XCTAssertEqual(V4FontScale.allCases.map(\.sliderIndex), [0, 1, 2, 3])
    }

    func testMinePhoneFromAccount() {
        XCTAssertEqual(V4MineInfo.phone(for: AuthUser(id: "u", username: "525512345678")), "+525512345678")
        XCTAssertEqual(V4MineInfo.phone(for: AuthUser(id: "u", username: "lucia")), nil)
        XCTAssertEqual(V4MineInfo.phone(for: AuthUser(id: "u", username: "lucia", phone: "5255")), "+5255")
        XCTAssertEqual(V4MineInfo.phone(for: AuthUser(id: "u", username: "12345")), nil, "少于 6 位不是手机号")
        XCTAssertNil(V4MineInfo.phone(for: nil))
    }

    func testPrivacyOptionTitles() {
        XCTAssertEqual(UserSettings.Visibility.allCases.map(\.title), ["Todos", "Mis contactos", "Nadie"])
        XCTAssertEqual(UserSettings.FriendRequestPolicy.allCases.map(\.title), ["Todos", "Amigos de amigos", "Nadie"])
    }

    // MARK: 实时事件

    /// WebSocket：重新认证时重读设置（断线期间的修改），`user_settings_update` 交给设置控制器按 `updated_at` 合并。
    func testRealtimeControllerRoutesUserSettingsEvents() async throws {
        let api = V4StubUserSettingsAPI()
        await api.enqueueFetch(.success(UserSettings(notifyGroup: true, updatedAt: date(1))))
        let settings = V4UserSettingsController(api: api, token: { "tok" })
        let list = ChatListController(
            api: V4StubChatAPI(),
            cacheStore: GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            v4API: V4StubAPI()
        )
        let socket = V4StubWebSocket()
        let realtime = ChatRealtimeController(
            webSocket: socket,
            listController: list,
            messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        )
        realtime.userSettingsHandler = { update in
            if let update { settings.apply(event: update) } else { await settings.load() }
        }
        await realtime.start(token: "tok", currentUserID: "me")
        await socket.emit(WebSocketServerEvent(type: "authed", fields: ["user_id": .string("me")]))
        try await v4WaitUntil { settings.settings?.notifyGroup == true }

        await socket.emit(WebSocketServerEvent(type: "user_settings_update", fields: [
            "notify_group": .bool(false), "phone_visibility": .number(2), "updated_at": .string("2028-01-01T08:00:00Z"),
        ]))
        try await v4WaitUntil { settings.settings?.notifyGroup == false }
        XCTAssertEqual(settings.settings?.phoneVisibility, .nobody)

        // 较旧的推送（乱序到达）不覆盖。
        await socket.emit(WebSocketServerEvent(type: "user_settings_update", fields: [
            "notify_group": .bool(true), "updated_at": .string("2028-01-01T07:59:59Z"),
        ]))
        await socket.emit(WebSocketServerEvent(type: "user_settings_update", fields: [
            "notify_private": .bool(false), "notify_group": .bool(false), "phone_visibility": .number(2),
            "updated_at": .string("2028-01-01T08:00:01Z"),
        ]))
        try await v4WaitUntil { settings.settings?.notifyPrivate == false }
        XCTAssertEqual(settings.settings?.notifyGroup, false)
        await realtime.stop()
    }

    func testUserSettingsUpdateEventParsing() {
        let event = WebSocketServerEvent(type: "user_settings_update", fields: [
            "last_seen_visibility": .number(2),
            "phone_visibility": .number(0),
            "friend_request_policy": .number(1),
            "discoverable_by_phone": .bool(false),
            "read_receipts_enabled": .bool(false),
            "notify_private": .bool(true),
            "notify_group": .bool(false),
            "notify_show_preview": .bool(true),
            "link_preview_enabled": .bool(false),
            "updated_at": .string("2026-11-20T10:00:00.123456Z"),
            "room_notifications_reset": .bool(true),
        ])
        let parsed = UserSettingsUpdateEvent(event: event)
        XCTAssertEqual(parsed?.settings.lastSeenVisibility, .nobody)
        XCTAssertEqual(parsed?.settings.friendRequestPolicy, .friendsOfFriends)
        XCTAssertEqual(parsed?.settings.discoverableByPhone, false)
        XCTAssertEqual(parsed?.settings.notifyGroup, false)
        XCTAssertNotNil(parsed?.settings.updatedAt)
        XCTAssertEqual(parsed?.roomNotificationsReset, true)
        XCTAssertNil(UserSettingsUpdateEvent(event: WebSocketServerEvent(type: "chat_folders_update")))
    }
}

// MARK: - 测试替身

actor V4StubUserSettingsAPI: UserSettingsAPIService {
    private var fetchResults: [Result<UserSettings, Error>] = []
    private var patchResults: [Result<UserSettings, Error>] = []
    private var resetResult: Result<UserSettingsResetResult, Error> = .success(UserSettingsResetResult(settings: UserSettings(), roomsReset: 0))
    private let failing: Error?
    private(set) var patches: [UserSettingsPatch] = []
    private var holding = false
    private var pending: CheckedContinuation<UserSettings, Error>?
    private var pendingWaiters: [CheckedContinuation<Void, Never>] = []

    init(failing: Error? = nil) { self.failing = failing }

    func enqueueFetch(_ result: Result<UserSettings, Error>) { fetchResults.append(result) }
    func enqueuePatch(_ result: Result<UserSettings, Error>) { patchResults.append(result) }
    func setResetResult(_ result: Result<UserSettingsResetResult, Error>) { resetResult = result }
    func holdPatches() { holding = true }

    func waitForPendingPatch() async {
        if pending != nil { return }
        await withCheckedContinuation { pendingWaiters.append($0) }
    }

    func releasePatch(_ result: Result<UserSettings, Error>) {
        pending?.resume(with: result)
        pending = nil
    }

    func fetchUserSettings(token: String) async throws -> UserSettings {
        if let failing { throw failing }
        guard !fetchResults.isEmpty else { return UserSettings() }
        return try fetchResults.removeFirst().get()
    }

    func updateUserSettings(_ patch: UserSettingsPatch, token: String) async throws -> UserSettings {
        patches.append(patch)
        if holding {
            return try await withCheckedThrowingContinuation { continuation in
                pending = continuation
                pendingWaiters.forEach { $0.resume() }
                pendingWaiters = []
            }
        }
        guard !patchResults.isEmpty else { return UserSettings().applying(patch) }
        return try patchResults.removeFirst().get()
    }

    func resetNotificationSettings(token: String) async throws -> UserSettingsResetResult {
        try resetResult.get()
    }
}

actor V4StubFolderAPI: ChatFolderManagementAPIService {
    private var createResult: Result<ChatFolder, Error> = .success(ChatFolder(id: "new", name: "New"))
    private var updateResult: Result<ChatFolder, Error>?
    private var deleteResult: Result<ChatFolder, Error>?
    private var reorderResult: Result<[ChatFolder], Error> = .success([])
    private(set) var created: [ChatFolderDraft] = []
    private(set) var orders: [[String]] = []
    private var holding = false
    private var pending: CheckedContinuation<[ChatFolder], Error>?
    private var waiters: [CheckedContinuation<Void, Never>] = []

    func setCreateResult(_ result: Result<ChatFolder, Error>) { createResult = result }
    func setUpdateResult(_ result: Result<ChatFolder, Error>) { updateResult = result }
    func setDeleteResult(_ result: Result<ChatFolder, Error>) { deleteResult = result }
    func setReorderResult(_ result: Result<[ChatFolder], Error>) { reorderResult = result }
    func holdReorder() { holding = true }

    func waitForPendingReorder() async {
        if pending != nil { return }
        await withCheckedContinuation { waiters.append($0) }
    }

    func releaseReorder(_ result: Result<[ChatFolder], Error>) {
        pending?.resume(with: result)
        pending = nil
    }

    func createChatFolder(_ draft: ChatFolderDraft, token: String) async throws -> ChatFolder {
        created.append(draft)
        return try createResult.get()
    }

    func updateChatFolder(id: String, draft: ChatFolderDraft, token: String) async throws -> ChatFolder {
        if let updateResult { return try updateResult.get() }
        return ChatFolder(id: id, name: draft.name)
    }

    func deleteChatFolder(id: String, token: String) async throws -> ChatFolder {
        if let deleteResult { return try deleteResult.get() }
        return ChatFolder(id: id, name: "", deletedAt: Date())
    }

    func reorderChatFolders(ids: [String], token: String) async throws -> [ChatFolder] {
        orders.append(ids)
        if holding {
            return try await withCheckedThrowingContinuation { continuation in
                pending = continuation
                waiters.forEach { $0.resume() }
                waiters = []
            }
        }
        return try reorderResult.get()
    }
}
