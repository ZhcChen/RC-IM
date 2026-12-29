import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 011 T052（iOS 低优先级缺漏）：撤回提示与重新编辑、媒体预览“更多”、已归档页标已读 / 未读、@所有人 繁中。
@MainActor
final class T052PolishTests: XCTestCase {
    override func tearDown() {
        RedCodeL10n.override = nil
        super.tearDown()
    }

    // MARK: 撤回提示

    func testRecallNoticeKinds() {
        let own = message(id: "m1", sender: "me", deleted: true)
        let peer = message(id: "m2", sender: "u2", name: "Alice", deleted: true)
        let byAdmin = message(id: "m3", sender: "u2", deleted: true, recalledByAdmin: true)
        let cleared = message(id: "m4", sender: "u2", deleted: true, reason: .historyCleared)
        XCTAssertEqual(V4RecallNotice.kind(for: own, currentUserID: "me", senderName: "Me"), .bySelf)
        XCTAssertEqual(V4RecallNotice.kind(for: peer, currentUserID: "me", senderName: "Alice"), .bySender(name: "Alice"))
        XCTAssertEqual(V4RecallNotice.kind(for: byAdmin, currentUserID: "me", senderName: "Alice"), .byAdmin)
        XCTAssertEqual(V4RecallNotice.kind(for: cleared, currentUserID: "me", senderName: "Alice"), .deleted)
        // 发送者名为空时整句兜底（审查发现 12：西 / 法 / 德句首大写）。
        RedCodeL10n.override = .simplifiedChinese
        XCTAssertEqual(V4RecallNotice.kind(for: peer, currentUserID: "me", senderName: "  "), .bySomeone)
        XCTAssertEqual(V4RecallNotice.text(for: .bySomeone), "对方撤回了一条消息")
        XCTAssertEqual(V4RecallNotice.text(for: .bySelf), "你撤回了一条消息")
        XCTAssertEqual(V4RecallNotice.text(for: .bySender(name: "Alice")), "Alice撤回了一条消息")
        RedCodeL10n.override = .spanish
        XCTAssertEqual(V4RecallNotice.text(for: .bySender(name: "Alice")), "Alice retiró un mensaje")
    }

    func testRecallBySomeoneStartsWithCapitalInLatinLanguages() {
        for language in [AppLanguage.spanish, .french, .german, .english] {
            RedCodeL10n.override = language
            let text = V4RecallNotice.text(for: .bySomeone)
            XCTAssertEqual(text.first.map { String($0) }, text.first.map { String($0).uppercased() }, "\(language) 句首大写：\(text)")
        }
    }

    /// 审查发现 3：“重新编辑”不覆盖输入框已有文字。
    func testReeditDraftAppendsToExistingText() {
        XCTAssertEqual(V4RecallNotice.reeditDraft(current: "", recalled: "hola"), "hola")
        XCTAssertEqual(V4RecallNotice.reeditDraft(current: "  \n", recalled: "hola"), "hola")
        XCTAssertEqual(V4RecallNotice.reeditDraft(current: "nuevo", recalled: "hola"), "nuevo\nhola")
        XCTAssertEqual(V4RecallNotice.reeditDraft(current: "nuevo\n", recalled: "hola"), "nuevo\nhola")
    }

    func testReeditableTextOnlyForPlainText() {
        XCTAssertEqual(V4RecallNotice.reeditableText(message(id: "m1", sender: "me", content: "hola")), "hola")
        XCTAssertNil(V4RecallNotice.reeditableText(message(id: "m1", sender: "me", content: "   ")))
        XCTAssertNil(V4RecallNotice.reeditableText(message(id: "m1", sender: "me", content: "x", deleted: true)))
        XCTAssertNil(V4RecallNotice.reeditableText(message(id: "m1", sender: "me", content: "x", type: .image)))
    }

