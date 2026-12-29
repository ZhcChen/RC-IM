import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 019 共享层：权益可见性决策、删除 / 撤回 / 删除聊天、实时事件、二维码解析、存储统计、反馈日志脱敏。
final actor FakeGapsAPI: MessagingGapsAPIService {
    var hidden: [[String]] = []
    var recalled: [[String]] = []
    var deletedChats: [(String, ChatDeleteOptions)] = []
    var hideError: Error?
    var archived: [ChatSummary] = []
    var peerEvents = RoomPeerEvents.empty
    var mediaPage = RoomMediaPage(kind: .media)
    var qrToken = UserQRToken(token: "AbCdEfGhIjKlMnOpQrStUv")
    var cardError: Error?
    var cardSources: [UserQRCardSource] = []
    var exceptions: [PrivacyExceptionList] = []
    var replaceError: Error?
    var muteCalls: [(String, ChatMuteDuration?)] = []
    var muteError: Error?

    func setMuteError(_ error: Error?) { muteError = error }
    func setHideError(_ error: Error?) { hideError = error }
    func setArchived(_ chats: [ChatSummary]) { archived = chats }
    func setMediaPage(_ page: RoomMediaPage) { mediaPage = page }
    func setCardError(_ error: Error?) { cardError = error }
    func setPeerEvents(_ events: RoomPeerEvents) { peerEvents = events }
    func setReplaceError(_ error: Error?) { replaceError = error }

    func hideMessages(roomID: String, messageIDs: [String], token: String) async throws -> MessageHideResult {
        if let hideError { throw hideError }
        hidden.append(messageIDs)
        return MessageHideResult(roomID: roomID, hiddenIDs: messageIDs)
    }

    func recallMessages(roomID: String, messageIDs: [String], token: String) async throws -> MessageRecallBatchResult {
        recalled.append(messageIDs)
        let ok = messageIDs.filter { $0 != "forbidden" }
        return MessageRecallBatchResult(roomID: roomID, recalledIDs: ok, skipped: messageIDs.filter { $0 == "forbidden" }.map { .init(id: $0, reason: .forbidden) })
    }

    func deleteChat(roomID: String, options: ChatDeleteOptions, token: String) async throws -> ChatDeleteResult {
        deletedChats.append((roomID, options))
        return ChatDeleteResult(roomID: roomID, forBoth: options.forBoth, leftGroup: options.leaveGroup)
    }

    func fetchArchivedChats(token: String) async throws -> [ChatSummary] { archived }
    func fetchPeerEvents(roomID: String, token: String) async throws -> RoomPeerEvents { peerEvents }

    func updateNotificationSettings(roomID: String, mode: ChatNotificationMode, muteDuration: ChatMuteDuration?, token: String) async throws -> ChatNotificationSettingsResult {
        muteCalls.append((roomID, muteDuration))
        if let muteError { throw muteError }
        return ChatNotificationSettingsResult(notificationSettings: mode.wireValue, mutedUntil: muteDuration?.seconds.map { Date().addingTimeInterval(TimeInterval($0)) })
    }

    func fetchRoomMedia(roomID: String, kind: RoomMediaKind, before: String?, limit: Int, token: String) async throws -> RoomMediaPage { mediaPage }
    func fetchQRToken(token: String) async throws -> UserQRToken { qrToken }

    func resetQRToken(token: String) async throws -> UserQRToken {
        qrToken = UserQRToken(token: "NewTokenNewTokenNewTok")
        return qrToken
    }

    func fetchQRUserCard(source: UserQRCardSource, token: String) async throws -> QRUserCard {
        cardSources.append(source)
        if let cardError { throw cardError }
        return QRUserCard(id: "u2", nickname: "Bob", username: "bob")
    }

    func fetchPrivacyExceptions(rule: PrivacyExceptionRule?, token: String) async throws -> [PrivacyExceptionList] { exceptions }

    func replacePrivacyExceptions(_ list: PrivacyExceptionList, token: String) async throws -> PrivacyExceptionList {
        if let replaceError { throw replaceError }
        return list
    }

    func updateTranslationPreference(_ preference: RoomTranslationPreference, token: String) async throws -> RoomTranslationPreference { preference }
    func updateSignature(_ signature: String, token: String) async throws {}
    func fetchSignature(userID: String, token: String) async throws -> String? { nil }
}

private final class FakeEntitlementsAPI: EntitlementsAPIService, @unchecked Sendable {
    var next: AccountEntitlements
    init(_ next: AccountEntitlements) { self.next = next }
    func fetchEntitlements(token: String) async throws -> AccountEntitlements { next }
}

private func message(
    _ id: String,
    sender: String = "u2",
    content: String = "hola",
    deleted: Bool = false,
    reason: ChatMessageDeletedReason? = nil,
    admin: Bool = false,
    at seconds: TimeInterval = 100
) -> ChatMessage {
    ChatMessage(
        id: id, roomID: "r1", senderID: sender, senderName: sender, content: content,
        timestamp: Date(timeIntervalSince1970: seconds), isDeleted: deleted, recalledByAdmin: admin,
        parts: content.isEmpty ? [] : [ChatMessagePart(position: 0, partType: .text, text: content, attachment: nil)],
        meta: ChatMessageMeta(deletedReason: reason)
    )
}

private let entitled = AccountEntitlements(values: ["msg.view_recalled": .bool(true), "chat.peer_history_view": .bool(true)], plans: [EntitlementPlan(code: "zh_customer")])

final class MessagingGapsControllerTests: XCTestCase {
    // MARK: 权益可见性

    func testRetentionPolicyMatrix() {
        let none = MessageRetentionPolicy.hidden
        let recallOnly = MessageRetentionPolicy(viewRecalled: true, peerHistoryView: false)
        let peerOnly = MessageRetentionPolicy(viewRecalled: false, peerHistoryView: true)
        let both = MessageRetentionPolicy(viewRecalled: true, peerHistoryView: true)

        let recalled = message("m", deleted: true, reason: .recalled)
        let admin = message("m", deleted: true, reason: .recalledByAdmin, admin: true)
        let forBoth = message("m", deleted: true, reason: .deletedForBoth)
        let cleared = message("m", deleted: true, reason: .historyCleared)
        let purged = message("m", deleted: true, reason: .accountPurged)
        let emptyRecall = message("m", content: "", deleted: true, reason: .recalled)

        XCTAssertFalse(none.showsOriginal(recalled), "未开通不显示任何原文")
        XCTAssertTrue(recallOnly.showsOriginal(recalled))
        XCTAssertFalse(peerOnly.showsOriginal(recalled))
        XCTAssertFalse(both.showsOriginal(admin), "管理员撤回只显示占位")
        XCTAssertTrue(recallOnly.showsOriginal(forBoth), "为对方删除：任一权益即可")
        XCTAssertTrue(peerOnly.showsOriginal(forBoth))
        XCTAssertFalse(recallOnly.showsOriginal(cleared))
        XCTAssertTrue(peerOnly.showsOriginal(cleared))
        XCTAssertFalse(both.showsOriginal(purged))
        XCTAssertFalse(both.showsOriginal(emptyRecall), "没有内容时只显示占位")
        XCTAssertFalse(both.showsOriginal(message("m")), "未删除消息不算保留原文")

        XCTAssertEqual(both.label(for: recalled), .recalled)
        XCTAssertEqual(both.label(for: forBoth), .peerDeletedChat)
        XCTAssertEqual(both.label(for: cleared), .peerClearedHistory)
        XCTAssertNil(both.label(for: admin))
        XCTAssertEqual(RetainedMessageLabel.recalled.text, RedCodeL10n.string("v4_retained_recalled"))
    }

    func testStrippedMessageRemovesContentPartsAndRawPayload() throws {
        let raw = try JSONDecoder().decode(ChatMessage.self, from: Data(#"{"id":"m","room_id":"r1","sender_id":"u","content":"secret","is_deleted":true,"deleted_reason":1}"#.utf8))
        XCTAssertNotNil(raw.rawPayload)
        let stripped = raw.strippedOfRetainedContent()
        XCTAssertEqual(stripped.content, "")
        XCTAssertTrue(stripped.parts.isEmpty)
        XCTAssertNil(stripped.rawPayload)
        XCTAssertEqual(stripped.deletedReason, .recalled)
    }

    @MainActor
    func testEntitlementsControllerCachesPerAccountAndReportsRevocation() async throws {
        let suite = UserDefaults.testSuiteName("redcode.test.entitlements.")
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { UserDefaults.removeTestSuite(suite) }
        let api = FakeEntitlementsAPI(entitled)
        let controller = EntitlementsController(api: api, cache: EntitlementsCacheStore(defaults: defaults))
        var revoked: [MessageRetentionPolicy] = []
        controller.onRetentionRevoked = { revoked.append($0) }

        XCTAssertFalse(controller.retentionPolicy.viewRecalled, "未读取前按未开通")
        await controller.activate(accountID: "u1", token: { "t" })
        XCTAssertTrue(controller.retentionPolicy.viewRecalled)

        controller.apply(EntitlementsUpdateEvent(reason: "revoked", planCode: "zh_customer", entitlements: .none))
        XCTAssertFalse(controller.retentionPolicy.viewRecalled)
        XCTAssertEqual(revoked, [.hidden])

        // 换账号：没有缓存按未开通（fail closed），再从服务端读。
        api.next = .none
        let other = EntitlementsController(api: api, cache: EntitlementsCacheStore(defaults: defaults))
        await other.activate(accountID: "u2", token: { "t" })
        XCTAssertFalse(other.retentionPolicy.viewRecalled)

        // 同账号重新启动：先用缓存（u1 最后是未开通）。
        let reopened = EntitlementsController(api: nil, cache: EntitlementsCacheStore(defaults: defaults))
        await reopened.activate(accountID: "u1", token: { nil })
        XCTAssertFalse(reopened.retentionPolicy.viewRecalled)
        controller.reset()
        XCTAssertEqual(controller.entitlements, .none)
    }

    @MainActor
    func testRetainedContentPurgerStripsCacheWhenEntitlementRevoked() throws {
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        try cache.saveMessages(roomID: "r1", messages: [
            message("keep").cacheDraft,
            message("gone", deleted: true, reason: .recalled).cacheDraft,
        ])
        XCTAssertEqual(RetainedContentPurger.purge(messageCacheStore: cache, policy: MessageRetentionPolicy(viewRecalled: true, peerHistoryView: false)), 0)
        XCTAssertEqual(RetainedContentPurger.purge(messageCacheStore: cache, policy: .hidden), 1)
        let reloaded = try cache.loadMessages(roomID: "r1").map(ChatMessage.init(cacheDraft:))
        XCTAssertEqual(reloaded.first { $0.id == "keep" }?.content, "hola")
        let gone = try XCTUnwrap(reloaded.first { $0.id == "gone" })
        XCTAssertEqual(gone.content, "")
        XCTAssertTrue(gone.parts.isEmpty)
        XCTAssertEqual(gone.deletedReason, .recalled, "删除原因随缓存持久化")
    }

    // MARK: 聊天页：删除 / 撤回 / 保留原文

    @MainActor
    private func makeDetail(_ messages: [ChatMessage], gaps: FakeGapsAPI?) async throws -> (ChatDetailController, GRDBMessageCacheStore) {
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let controller = ChatDetailController(api: MockChatDetailAPIService(messages: messages), messageCacheStore: cache)
        controller.messagingGapsAPI = gaps
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        return (controller, cache)
    }

    @MainActor
    func testHideMessagesRemovesLocallyAndCallsServer() async throws {
        let gaps = FakeGapsAPI()
        let (controller, cache) = try await makeDetail([message("m1"), message("m2", at: 200)], gaps: gaps)
        let removed = try await controller.hideMessages(["m1"], token: "t")
        XCTAssertEqual(removed, 1)
        XCTAssertEqual(controller.messages.map(\.id), ["m2"])
        XCTAssertEqual(try cache.loadMessages(roomID: "r1").map(\.id), ["m2"])
        let calls = await gaps.hidden
        XCTAssertEqual(calls, [["m1"]])
        try controller.applyMessagesHidden(roomID: "r1", messageIDs: ["m2"])
        XCTAssertTrue(controller.messages.isEmpty)
    }

    @MainActor
    func testHideMessagesRelayOnlyStaysLocalAndOtherErrorsRollBack() async throws {
        let gaps = FakeGapsAPI()
        await gaps.setHideError(NetworkFailure(kind: .server, message: "", statusCode: 409, serverCode: 40902))
        let (controller, _) = try await makeDetail([message("m1"), message("m2", at: 200)], gaps: gaps)
        _ = try await controller.hideMessages(["m1"], token: "t")
        XCTAssertEqual(controller.messages.map(\.id), ["m2"], "relay-only 只能本地删除")

        await gaps.setHideError(NetworkFailure(kind: .offline, message: "offline"))
        do {
            _ = try await controller.hideMessages(["m2"], token: "t")
            XCTFail("应抛出")
        } catch {}
        XCTAssertEqual(controller.messages.map(\.id), ["m2"], "其它失败回滚")
    }

    /// 审查发现 8：旧服务端（hide 接口 404、无业务码）上撤回占位只做本地删除；普通删除仍回滚报错。
    @MainActor
    func testHidePlaceholderOnOldServerStaysLocalButNormalHideRollsBack() async throws {
        let gaps = FakeGapsAPI()
        await gaps.setHideError(NetworkFailure(kind: .notFound, message: "Not Found", statusCode: 404))
        let (controller, cache) = try await makeDetail([
            message("recalled", sender: "u1", content: "", deleted: true, reason: .recalled), message("m2", at: 200),
        ], gaps: gaps)

        let removed = try await controller.hideMessages(["recalled"], localOnlyIfUnsupported: true, token: "t")
        XCTAssertEqual(removed, 1)
        XCTAssertEqual(controller.messages.map(\.id), ["m2"], "撤回占位本地删除")
        XCTAssertEqual(try cache.loadMessages(roomID: "r1").map(\.id), ["m2"])

        do {
            _ = try await controller.hideMessages(["m2"], token: "t")
            XCTFail("普通删除在旧服务端仍应报错")
        } catch {}
        XCTAssertEqual(controller.messages.map(\.id), ["m2"], "普通删除失败回滚")

        // 新服务端的其它错误（带业务码的 404，如消息不存在）不按“旧服务端”处理。
        await gaps.setHideError(NetworkFailure(kind: .notFound, message: "x", statusCode: 404, serverCode: 40404))
        let (other, _) = try await makeDetail([message("recalled", sender: "u1", content: "", deleted: true)], gaps: gaps)
        do {
            _ = try await other.hideMessages(["recalled"], localOnlyIfUnsupported: true, token: "t")
            XCTFail("应抛出")
        } catch {}
        XCTAssertEqual(other.messages.map(\.id), ["recalled"])
    }

    @MainActor
    func testRecallMessagesMarksRecalledAndKeepsSkipped() async throws {
        let gaps = FakeGapsAPI()
        let (controller, _) = try await makeDetail([
            message("mine", sender: "u1"), message("forbidden", sender: "u2", at: 200),
        ], gaps: gaps)
        let result = try await controller.recallMessages(["mine", "forbidden"], token: "t")
        XCTAssertEqual(result.recalledIDs, ["mine"])
        XCTAssertEqual(result.skipped.count, 1)
        XCTAssertTrue(controller.message(withID: "mine")?.isDeleted == true)
        XCTAssertEqual(controller.message(withID: "mine")?.content, "", "未开通不保留原文")
        XCTAssertFalse(controller.message(withID: "forbidden")?.isDeleted ?? true)
    }

    @MainActor
    func testRealtimeRecallKeepsOriginalOnlyWhenEntitledAndNotAdmin() async throws {
        let (controller, _) = try await makeDetail([message("a"), message("b", at: 200), message("c", at: 300)], gaps: nil)
        controller.setRetentionPolicy(MessageRetentionPolicy(viewRecalled: true, peerHistoryView: false))
        try controller.applyRecall(MessageRecallInfo(roomID: "r1", messageID: "a", deletedReason: .recalled, deletedBy: "u2", recalledByAdmin: false))
        try controller.applyRecall(MessageRecallInfo(roomID: "r1", messageID: "b", deletedReason: .recalledByAdmin, deletedBy: "adm", recalledByAdmin: true))
        let a = try XCTUnwrap(controller.message(withID: "a"))
        XCTAssertTrue(a.isDeleted)
        XCTAssertEqual(a.content, "hola", "开通权益保留原文")
        XCTAssertEqual(controller.retentionPolicy.label(for: a), .recalled)
        let b = try XCTUnwrap(controller.message(withID: "b"))
        XCTAssertEqual(b.content, "", "管理员撤回不保留")
        XCTAssertTrue(b.recalledByAdmin)

        // 权益到期：立即擦除。
        controller.setRetentionPolicy(.hidden)
        XCTAssertEqual(controller.message(withID: "a")?.content, "")
        XCTAssertTrue(controller.message(withID: "a")?.parts.isEmpty ?? false)
    }

    @MainActor
    func testRetainedHistoryClearedForBothMarksMessagesAndAddsNotice() async throws {
        let (controller, _) = try await makeDetail([message("a", at: 100), message("b", at: 200), message("later", at: 900)], gaps: nil)
        controller.setRetentionPolicy(MessageRetentionPolicy(viewRecalled: false, peerHistoryView: true))
        try controller.applyHistoryCleared(RoomHistoryClearedInfo(
            roomID: "r1", clearedBy: "u2", clearedAt: Date(timeIntervalSince1970: 500), deletedReason: .deletedForBoth, forBoth: true, retained: true
        ))
        XCTAssertEqual(controller.messages.count, 3, "retained 时不清空")
        XCTAssertEqual(controller.message(withID: "a")?.deletedReason, .deletedForBoth)
        XCTAssertEqual(controller.message(withID: "a")?.content, "hola")
        XCTAssertFalse(controller.message(withID: "later")?.isDeleted ?? true)
        XCTAssertEqual(controller.peerEvents.events.map(\.kind), [.chatDeleted])

        // 未带 retained：照旧清空。
        try controller.applyHistoryCleared(RoomHistoryClearedInfo(roomID: "r1", clearedAt: Date()))
        XCTAssertTrue(controller.messages.isEmpty)
    }

    @MainActor
    func testPeerEventsOnlyLoadedWhenEntitled() async throws {
        let gaps = FakeGapsAPI()
        await gaps.setPeerEvents(RoomPeerEvents(roomID: "r1", events: [.init(kind: .friendRemoved, at: nil)], removedByPeer: true))
        let (controller, _) = try await makeDetail([message("a")], gaps: gaps)
        await controller.refreshPeerEvents(token: "t", isPrivateChat: true)
        XCTAssertTrue(controller.peerEvents.events.isEmpty, "未开通不调用")
        controller.setRetentionPolicy(MessageRetentionPolicy(viewRecalled: false, peerHistoryView: true))
        await controller.refreshPeerEvents(token: "t", isPrivateChat: true)
        XCTAssertTrue(controller.peerEvents.removedByPeer)
    }

    // MARK: 会话列表：删除聊天 / 已归档 / 实时事件

    @MainActor
    func testDeleteChatForMeRemovesChatAndClearsCache() async throws {
        let gaps = FakeGapsAPI()
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        try cache.saveMessages(roomID: "r1", messages: [message("a").cacheDraft])
        let list = ChatListController(
            api: MockChatDetailAPIService(),
            cacheStore: GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        )
        list.messagingGapsAPI = gaps
        try list.upsertChatSummary(ChatSummary(roomID: "r1", displayName: "Bob"))
        try list.upsertChatSummary(ChatSummary(roomID: "g1", displayName: "G", roomType: .group))
        _ = try await list.deleteChatForMe(roomID: "r1", options: ChatDeleteOptions(forBoth: true), messageCacheStore: cache, token: "t")
        XCTAssertEqual(list.chats.map(\.roomID), ["g1"])
        XCTAssertTrue(try cache.loadMessages(roomID: "r1").isEmpty)
        let calls = await gaps.deletedChats
        XCTAssertEqual(calls.first?.1, ChatDeleteOptions(forBoth: true))

        try list.applyChatDeleted(roomID: "g1", messageCacheStore: cache)
        XCTAssertTrue(list.chats.isEmpty)
    }

    // MARK: 静音时长：会话不在列表 / 已归档（审查发现 2）

    @MainActor
    private func makeMuteList(gaps: FakeGapsAPI) throws -> ChatListController {
        let list = ChatListController(
            api: MockChatDetailAPIService(),
            cacheStore: GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        )
        list.messagingGapsAPI = gaps
        return list
    }

    @MainActor
    func testSetMuteOnArchivedChatUpdatesArchivedAndCallsServer() async throws {
        let gaps = FakeGapsAPI()
        await gaps.setArchived([ChatSummary(roomID: "g-archived", displayName: "G", roomType: .group)])
        let list = try makeMuteList(gaps: gaps)
        await list.refreshArchivedChats(token: "t")

        try await list.setMute(roomID: "g-archived", duration: .eightHours, using: GroupRoomStub(), token: "t")

        let calls = await gaps.muteCalls
        XCTAssertEqual(calls.map(\.0), ["g-archived"])
        let archived = try XCTUnwrap(list.archivedSummaries.first { $0.roomID == "g-archived" })
        XCTAssertEqual(archived.notificationMode, .muted)
        XCTAssertNotNil(archived.mutedUntil)
    }

    @MainActor
    func testSetMuteOnUnlistedRoomStillCallsServer() async throws {
        let gaps = FakeGapsAPI()
        let list = try makeMuteList(gaps: gaps)

        try await list.setMute(roomID: "g-unlisted", duration: .forever, using: GroupRoomStub(), token: "t")
        try await list.setMute(roomID: "g-unlisted", duration: nil, using: GroupRoomStub(), token: "t")

        let calls = await gaps.muteCalls
        XCTAssertEqual(calls.map(\.0), ["g-unlisted", "g-unlisted"], "不在任何列表也要调用服务端")
        XCTAssertTrue(list.chats.isEmpty, "不在列表时不凭空插入会话")
    }

    @MainActor
    func testSetMuteFailureOnArchivedChatRollsBackAndThrows() async throws {
        let gaps = FakeGapsAPI()
        await gaps.setArchived([ChatSummary(roomID: "g-archived", displayName: "G", roomType: .group)])
        await gaps.setMuteError(NetworkFailure(kind: .offline, message: "offline"))
        let list = try makeMuteList(gaps: gaps)
        await list.refreshArchivedChats(token: "t")

        do {
            try await list.setMute(roomID: "g-archived", duration: .oneHour, using: GroupRoomStub(), token: "t")
            XCTFail("应抛出")
        } catch {}

        XCTAssertEqual(list.archivedSummaries.first?.notificationMode, .all, "失败回滚")
        XCTAssertNotNil(list.errorMessage)
    }

    @MainActor
    func testChatDeleteConfirmationOptions() {
        let privateChat = ChatDeleteConfirmation(chat: ChatSummary(roomID: "r", displayName: "Bob"))
        XCTAssertEqual(privateChat.options(deleteForPeer: true), ChatDeleteOptions(forBoth: true))
        XCTAssertNotNil(privateChat.checkboxTitle)
        var deletedPeer = ChatSummary(roomID: "r", displayName: "Bob")
        deletedPeer.peerDeleted = true
        XCTAssertNil(ChatDeleteConfirmation(chat: deletedPeer).checkboxTitle, "对方已注销不提供为对方删除")
        let group = ChatDeleteConfirmation(chat: ChatSummary(roomID: "g", displayName: "G", roomType: .group))
        XCTAssertEqual(group.options(deleteForPeer: true), ChatDeleteOptions(leaveGroup: true))
        XCTAssertNil(group.checkboxTitle)

        let mine = [message("a", sender: "u1"), message("b", sender: "u1")]
        let confirm = MessageDeleteConfirmation(messages: mine, currentUserID: "u1", roomType: .privateChat, peerName: "Bob")
        XCTAssertTrue(confirm.offersDeleteForPeer)
        XCTAssertEqual(confirm.count, 2)
        XCTAssertFalse(MessageDeleteConfirmation(messages: mine + [message("c")], currentUserID: "u1", roomType: .privateChat, peerName: "Bob").offersDeleteForPeer)
        XCTAssertFalse(MessageDeleteConfirmation(messages: mine, currentUserID: "u1", roomType: .group, peerName: nil).offersDeleteForPeer)
    }

    @MainActor
    func testRealtimeMessagesHiddenAndChatDeletedEvents() async throws {
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        try cache.saveMessages(roomID: "r1", messages: [message("a").cacheDraft, message("b", at: 200).cacheDraft])
        let list = ChatListController(
            api: MockChatDetailAPIService(),
            cacheStore: GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        )
        try list.upsertChatSummary(ChatSummary(roomID: "r1", displayName: "Bob"))
        let realtime = ChatRealtimeController(webSocket: GapsSilentSocket(), listController: list, messageCacheStore: cache)
        await realtime.handleMessagingGapsEvent(WebSocketServerEvent(type: "messages_hidden", fields: ["room_id": .string("r1"), "message_ids": .array([.string("a")])]))
        XCTAssertEqual(try cache.loadMessages(roomID: "r1").map(\.id), ["b"])
        await realtime.handleMessagingGapsEvent(WebSocketServerEvent(type: "chat_deleted", fields: [
            "room_id": .string("r1"), "deleted_at": .string("2026-11-26T12:00:00+00:00"), "for_both": .bool(false), "left_group": .bool(false),
        ]))
        XCTAssertTrue(list.chats.isEmpty)
        XCTAssertTrue(try cache.loadMessages(roomID: "r1").isEmpty)
    }

    @MainActor
    func testRealtimeRetainedHistoryClearedKeepsCache() throws {
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        try cache.saveMessages(roomID: "r1", messages: [message("a").cacheDraft])
        let list = ChatListController(
            api: MockChatDetailAPIService(),
            cacheStore: GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        )
        let realtime = ChatRealtimeController(webSocket: GapsSilentSocket(), listController: list, messageCacheStore: cache)
        realtime.retentionPolicyProvider = { MessageRetentionPolicy(viewRecalled: true, peerHistoryView: true) }
        realtime.handleHistoryClearedEvent(WebSocketServerEvent(type: "room_history_cleared", fields: [
            "room_id": .string("r1"), "cleared_at": .string("2026-11-26T12:00:00+00:00"),
            "deleted_reason": .number(4), "for_both": .bool(true), "retained": .bool(true),
        ]))
        let kept = try cache.loadMessages(roomID: "r1").map(ChatMessage.init(cacheDraft:))
        XCTAssertEqual(kept.first?.content, "hola")
        XCTAssertEqual(kept.first?.deletedReason, .deletedForBoth)

        realtime.handleHistoryClearedEvent(WebSocketServerEvent(type: "room_history_cleared", fields: [
            "room_id": .string("r1"), "cleared_at": .string("2026-11-26T12:00:00+00:00"),
        ]))
        XCTAssertTrue(try cache.loadMessages(roomID: "r1").isEmpty, "旧口径照旧清空")
    }

    @MainActor
    func testRealtimeRecallWithoutEntitlementStripsCachedOriginal() throws {
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        try cache.saveMessages(roomID: "r1", messages: [message("a").cacheDraft])
        let list = ChatListController(
            api: MockChatDetailAPIService(),
            cacheStore: GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        )
        let realtime = ChatRealtimeController(webSocket: GapsSilentSocket(), listController: list, messageCacheStore: cache)
        realtime.handleMessageUpdateEvent(WebSocketServerEvent(type: "message_update", fields: [
            "room_id": .string("r1"), "message_id": .string("a"), "is_deleted": .bool(true), "update_type": .string("deleted"),
            "deleted_reason": .number(1),
        ]))
        let stored = try XCTUnwrap(try cache.loadMessages(roomID: "r1").map(ChatMessage.init(cacheDraft:)).first)
        XCTAssertTrue(stored.isDeleted)
        XCTAssertEqual(stored.content, "")
        XCTAssertTrue(stored.parts.isEmpty)
    }

    // MARK: 二维码

    func testQrContentParserRecognizesTokenAndLegacyCodes() {
        XCTAssertEqual(QrContentParser.parse("redcode-im://u/AbCdEfGhIjKlMnOpQrStUv"), .userToken(token: "AbCdEfGhIjKlMnOpQrStUv"))
        XCTAssertEqual(QrContentParser.parse("https://www.imchatly.com/u/AbCdEfGhIjKl-_9?x=1"), .userToken(token: "AbCdEfGhIjKl-_9"))
        XCTAssertEqual(QrContentParser.parse("redcode-im://user/01920000-0000-7000-8000-000000000003"), .user(userID: "01920000-0000-7000-8000-000000000003"))
        XCTAssertEqual(QrContentParser.parse("redcode-im://u/bad token"), .unknown)
        XCTAssertEqual(QrContentParser.parse("https://evil.example/u/AbCdEfGhIjKlMnOpQrStUv"), .unknown)
        XCTAssertEqual(QrContentParser.userTokenPayload(token: "abc"), "redcode-im://u/abc")
    }

    @MainActor
    func testScanControllerUsesQRCardAPIAndMapsExpiredCode() async {
        let gaps = FakeGapsAPI()
        let scan = ScanController(api: QRAPIClient(environment: .simulatorDevelopment()), currentUserID: "u1", tokenProvider: { "t" })
        scan.qrCardAPI = gaps
        await scan.recognize("redcode-im://u/AbCdEfGhIjKlMnOpQrStUv")
        guard case .recognized(.user(let user)) = scan.phase else { return XCTFail("\(scan.phase)") }
        XCTAssertEqual(user.card.id, "u2")
        scan.reset()
        await scan.recognize("redcode-im://user/01920000-0000-7000-8000-000000000003")
        let sources = await gaps.cardSources
        XCTAssertEqual(sources, [.token("AbCdEfGhIjKlMnOpQrStUv"), .legacyUserID("01920000-0000-7000-8000-000000000003")])

        await gaps.setCardError(NetworkFailure(kind: .notFound, message: "", statusCode: 404, serverCode: 40411))
        scan.reset()
        await scan.recognize("redcode-im://u/AbCdEfGhIjKlMnOpQrStUv")
        XCTAssertEqual(scan.phase, .notRecognized(.qrExpired))
        XCTAssertEqual(ScanFailure.qrExpired.messageKey, "scan_error_qr_expired")
        XCTAssertNotEqual(RedCodeL10n.string("scan_error_qr_expired"), "scan_error_qr_expired")
    }

    @MainActor
    func testUserQRCodeControllerLoadsResetsAndAppliesUpdates() async {
        let gaps = FakeGapsAPI()
        let controller = UserQRCodeController(api: gaps, userID: "01920000-0000-7000-8000-000000000003", accessToken: { "t" })
        await controller.load()
        XCTAssertEqual(controller.payload, "redcode-im://u/AbCdEfGhIjKlMnOpQrStUv")
        let reset = await controller.reset()
        XCTAssertTrue(reset)
        XCTAssertEqual(controller.payload, "redcode-im://u/NewTokenNewTokenNewTok")
        controller.apply(UserQRToken(token: "OtherTokenOtherTokenOt"))
        XCTAssertEqual(controller.token?.token, "OtherTokenOtherTokenOt")
        let legacy = UserQRCodeController(api: nil, userID: "01920000-0000-7000-8000-000000000003", accessToken: { "t" })
        XCTAssertEqual(legacy.payload, "redcode-im://user/01920000-0000-7000-8000-000000000003", "旧服务端回退旧码")
    }

    // MARK: 资料页分段

    @MainActor
    func testRoomMediaControllerFallsBackToLocalWhenUnavailable() async throws {
        let gaps = FakeGapsAPI()
        await gaps.setMediaPage(RoomMediaPage(kind: .media, available: false, unavailableReason: .e2ee))
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let image = ChatMessage(
            id: "img", roomID: "r1", senderID: "u2", senderName: "B", content: "", messageType: .image,
            timestamp: Date(timeIntervalSince1970: 10),
            parts: [ChatMessagePart(position: 0, partType: .image, attachment: ChatMessageAttachment(key: "k.png", mimeType: "image/png"))]
        )
        let link = message("link", content: "mira https://a.example/x. y www.b.example", at: 20)
        try cache.saveMessages(roomID: "r1", messages: [image.cacheDraft, link.cacheDraft])
        let controller = RoomMediaController(roomID: "r1", api: gaps, messageCacheStore: cache, token: { "t" })
        await controller.select(.media)
        XCTAssertEqual(controller.source, .localOnly)
        XCTAssertEqual(controller.items.map(\.messageID), ["img"])
        await controller.select(.link)
        // 同一消息内按链接倒序（与服务端分段排序一致）。
        XCTAssertEqual(controller.items.compactMap(\.url), ["https://www.b.example", "https://a.example/x"])

        await gaps.setMediaPage(RoomMediaPage(kind: .file, items: [RoomMediaItem(messageID: "f", itemType: .file, attachmentKey: "f.pdf")], hasMore: true, nextCursor: "c"))
        await controller.select(.file)
        XCTAssertEqual(controller.source, .server)
        XCTAssertTrue(controller.hasMore)
    }

    // MARK: 隐私 / 拉人结果 / 已注销

    @MainActor
    func testPrivacyExceptionsControllerRollsBackOnFailure() async {
        let gaps = FakeGapsAPI()
        let controller = PrivacyExceptionsController(api: gaps, token: { "t" })
        let saved = await controller.set("a", rule: .groupInvite, allow: true)
        XCTAssertTrue(saved)
        XCTAssertEqual(controller.list(.groupInvite).alwaysAllow, ["a"])
        await gaps.setReplaceError(NetworkFailure(kind: .server, message: "x"))
        let failed = await controller.set("a", rule: .groupInvite, allow: false)
        XCTAssertFalse(failed)
        XCTAssertEqual(controller.list(.groupInvite).alwaysAllow, ["a"], "失败回滚")
        XCTAssertNotNil(controller.errorMessage)
    }

    func testGroupInviteOutcomeAndPeerPresentation() {
        let names = ["a": "Ana", "b": "Bo", "c": "Cy", "d": "Di"]
        XCTAssertNil(GroupInviteOutcome.message(invited: [], rejected: [], name: { names[$0] ?? $0 }))
        let text = GroupInviteOutcome.message(for: AddMembersResult(addedUserIDs: [], invitedUserIDs: ["a"], rejectedUserIDs: ["b"]), name: { names[$0] ?? $0 })
        XCTAssertEqual(text, [
            RedCodeL10n.format("v4_group_invite_sent", "Ana"),
            RedCodeL10n.format("v4_group_invite_rejected", "Bo"),
        ].joined(separator: "\n"))
        XCTAssertTrue(GroupInviteOutcome.joinedNames(["a", "b", "c", "d"], name: { names[$0] ?? $0 }).contains("4"))

        XCTAssertEqual(
            PeerAccountPresentation.displayName(remark: " Bobby ", nickname: "Bob", username: "deleted_x", accountDeleted: true),
            RedCodeL10n.format("v4_account_deleted_name", "Bobby")
        )
        XCTAssertEqual(PeerAccountPresentation.displayName(remark: nil, nickname: "Bob", username: "b", accountDeleted: false), "Bob")
    }

    /// 018 T097：添加成员三类结果（直接加入 / 改发邀请 / 拒绝）逐类一行；全部被跳过时没有提示。
    func testAddMembersOutcomeCoversJoinedInvitedRejected() {
        let names = ["a": "Ana", "b": "Bo", "c": "Cy"]
        let name: (String) -> String = { names[$0] ?? $0 }
        XCTAssertEqual(
            GroupInviteOutcome.addMembersMessage(for: AddMembersResult(addedUserIDs: ["a", "b"]), name: name),
            RedCodeL10n.format("v4_group_add_joined", ["Ana", "Bo"].joined(separator: RedCodeL10n.string("v4_list_separator")))
        )
        XCTAssertEqual(
            GroupInviteOutcome.addMembersMessage(for: AddMembersResult(addedUserIDs: [], invitedUserIDs: ["b"]), name: name),
            RedCodeL10n.format("v4_group_invite_sent", "Bo")
        )
        XCTAssertEqual(
            GroupInviteOutcome.addMembersMessage(
                for: AddMembersResult(addedUserIDs: ["a"], invitedUserIDs: ["b"], rejectedUserIDs: ["c"], readdedUserIDs: ["a"]), name: name
            ),
            [
                RedCodeL10n.format("v4_group_add_joined", "Ana"),
                RedCodeL10n.format("v4_group_add_readded", "Ana"),
                RedCodeL10n.format("v4_group_invite_sent", "Bo"),
                RedCodeL10n.format("v4_group_add_rejected", "Cy"),
            ].joined(separator: "\n")
        )
        XCTAssertNil(GroupInviteOutcome.addMembersMessage(for: AddMembersResult(addedUserIDs: [], skippedUserIDs: ["a"]), name: name))
        XCTAssertNotEqual(RedCodeL10n.string("v4_group_add_rejected"), "v4_group_add_rejected")
        XCTAssertNotEqual(RedCodeL10n.string("v4_group_add_readded"), "v4_group_add_readded")
    }

    func testAutoTranslationDecisions() {
        var account = UserSettings.defaults
        account.translateReceiveAuto = false
        account.translateSkipLangs = ["zh"]
        XCTAssertTrue(AutoTranslationSettingsController.receivesAutoTranslation(roomMode: 1, account: account))
        XCTAssertFalse(AutoTranslationSettingsController.receivesAutoTranslation(roomMode: 0, account: account))
        XCTAssertFalse(AutoTranslationSettingsController.receivesAutoTranslation(roomMode: 2, account: .defaults))
        XCTAssertTrue(AutoTranslationSettingsController.skips(language: "zh-CN", account: account))
        XCTAssertFalse(AutoTranslationSettingsController.skips(language: "es", account: account))
    }

    // MARK: 存储与自动下载

    func testStorageUsageClassifiesByMime() {
        let now = Date()
        func entry(_ mime: String, _ size: Int) -> CachedFileEntry {
            CachedFileEntry(cacheKey: UUID().uuidString, objectKey: "k", fileURL: URL(fileURLWithPath: "/x"), mimeType: mime, size: size, cachedAt: now)
        }
        let usage = StorageUsage.compute(
            attachments: [entry("image/png", 10), entry("image/jpeg", 5), entry("video/mp4", 100), entry("audio/m4a", 7), entry("application/pdf", 20), entry("", 3)],
            otherBytes: 50
        )
        XCTAssertEqual(usage.bytes(.image), 15)
        XCTAssertEqual(usage.bytes(.video), 100)
        XCTAssertEqual(usage.bytes(.voice), 7)
        XCTAssertEqual(usage.bytes(.file), 20)
        XCTAssertEqual(usage.bytes(.other), 53)
        XCTAssertEqual(usage.files[.image], 2)
        XCTAssertEqual(usage.totalBytes, 195)
        XCTAssertEqual(usage.fraction(.video), 100.0 / 195.0, accuracy: 0.0001)
    }

    @MainActor
    func testStorageControllerClearsOneCategory() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        let cache = AttachmentFileCache(rootURL: root)
        _ = try await cache.save(objectKey: "a.png", data: Data(count: 10), suggestedExtension: "png", mimeType: "image/png")
        _ = try await cache.save(objectKey: "b.pdf", data: Data(count: 20), suggestedExtension: "pdf", mimeType: "application/pdf")
        let suite = UserDefaults.testSuiteName("redcode.test.autodl.")
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { UserDefaults.removeTestSuite(suite) }
        let controller = StorageUsageController(attachmentCache: cache, store: AutoDownloadPolicyStore(defaults: defaults), mediaPreferences: nil)
        await controller.refresh()
        XCTAssertEqual(controller.usage.bytes(.image), 10)
        await controller.clear(.image)
        XCTAssertEqual(controller.usage.bytes(.image), 0)
        XCTAssertEqual(controller.usage.bytes(.file), 20, "其它分类保留")

        controller.setAutoDownload(.cellular, .group, .video, true)
        XCTAssertTrue(AutoDownloadPolicyStore(defaults: defaults).load().isEnabled(.cellular, .group, .video), "设备级持久化")
    }

    func testAutoDownloadPolicyMatrixAndSizeLimit() {
        let policy = AutoDownloadPolicy.default
        XCTAssertTrue(policy.shouldAutoDownload(network: .wifi, chat: .group, media: .video, size: 1_000))
        XCTAssertFalse(policy.shouldAutoDownload(network: .cellular, chat: .group, media: .video, size: 1_000))
        XCTAssertTrue(policy.shouldAutoDownload(network: .cellular, chat: .privateChat, media: .image, size: 999_999_999), "图片不受上限")
        XCTAssertFalse(policy.shouldAutoDownload(network: .wifi, chat: .privateChat, media: .file, size: 100_000_000), "文件超过上限")
        var unlimited = policy
        unlimited.maxFileBytes = nil
        XCTAssertTrue(unlimited.shouldAutoDownload(network: .wifi, chat: .privateChat, media: .file, size: 100_000_000))
        XCTAssertEqual(policy.setting(.wifi, .group, .file, false).enabledMedia(.wifi, .group), [.image, .video, .voice])
    }

    // MARK: 反馈日志脱敏

    func testFeedbackDiagnosticLogSanitizesTokensBodiesAndPhones() {
        let lines = [
            "2026-11-26 10:00:00.123 [I] auth token=eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjMifQ.abcDEF123 ok",
            "request Authorization: Bearer abc.def.ghi",
            #"{"content":"hola secreto","text":"mensaje"} sent"#,
            "login phone 13812345678 and +5215512345678",
            "user 5512345678 failed bytes=123456789",
            "url https://cos.example/a.png?q-signature=abc",
        ]
        let output = FeedbackDiagnosticLog.sanitize(text: lines.joined(separator: "\n"))
        XCTAssertFalse(output.contains("eyJhbGci"))
        XCTAssertFalse(output.contains("abc.def.ghi"))
        XCTAssertFalse(output.contains("hola secreto"))
        XCTAssertFalse(output.contains("mensaje"))
        XCTAssertFalse(output.contains("13812345678"))
        XCTAssertFalse(output.contains("5215512345678"))
        XCTAssertFalse(output.contains("5512345678 "))
        XCTAssertFalse(output.contains("q-signature=abc"))
        XCTAssertTrue(output.contains("bytes=123456789"), "带键名的数值保留")
        XCTAssertTrue(output.contains("2026-11-26 10:00:00.123"), "时间戳保留")
    }

    /// 019 T044：不带引号的正文整段脱敏、令牌键、二维码令牌、分组手机号（T040 复核样例）。
    func testFeedbackDiagnosticLogSanitizesT040ReviewSamples() {
        let lines = [
            "send content=hello world secreto",
            "draft text: hola mundo",
            "push fcm_token=abc123 qr_token=AbCdEf pushToken=zzz",
            "qr redcode-im://u/AbCdEfGhIjKlMnOpQrStUv",
            "tel +52 55 1234 5678 / 55-1234-5678 / 138 0013 8000",
        ]
        let output = FeedbackDiagnosticLog.sanitize(text: lines.joined(separator: "\n"))
        for leaked in ["hello", "world", "secreto", "hola mundo", "abc123", "AbCdEf", "zzz", "1234 5678", "1234-5678", "0013 8000"] {
            XCTAssertFalse(output.contains(leaked), "\(leaked) 未脱敏：\(output)")
        }
        XCTAssertTrue(output.contains("send content=<redacted>"))
    }

    func testFeedbackDiagnosticLogBuildReadsRecentFilesWithinLimit() throws {
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let today = LogFormat.dayStamp(Date())
        try "line token=secret 13812345678\n".write(to: directory.appendingPathComponent("chatly-\(today).log"), atomically: true, encoding: .utf8)
        let exporter = LogExporter(directory: directory)
        let info = LogExportInfo(appVersion: "4.2.0", buildNumber: "1", edition: "normal", distribution: "appstore", operatingSystem: "iOS", operatingSystemVersion: "26", deviceModel: "iPhone", locale: "es")
        let data = FeedbackDiagnosticLog.build(exporter: exporter, info: info)
        let text = String(data: data, encoding: .utf8) ?? ""
        XCTAssertTrue(text.contains("app_version: 4.2.0"))
        XCTAssertTrue(text.contains("line token=<redacted>"))
        XCTAssertFalse(text.contains("13812345678"))
        XCTAssertLessThanOrEqual(data.count, FeedbackDiagnosticLog.maxBytes)
    }

    @MainActor
    func testFeedbackFormUploadsAttachmentsThenSubmits() async {
        let api = RecordingFeedbackAPI()
        let form = FeedbackFormController(api: api, token: { "t" }, clientInfo: { FeedbackClientInfo(platform: "ios") }, diagnosticLog: { Data("log".utf8) })
        XCTAssertFalse(form.canSubmit)
        form.content = "falla"
        form.category = .performance
        for _ in 0..<5 { form.addScreenshot(Data("img".utf8)) }
        XCTAssertEqual(form.screenshots.count, 4, "最多 4 张")
        let ok = await form.submit()
        XCTAssertTrue(ok)
        XCTAssertEqual(form.phase, .submitted)
        let purposes = await api.uploads
        XCTAssertEqual(purposes, [.screenshot, .screenshot, .screenshot, .screenshot, .diagnosticLog])
        let submitted = await api.submitted
        XCTAssertEqual(submitted.first?.category, .performance)
        XCTAssertEqual(submitted.first?.attachmentKeys.count, 4)
        XCTAssertEqual(submitted.first?.diagnosticLogKey, "k4")
    }

    func testReportContextBuilderKeepsRecentTwenty() {
        let messages = (0..<30).map { message("m\($0)", at: TimeInterval($0)) } + [message("del", deleted: true, at: 99)]
        let context = ReportContextBuilder.clientMessages(messages)
        XCTAssertEqual(context.count, 20)
        XCTAssertEqual(context.first?.messageID, "m10")
        XCTAssertEqual(context.last?.messageID, "m29")
    }

    func testGapsLocalizationKeysExistInAllLanguages() throws {
        let root = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
            .appendingPathComponent("Sources/RedCodeFeatures/Resources")
        let reference = try XCTUnwrap(NSDictionary(contentsOf: root.appendingPathComponent("zh-Hans.lproj/L10nGaps.strings")) as? [String: String])
        XCTAssertGreaterThan(reference.count, 100)
        for language in ["en", "es", "ja", "de", "fr", "ru", "hi", "zh-Hant"] {
            let table = try XCTUnwrap(NSDictionary(contentsOf: root.appendingPathComponent("\(language).lproj/L10nGaps.strings")) as? [String: String], language)
            XCTAssertEqual(Set(table.keys), Set(reference.keys), language)
        }
        XCTAssertEqual(RedCodeL10n.string("v4_retained_recalled", language: .spanish), "Eliminado")
        XCTAssertEqual(RedCodeL10n.string("v4_retained_recalled", language: .english), "Recalled")
        XCTAssertEqual(RedCodeL10n.string("v4_retained_recalled", language: .simplifiedChinese), "已撤回")
    }
}

private actor RecordingFeedbackAPI: FeedbackAPIService {
    var uploads: [FeedbackAttachmentPurpose] = []
    var submitted: [FeedbackSubmission] = []

    func uploadFeedbackAttachment(_ payload: FeedbackAttachmentPayload, token: String) async throws -> String {
        uploads.append(payload.purpose)
        return "k\(uploads.count - 1)"
    }

    func submitFeedback(_ submission: FeedbackSubmission, token: String) async throws -> FeedbackSubmitResult {
        submitted.append(submission)
        return FeedbackSubmitResult(success: true)
    }
}

private actor GapsSilentSocket: ChatWebSocketService {
    func connect(accessToken: String?) async throws {}
    func disconnect() async {}
    func ensureRoomsSubscribed(_ roomIDs: [String], pruneMissing: Bool) async {}
    func eventStream() async -> AsyncStream<WebSocketServerEvent> { AsyncStream { _ in } }
    func snapshot() async -> WebSocketClientSnapshot { WebSocketClientSnapshot(status: .disconnected) }
}

// MARK: - 019 T037 共享层补口

/// 带结果的建群：测试里让 `GroupRoomStub` 也支持 `GroupCreationAPIService`。
extension GroupRoomStub: GroupCreationAPIService {
    func createGroupWithResult(name: String, description: String?, memberIDs: [String], token: String) async throws -> CreateGroupResult {
        CreateGroupResult(
            room: RoomInfo(id: "g-new", name: name, roomType: "group", description: description, ownerID: "me"),
            addedUserIDs: ["a"], invitedUserIDs: ["b"], rejectedUserIDs: ["c"]
        )
    }
}

final class MessagingGapsT037Tests: XCTestCase {
    func testConversationTitleMarksDeletedPeerWithRemarkFirst() {
        var chat = ChatSummary(roomID: "r", displayName: "Bob", friendUserID: "u2")
        XCTAssertEqual(PeerAccountPresentation.conversationTitle(for: chat, remarks: [:]), "Bob")
        chat.peerDeleted = true
        XCTAssertEqual(
            PeerAccountPresentation.conversationTitle(for: chat, remarks: ["u2": " Bobby "]),
            RedCodeL10n.format("v4_account_deleted_name", "Bobby")
        )
        let group = ChatSummary(roomID: "g", displayName: "G", roomType: .group)
        XCTAssertEqual(PeerAccountPresentation.conversationTitle(for: group, remarks: [:]), "G")
        XCTAssertEqual(V4ChatRowModel.title(for: chat, remarks: [:]), "Bob", "共享行标题不带后缀（macOS 自行组合）")
    }