    func testOwnRecallKeepsDraftForReeditAndRollsBackOnFailure() async throws {
        let fail = Flag()
        let (detail, _) = try await makeDetail { request in
            if request.httpMethod == "GET" { return (200, "[]") }
            if fail.value { return (500, #"{"code":50000,"message":"boom"}"#) }
            return (200, #"{"id":"m1","room_id":"r1","sender_id":"me","content":"","is_deleted":true}"#)
        }

        fail.value = true
        do {
            try await detail.deleteMessage(messageID: "m1", token: "t")
            XCTFail("expected failure")
        } catch {}
        XCTAssertNil(detail.recalledDrafts["m1"], "撤回失败不留重新编辑入口")

        fail.value = false
        try await detail.deleteMessage(messageID: "m1", token: "t")
        XCTAssertEqual(detail.recalledDrafts["m1"], "mine to recall")
        XCTAssertTrue(detail.message(withID: "m1")?.isDeleted == true)
        XCTAssertEqual(detail.takeRecalledDraft(messageID: "m1"), "mine to recall")
        XCTAssertNil(detail.recalledDrafts["m1"], "取用后不再显示入口")

        // 管理员撤回他人消息、他人消息：不记原文。
        try await detail.deleteMessage(messageID: "m2", recalledByAdmin: true, token: "t")
        XCTAssertNil(detail.recalledDrafts["m2"])
    }

    func testRecalledMessageMenuOnlyOffersDelete() {
        let recalled = message(id: "m1", sender: "u2", deleted: true)
        let context = V4MessageMenuContext(message: recalled, currentUserID: "me", roomType: .group)
        XCTAssertEqual(V4MessageMenuBuilder.items(context), [.delete])
    }

    // MARK: 媒体预览“更多”

    func testMediaPreviewMoreMenu() {
        #if canImport(UIKit)
        let external: [MediaPreviewMoreMenu] = [.openExternal]
        #else
        let external: [MediaPreviewMoreMenu] = []
        #endif
        XCTAssertEqual(
            MediaPreviewMoreMenu.items(isReady: true, isImage: true, canLocate: true, canDelete: true),
            [.save, .copyImage] + external + [.locate, .delete]
        )
        XCTAssertEqual(
            MediaPreviewMoreMenu.items(isReady: true, isImage: false, canLocate: false, canDelete: true),
            [.save] + external + [.delete],
            "视频没有复制图片"
        )
        XCTAssertEqual(MediaPreviewMoreMenu.items(isReady: false, isImage: true, canLocate: true, canDelete: false), [.locate])
    }

    /// 审查发现 6：预览“删除”按可删条件显示（发送中的本地消息、找不到的消息不显示）。
    func testMediaPreviewDeleteFollowsCanDelete() {
        let attachment = ChatMessageAttachment(key: "k", name: "a.png")
        let sent = MediaPreviewItem(kind: .image, attachment: attachment, messageID: "m1")
        let sending = MediaPreviewItem(kind: .image, attachment: attachment, messageID: "local-1")
        let noMessage = MediaPreviewItem(kind: .image, attachment: attachment)
        let actions = MediaPreviewActions(onDelete: { _ in }, canDelete: { !$0.messageID.hasPrefix("local-") })
        XCTAssertTrue(actions.allowsDelete(sent))
        XCTAssertFalse(actions.allowsDelete(sending))
        XCTAssertFalse(actions.allowsDelete(noMessage))
        XCTAssertFalse(MediaPreviewActions().allowsDelete(sent), "没有删除入口")
        XCTAssertTrue(MediaPreviewActions(onDelete: { _ in }).allowsDelete(sent), "未提供判断时按可删")
        // 聊天页用的规则：发送中的本地消息不可删，失败的可丢弃。
        let local = ChatMessage(id: "local-1", roomID: "r", senderID: "me", senderName: "Me", content: "", status: .sending, timestamp: Date())
        XCTAssertFalse(V4MessageSelection.canDelete(local, currentUserID: "me"))
    }

    /// 审查发现 7：相册消息删除确认注明整组张数（9 语）。
    func testAlbumDeleteConfirmationMentionsWholeAlbum() {
        let attachment = ChatMessageAttachment(key: "k", name: "a.png")
        let album = ChatMessage(
            id: "m", roomID: "r", senderID: "me", senderName: "Me", content: "", timestamp: Date(),
            parts: [
                ChatMessagePart(position: 0, partType: .image, attachment: attachment),
                ChatMessagePart(position: 1, partType: .video, attachment: attachment),
                ChatMessagePart(position: 2, partType: .image, attachment: attachment),
            ]
        )
        let single = ChatMessage(
            id: "s", roomID: "r", senderID: "me", senderName: "Me", content: "", timestamp: Date(),
            parts: [ChatMessagePart(position: 0, partType: .image, attachment: attachment)]
        )
        let confirmation = MessageDeleteConfirmation(messages: [album], currentUserID: "me", roomType: .group, peerName: nil)
        XCTAssertEqual(confirmation.albumMediaCount, 3)
        XCTAssertNil(MessageDeleteConfirmation(messages: [single], currentUserID: "me", roomType: .group, peerName: nil).albumMediaCount)
        XCTAssertNil(MessageDeleteConfirmation(messages: [album, single], currentUserID: "me", roomType: .group, peerName: nil).albumMediaCount)
        for language in AppLanguage.allCases {
            RedCodeL10n.override = language
            let text = confirmation.message
            XCTAssertTrue(text.contains("3"), "\(language)：\(text)")
            XCTAssertTrue(text.hasPrefix(RedCodeL10n.string("v4_delete_message_text")))
            XCTAssertNotEqual(RedCodeL10n.string("v4_delete_album_note"), "v4_delete_album_note", "\(language) 缺文案")
        }
    }

    /// 审查发现 9：收藏夹只显示问候表情不发送；发出后不再重复发送。
    func testEmptyChatGreetingRules() {
        XCTAssertTrue(V4EmptyChatGreeting.canSend(roomType: .privateChat, isSignedIn: true, peerAccountDeleted: false, alreadySent: false))
        XCTAssertTrue(V4EmptyChatGreeting.canSend(roomType: .group, isSignedIn: true, peerAccountDeleted: false, alreadySent: false))
        XCTAssertFalse(V4EmptyChatGreeting.canSend(roomType: .favorite, isSignedIn: true, peerAccountDeleted: false, alreadySent: false))
        XCTAssertFalse(V4EmptyChatGreeting.canSend(roomType: .privateChat, isSignedIn: true, peerAccountDeleted: false, alreadySent: true))
        XCTAssertFalse(V4EmptyChatGreeting.canSend(roomType: .privateChat, isSignedIn: true, peerAccountDeleted: true, alreadySent: false))
        XCTAssertFalse(V4EmptyChatGreeting.canSend(roomType: .privateChat, isSignedIn: false, peerAccountDeleted: false, alreadySent: false))
    }

    // MARK: 已归档页标已读 / 未读

    func testArchivedReadEntry() {
        let unread = ChatSummary(roomID: "r1", displayName: "A").updating(unreadCount: 3)
        XCTAssertEqual(V4ChatMenuEntry.readEntry(for: unread, canMarkUnread: false), .markRead)
        let read = ChatSummary(roomID: "r2", displayName: "B")
        XCTAssertEqual(V4ChatMenuEntry.readEntry(for: read, canMarkUnread: true), .markUnread)
        XCTAssertNil(V4ChatMenuEntry.readEntry(for: read, canMarkUnread: false), "旧服务端不能标未读")
        let marked = read.updating(markedUnread: true)
        XCTAssertEqual(V4ChatMenuEntry.readEntry(for: marked, canMarkUnread: true), .markRead)
        // 会话列表菜单沿用同一规则。
        XCTAssertTrue(V4ChatMenuEntry.entries(for: unread, canPinOrMute: true, canMarkUnread: true).contains(.markRead))
    }

    // MARK: 会话草稿

    func testDraftStorePersistsPerAccountAndClearsBlank() throws {
        let suite = "t052-drafts-\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }

        let store = ChatDraftStore(defaults: defaults)
        store.setDraft("ignored", roomID: "r1")
        XCTAssertNil(store.draft(for: "r1"), "未激活账号时不写")
        store.activate(userID: "u1")
        store.setDraft("hola\n  mundo", roomID: "r1")
        store.setDraft("otro", roomID: "r2")
        store.flush()

        // 新实例（重启）读回同一账号的草稿；别的账号看不到。
        let reloaded = ChatDraftStore(defaults: defaults)
        reloaded.activate(userID: "u1")
        XCTAssertEqual(reloaded.draft(for: "r1"), "hola\n  mundo")
        XCTAssertEqual(ChatDraftStore.preview(reloaded.draft(for: "r1")), "hola mundo")
        reloaded.activate(userID: "u2")
        XCTAssertNil(reloaded.draft(for: "r1"))

        // 空白等同清除（发送后输入框清空）。
        store.setDraft("   ", roomID: "r1")
        XCTAssertNil(store.draft(for: "r1"))
        let again = ChatDraftStore(defaults: defaults)
        again.activate(userID: "u1")
        XCTAssertNil(again.draft(for: "r1"))
        XCTAssertEqual(again.draft(for: "r2"), "otro")

        // 退出登录删除该账号全部草稿。
        store.clearAccount(userID: "u1")
        XCTAssertTrue(store.drafts.isEmpty)
        let afterLogout = ChatDraftStore(defaults: defaults)
        afterLogout.activate(userID: "u1")
        XCTAssertTrue(afterLogout.drafts.isEmpty)
    }

    /// 审查发现 5：输入时落盘防抖、只通知本会话。
    func testDraftStoreDebouncesWritesAndNotifiesOnlyThatRoom() async throws {
        let suite = "t052-drafts-\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        let store = ChatDraftStore(defaults: defaults, persistDelay: 0.2)
        store.activate(userID: "u1")
        var changes: [String?] = []
        let cancellable = store.roomChanges.sink { changes.append($0) }
        defer { cancellable.cancel() }

        for prefix in ["h", "ho", "hol", "hola"] { store.setDraft(prefix, roomID: "r1") }

        XCTAssertEqual(store.draft(for: "r1"), "hola", "内存立即更新")
        XCTAssertEqual(changes, ["r1", "r1", "r1", "r1"], "只通知被改的会话")
        let key = ChatDraftStore.key(userID: "u1", roomID: "r1")
        XCTAssertNil(defaults.string(forKey: key), "防抖期间不同步写 UserDefaults")
        try await Task.sleep(nanoseconds: 450_000_000)
        XCTAssertEqual(defaults.string(forKey: key), "hola", "防抖结束后落盘最后一次")

        store.setDraft("hola!", roomID: "r1")
        store.flush()
        XCTAssertEqual(defaults.string(forKey: key), "hola!", "flush 立即落盘")
    }

    /// 审查发现 4：被动退出同样清草稿（含防抖中未落盘的）。
    func testClearActiveAccountRemovesPersistedAndPendingDrafts() throws {
        let suite = "t052-drafts-\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        let store = ChatDraftStore(defaults: defaults, persistDelay: 60)
        store.activate(userID: "u1")
        store.setDraft("guardado", roomID: "r1")
        store.flush()
        store.setDraft("pendiente", roomID: "r2")

        store.clearActiveAccount()
        store.flush()

        XCTAssertNil(store.userID)
        XCTAssertTrue(store.drafts.isEmpty)
        let reloaded = ChatDraftStore(defaults: defaults)
        reloaded.activate(userID: "u1")
        XCTAssertTrue(reloaded.drafts.isEmpty, "已落盘与防抖中的草稿都不留在本机")
    }

    func testChatRowDraftPreviewFolding() {
        XCTAssertNil(ChatDraftStore.preview(nil))
        XCTAssertNil(ChatDraftStore.preview(" \n "))
        XCTAssertEqual(ChatDraftStore.preview("a\n\nb "), "a b")
    }

    // MARK: 新增文案 9 种语言齐

    func testPolishStringsExistInAllLanguages() throws {
        let root = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
            .appendingPathComponent("Sources/RedCodeFeatures/Resources")
        let reference = try XCTUnwrap(NSDictionary(contentsOf: root.appendingPathComponent("zh-Hans.lproj/L10nPolish.strings")) as? [String: String])
        XCTAssertFalse(reference.isEmpty)
        for language in ["zh-Hant", "en", "es", "fr", "de", "ja", "ru", "hi"] {
            let table = try XCTUnwrap(
                NSDictionary(contentsOf: root.appendingPathComponent("\(language).lproj/L10nPolish.strings")) as? [String: String],
                language
            )
            XCTAssertEqual(Set(table.keys), Set(reference.keys), language)
            XCTAssertFalse(table.values.contains { $0.isEmpty }, language)
        }
    }

    // MARK: helpers

    private func message(
        id: String,
        sender: String,
        name: String? = nil,
        content: String = "text",
        type: ChatMessageType = .text,
        deleted: Bool = false,
        recalledByAdmin: Bool = false,
        reason: ChatMessageDeletedReason? = nil
    ) -> ChatMessage {
        ChatMessage(
            id: id, roomID: "r1", senderID: sender, senderName: name ?? sender, content: content,
            messageType: type, timestamp: Date(), isDeleted: deleted, recalledByAdmin: recalledByAdmin,
            meta: ChatMessageMeta(deletedReason: reason)
        )
    }

    private func makeDetail(_ handler: @escaping @Sendable (URLRequest) -> (Int, String)) async throws -> (ChatDetailController, GRDBMessageCacheStore) {
        let api = APIClient(environment: .simulatorDevelopment(), transport: T052Transport(handler))
        let database = try RedCodeDatabase.makeDatabase(inMemory: true)
        let cache = GRDBMessageCacheStore(database: database)
        try cache.saveMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(id: "m1", roomID: "r1", senderID: "me", senderName: "Me", content: "mine to recall",
                                timestamp: Date(timeIntervalSince1970: 100)),
            RedCodeMessageDraft(id: "m2", roomID: "r1", senderID: "u2", senderName: "Alice", content: "theirs",
                                timestamp: Date(timeIntervalSince1970: 200)),
        ])
        let detail = ChatDetailController(api: ChatAPIClient(apiClient: api), messageCacheStore: cache)
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "me")
        return (detail, cache)
    }
}

private final class Flag: @unchecked Sendable {
    private let lock = NSLock()
    private var flag = false
    var value: Bool {
        get { lock.lock(); defer { lock.unlock() }; return flag }
        set { lock.lock(); defer { lock.unlock() }; flag = newValue }
    }
}

private actor T052Transport: HTTPTransport {
    private let handler: @Sendable (URLRequest) -> (Int, String)

    init(_ handler: @escaping @Sendable (URLRequest) -> (Int, String)) {
        self.handler = handler
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        let (status, body) = handler(request)
        return (Data(body.utf8), HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: nil)!)
    }
}