    func testCardsDecodeAccountDeleted() throws {
        let json = Data(#"{"id":"u2","username":"deleted_u2","nickname":"Bob","account_deleted":true}"#.utf8)
        XCTAssertTrue(try JSONDecoder().decode(UserCard.self, from: json).accountDeleted)
        XCTAssertTrue(try JSONDecoder().decode(QRUserCard.self, from: json).accountDeleted)
        XCTAssertFalse(try JSONDecoder().decode(UserCard.self, from: Data(#"{"id":"u3","username":"x"}"#.utf8)).accountDeleted)
    }

    func testCacheDraftRoundTripIsPublicAndKeepsMeta() {
        let message = ChatMessage(
            id: "m", roomID: "r", senderID: "u", senderName: "U", content: "hola", timestamp: Date(timeIntervalSince1970: 1),
            isDeleted: true, meta: ChatMessageMeta(deletedReason: .deletedForBoth, senderAccountDeleted: true)
        )
        let restored = ChatMessage(cacheDraft: message.cacheDraft)
        XCTAssertEqual(restored.deletedReason, .deletedForBoth)
        XCTAssertTrue(restored.senderAccountDeleted)
    }

    func testUserSettingsPatchInitializerCoversNewFields() throws {
        let patch = UserSettingsPatch(groupInvitePolicy: .contacts, translateReceiveAuto: false, translateKeepOriginal: true, translateTargetLang: .some("es"), translateSkipLangs: ["zh"])
        let object = try XCTUnwrap(JSONSerialization.jsonObject(with: JSONEncoder().encode(patch)) as? [String: Any])
        XCTAssertEqual(object["group_invite_policy"] as? Int, 1)
        XCTAssertEqual(object["translate_receive_auto"] as? Bool, false)
        XCTAssertEqual(object["translate_keep_original"] as? Bool, true)
        XCTAssertEqual(object["translate_target_lang"] as? String, "es")
        XCTAssertEqual(object["translate_skip_langs"] as? [String], ["zh"])
        XCTAssertEqual(UserSettings.GroupInvitePolicy.nobody.titleKey, "v4_privacy_group_invite_nobody")
    }

    func testSignatureLengthCountsUnicodeScalarsLikeServer() {
        XCTAssertEqual(MessagingGapsAPIClient.signatureLength("  你好  "), 2)
        XCTAssertEqual(MessagingGapsAPIClient.signatureLength("👨‍👩‍👧"), 5, "ZWJ 组合表情按标量计")
        XCTAssertEqual(MessagingGapsAPIClient.signatureLength("é"), 1)
    }

    @MainActor
    func testUserBioControllerRejectsTooLongAndSaves() async {
        let api = FakeGapsAPI()
        let bio = UserBioController(api: api, userID: "u1", token: { "t" })
        bio.text = String(repeating: "👨‍👩‍👧", count: 15)
        XCTAssertTrue(bio.isTooLong, "75 个标量超过 70")
        let rejected = await bio.save()
        XCTAssertFalse(rejected)
        XCTAssertTrue(bio.isError)
        bio.text = "  Hola  "
        let saved = await bio.save()
        XCTAssertTrue(saved)
        XCTAssertEqual(bio.saved, "Hola")
        XCTAssertFalse(bio.canSave, "未改动不能再次保存")
    }

    @MainActor
    func testFeedbackFormResetClearsState() {
        let form = FeedbackFormController(api: T037FeedbackAPI(), token: { "t" }, clientInfo: { FeedbackClientInfo() }, diagnosticLog: nil)
        form.content = "x"
        form.category = .performance
        form.includeDiagnosticLog = false
        form.addScreenshot(Data("img".utf8))
        form.reset()
        XCTAssertEqual(form.content, "")
        XCTAssertEqual(form.category, .experience)
        XCTAssertTrue(form.includeDiagnosticLog)
        XCTAssertTrue(form.screenshots.isEmpty)
        XCTAssertEqual(form.phase, .editing)
    }

    func testSendTranslationComposerKeepsOriginalAsSeparateField() {
        // 原文不再拼进正文：content 只有译文，原文走 original_text（对方看不到）。
        XCTAssertEqual(SendTranslationComposer.compose(original: "你好", translated: "Hola", keepOriginal: true),
                       SendTranslationPayload(content: "Hola", originalText: "你好"))
        XCTAssertEqual(SendTranslationComposer.compose(original: "你好", translated: "Hola", keepOriginal: false),
                       SendTranslationPayload(content: "Hola"))
        // 译文与原文相同：只发原文，不带 original_text。
        XCTAssertEqual(SendTranslationComposer.compose(original: "Hola", translated: " Hola ", keepOriginal: true),
                       SendTranslationPayload(content: "Hola"))
        XCTAssertEqual(SendTranslationComposer.compose(original: "你好", translated: nil, keepOriginal: true),
                       SendTranslationPayload(content: "你好"))
    }

    func testReportReasonAndMessageSnapshotEncoding() async throws {
        final class Transport: HTTPTransport, @unchecked Sendable {
            var body: Data?
            func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
                body = request.httpBody
                return (Data(#"{"success":true,"message":"ok"}"#.utf8), HTTPURLResponse(url: request.url!, statusCode: 200, httpVersion: nil, headerFields: nil)!)
            }
        }
        let transport = Transport()
        let client = ReportAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))
        let options = ReportContextOptions(
            includeRecentMessages: false, roomID: "r", reason: "spam",
            messageSnapshot: ReportMessageSnapshot(text: String(repeating: "a", count: 2_100), messageType: "text")
        )
        _ = try await client.createReport(targetType: .message, targetID: "m1", content: "", attachmentKeys: [], context: options, token: "t")
        let sent = try XCTUnwrap(JSONSerialization.jsonObject(with: XCTUnwrap(transport.body)) as? [String: Any])
        XCTAssertEqual(sent["target_type"] as? String, "message")
        XCTAssertEqual(sent["reason"] as? String, "spam")
        let snapshot = try XCTUnwrap(sent["message_snapshot"] as? [String: Any])
        XCTAssertEqual((snapshot["text"] as? String)?.count, 2_000)
        _ = try await client.createReport(targetType: .user, targetID: "u", content: "x", attachmentKeys: [], context: options, token: "t")
        let userBody = try XCTUnwrap(JSONSerialization.jsonObject(with: XCTUnwrap(transport.body)) as? [String: Any])
        XCTAssertNil(userBody["message_snapshot"], "仅 message 举报带快照")
        XCTAssertEqual(ReportReason.inappropriateContent.wireValue, "inappropriate_content")
    }

    @MainActor
    func testCreateGroupWithOutcomeReportsInvitesAndFallsBack() async throws {
        let cache = GRDBGroupCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let controller = GroupManagementController(api: GroupRoomStub(), cacheStore: cache, mediaAPI: nil)
        let outcome = try await controller.createGroupWithOutcome(name: "G", description: nil, memberIDs: ["a", "b", "c"], token: "t")
        XCTAssertEqual(outcome.chat.roomID, "g-new")
        XCTAssertEqual(outcome.invitedUserIDs, ["b"])
        XCTAssertEqual(outcome.rejectedUserIDs, ["c"])
        XCTAssertNotNil(outcome.message(name: { $0 }))
        XCTAssertEqual(try cache.loadGroups().first?.roomID, "g-new", "群缓存同普通建群")

    }
}

private actor T037FeedbackAPI: FeedbackAPIService {
    func uploadFeedbackAttachment(_ payload: FeedbackAttachmentPayload, token: String) async throws -> String { "k" }
    func submitFeedback(_ submission: FeedbackSubmission, token: String) async throws -> FeedbackSubmitResult { FeedbackSubmitResult(success: true) }
}
