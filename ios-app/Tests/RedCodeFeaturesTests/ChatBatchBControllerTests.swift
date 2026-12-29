import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

// MARK: - 测试替身

private actor ActionsMock: ChatActionsAPIService {
    enum Call: Equatable {
        case edit(room: String, message: String, content: String)
        case forward(target: String, original: String)
        case reads(room: String, message: String)
        case favorite(room: String, message: String, on: Bool)
        case favorites
        case suggestions(String)
        case trending
    }

    private(set) var calls: [Call] = []
    var editResult: Result<ChatMessage, Error> = .failure(NetworkFailure(kind: .unknown, message: "unset"))
    var forwardFailures: Set<String> = []
    var favoriteFailure: Error?
    var favoritesResult: [FavoriteMessage] = []
    var favoritesError: Error?
    var readsResult: [MessageReadInfo] = []
    var readsError: Error?
    var suggestionsResult: [String] = []
    var trendingResult: [TrendingKeyword] = []

    func setEdit(_ result: Result<ChatMessage, Error>) { editResult = result }
    func setForwardFailures(_ ids: Set<String>) { forwardFailures = ids }
    func setFavoriteFailure(_ error: Error?) { favoriteFailure = error }
    func setFavorites(_ items: [FavoriteMessage], error: Error? = nil) { favoritesResult = items; favoritesError = error }
    func setReads(_ items: [MessageReadInfo], error: Error? = nil) { readsResult = items; readsError = error }
    func setSuggestions(_ items: [String]) { suggestionsResult = items }
    func setTrending(_ items: [TrendingKeyword]) { trendingResult = items }
    func recorded() -> [Call] { calls }

    func editMessage(roomID: String, messageID: String, content: String, token: String) async throws -> ChatMessage {
        calls.append(.edit(room: roomID, message: messageID, content: content))
        return try editResult.get()
    }

    func forwardMessage(targetRoomID: String, originalMessageID: String, token: String) async throws -> ChatMessage {
        calls.append(.forward(target: targetRoomID, original: originalMessageID))
        if forwardFailures.contains(targetRoomID) {
            throw NetworkFailure(kind: .forbidden, message: "无权限 \(targetRoomID)", statusCode: 403)
        }
        return ChatMessage(id: "fwd-\(targetRoomID)", roomID: targetRoomID, senderID: "me", senderName: "me", content: "x", timestamp: Date())
    }

    func fetchMessageReads(roomID: String, messageID: String, token: String) async throws -> [MessageReadInfo] {
        calls.append(.reads(room: roomID, message: messageID))
        if let readsError { throw readsError }
        return readsResult
    }

    func setMessageFavorite(roomID: String, messageID: String, favorite: Bool, token: String) async throws {
        calls.append(.favorite(room: roomID, message: messageID, on: favorite))
        if let favoriteFailure { throw favoriteFailure }
    }

    func fetchFavorites(limit: Int, offset: Int, token: String) async throws -> [FavoriteMessage] {
        calls.append(.favorites)
        if let favoritesError { throw favoritesError }
        return favoritesResult
    }

    func searchSuggestions(prefix: String, token: String) async throws -> [String] {
        calls.append(.suggestions(prefix))
        return suggestionsResult
    }

    func fetchTrendingKeywords(token: String) async throws -> [TrendingKeyword] {
        calls.append(.trending)
        return trendingResult
    }
}

private actor TranslationMock: TranslationAPIService {
    private(set) var translateCalls: [TranslateRequest] = []
    private(set) var statusCalls = 0
    var available = true
    var statusError: Error?
    var results: [Result<TranslateResponse, Error>] = []

    func configure(available: Bool = true, statusError: Error? = nil, results: [Result<TranslateResponse, Error>] = []) {
        self.available = available
        self.statusError = statusError
        self.results = results
    }

    func translateRequests() -> [TranslateRequest] { translateCalls }
    func statusCount() -> Int { statusCalls }

    func fetchStatus(token: String) async throws -> TranslationStatusResponse {
        statusCalls += 1
        if let statusError { throw statusError }
        return TranslationStatusResponse(available: available, provider: "openai")
    }

    func translate(text: String, source: String, target: String, token: String) async throws -> TranslateResponse {
        try await translate(text: text, source: source, target: target, context: [], token: token)
    }

    func translate(
        text: String,
        source: String,
        target: String,
        context: [TranslationContextMessage],
        token: String
    ) async throws -> TranslateResponse {
        translateCalls.append(TranslateRequest(text: text, source: source, target: target, context: context))
        guard !results.isEmpty else { throw NetworkFailure(kind: .unknown, message: "no result") }
        return try results.removeFirst().get()
    }
}

private func translateResponse(_ text: String) -> TranslateResponse {
    // 通过 JSON 构造（TranslateResponse 只有解码构造器）。
    try! JSONDecoder().decode(
        TranslateResponse.self,
        from: Data(#"{"text":"\#(text)","source":"en","target":"es","provider":"p","cached":false}"#.utf8)
    )
}

private final class ConsentMock: TranslationConsentStore {
    var disclosureAccepted: Bool
    init(accepted: Bool) { disclosureAccepted = accepted }
    func setDisclosureAccepted(_ accepted: Bool) { disclosureAccepted = accepted }
}

private func textMessage(
    _ id: String = "m1",
    sender: String = "me",
    content: String = "hello world",
    status: ChatMessageStatus? = .sent,
    room: String = "r1",
    timestamp: Date = Date(timeIntervalSince1970: 1_000)
) -> ChatMessage {
    ChatMessage(id: id, roomID: room, senderID: sender, senderName: sender, content: content, status: status, timestamp: timestamp)
}

// MARK: - 翻译

@MainActor
final class MessageTranslationControllerTests: XCTestCase {
    private func make(
        accepted: Bool = true,
        e2ee: Bool = false,
        mock: TranslationMock = TranslationMock()
    ) -> (MessageTranslationController, TranslationMock, ConsentMock) {
        let consent = ConsentMock(accepted: accepted)
        let controller = MessageTranslationController(api: mock, consent: consent, isEndToEndEncrypted: { e2ee })
        return (controller, mock, consent)
    }

    func testCanOfferRequiresAvailabilityAndTranslatableText() async {
        let (controller, _, _) = make()
        XCTAssertFalse(controller.canOffer(textMessage()), "未查询可用性前不显示入口")
        await controller.refreshAvailability(token: "tok")
        XCTAssertTrue(controller.canOffer(textMessage()))
        XCTAssertFalse(controller.canOffer(textMessage(content: "😀 123")))
        XCTAssertFalse(controller.canOffer(textMessage(content: "@小王 https://example.com")))
        XCTAssertFalse(controller.canOffer(textMessage(content: "")))
    }

    func testStatusFailureAndUnavailableHideEntry() async {
        let mock = TranslationMock()
        await mock.configure(statusError: NetworkFailure(kind: .server, message: "x", statusCode: 500))
        let (failing, _, _) = make(mock: mock)
        await failing.refreshAvailability(token: "tok")
        XCTAssertFalse(failing.available)

        let off = TranslationMock()
        await off.configure(available: false)
        let (disabled, _, _) = make(mock: off)
        await disabled.refreshAvailability(token: "tok")
        XCTAssertFalse(disabled.canOffer(textMessage()))
    }

    func testStatusFailureStillOffersEntryButExplicitUnavailableHidesIt() async {
        let mock = TranslationMock()
        await mock.configure(statusError: NetworkFailure(kind: .server, message: "x", statusCode: 500))
        let (failing, _, _) = make(mock: mock)
        await failing.refreshAvailability(token: "tok")
        XCTAssertFalse(failing.available)
        XCTAssertTrue(failing.availabilityCheckFailed)
        XCTAssertTrue(failing.canOffer(textMessage()), "查询失败时入口仍显示，点击后提示")
        XCTAssertFalse(failing.canOffer(textMessage(content: "😀 123")), "不可翻译的内容仍不显示")

        await mock.configure(available: true)
        await failing.refreshAvailability(token: "tok", force: true)
        XCTAssertTrue(failing.available)
        XCTAssertFalse(failing.availabilityCheckFailed)

        let off = TranslationMock()
        await off.configure(available: false)
        let (disabled, _, _) = make(mock: off)
        await disabled.refreshAvailability(token: "tok")
        XCTAssertFalse(disabled.availabilityCheckFailed)
        XCTAssertFalse(disabled.canOffer(textMessage()), "服务端明确不可用保持隐藏")
    }

    func testStatusFailureWithE2EEStillHidesEntry() async {
        let mock = TranslationMock()
        await mock.configure(statusError: NetworkFailure(kind: .server, message: "x", statusCode: 500))
        let (controller, _, _) = make(e2ee: true, mock: mock)
        await controller.refreshAvailability(token: "tok")
        XCTAssertFalse(controller.canOffer(textMessage()))
    }

    func testAvailabilityIsCachedForOneMinuteUnlessForced() async {
        var now = Date(timeIntervalSince1970: 0)
        let mock = TranslationMock()
        let controller = MessageTranslationController(api: mock, consent: ConsentMock(accepted: true), clock: { now })
        await controller.refreshAvailability(token: "t")
        now = now.addingTimeInterval(30)
        await controller.refreshAvailability(token: "t")
        var count = await mock.statusCount()
        XCTAssertEqual(count, 1)
        now = now.addingTimeInterval(40)
        await controller.refreshAvailability(token: "t")
        count = await mock.statusCount()
        XCTAssertEqual(count, 2)
        await controller.refreshAvailability(token: "t", force: true)
        count = await mock.statusCount()
        XCTAssertEqual(count, 3)
    }

    func testE2EEHidesEntryAndNeverSendsText() async {
        let (controller, mock, _) = make(e2ee: true)
        await controller.refreshAvailability(token: "tok")
        XCTAssertFalse(controller.canOffer(textMessage()))
        // 即使被强行调用（例如会话中途切到 E2EE），也不会发请求。
        await controller.request(message: textMessage(), source: .en, target: .es, token: "tok")
        let requests = await mock.translateRequests()
        XCTAssertTrue(requests.isEmpty)
        XCTAssertEqual(controller.translation(for: textMessage())?.failure, .e2eeDisabled)
        XCTAssertFalse(controller.available)
    }

    func testEncryptedMessageIsNotOffered() async throws {
        let (controller, _, _) = make()
        await controller.refreshAvailability(token: "tok")
        let json = """
        {"id":"e","room_id":"r","sender_id":"u","content":"hello world","message_type":"text",
         "created_at":"2026-11-05T10:00:00Z",
         "encryption_metadata":{"protocol":"mls","version":1,"epoch":1,"sender_device_id":"d","content_type":"application"}}
        """
        let encrypted = try JSONDecoder().decode(ChatMessage.self, from: Data(json.utf8))
        XCTAssertNotNil(encrypted.encryptionMetadata)
        XCTAssertFalse(controller.canOffer(encrypted))
    }

    func testDisclosureBlocksFirstRequestUntilConfirmed() async {
        let mock = TranslationMock()
        await mock.configure(results: [.success(translateResponse("hola mundo"))])
        let (controller, _, consent) = make(accepted: false, mock: mock)
        let message = textMessage()

        await controller.request(message: message, source: .en, target: .es, token: "tok")
        XCTAssertNotNil(controller.pendingDisclosure)
        var requests = await mock.translateRequests()
        XCTAssertTrue(requests.isEmpty, "确认前不能向服务器发送任何文字")

        controller.dismissDisclosure()
        XCTAssertNil(controller.pendingDisclosure)
        XCTAssertFalse(consent.disclosureAccepted, "拒绝不记住选择")

        await controller.request(message: message, source: .en, target: .es, token: "tok")
        await controller.confirmDisclosure(token: "tok")
        XCTAssertTrue(consent.disclosureAccepted)
        XCTAssertNil(controller.pendingDisclosure)
        requests = await mock.translateRequests()
        XCTAssertEqual(requests, [TranslateRequest(text: "hello world", source: "en", target: "es")])
        XCTAssertEqual(controller.translation(for: message)?.text, "hola mundo")
        XCTAssertEqual(controller.translation(for: message)?.phase, .success)
    }

    /// 回归：alert 的绑定 setter 会在按钮回调之后立刻 `dismissDisclosure()`，同步确认必须先取走挂起请求。
    func testSynchronousDisclosureConfirmSurvivesAlertDismissal() async {
        let mock = TranslationMock()
        await mock.configure(results: [.success(translateResponse("hola mundo"))])
        let (controller, _, consent) = make(accepted: false, mock: mock)
        let message = textMessage()
        await controller.request(message: message, source: .en, target: .es, token: "tok")
        XCTAssertNotNil(controller.pendingDisclosure)

        controller.confirmDisclosureNow(token: "tok")
        controller.dismissDisclosure() // alert 关闭时 SwiftUI 绑定的 setter 触发
        for _ in 0..<50 where controller.translation(for: message)?.phase != .success {
            try? await Task.sleep(nanoseconds: 20_000_000)
        }
        XCTAssertTrue(consent.disclosureAccepted)
        XCTAssertEqual(controller.translation(for: message)?.text, "hola mundo")
    }

    func testFailureThenRetrySucceeds() async {
        let mock = TranslationMock()
        await mock.configure(results: [
            .failure(NetworkFailure.http(statusCode: 503, message: "translation.upstream_busy")),
            .success(translateResponse("hola")),
        ])
        let (controller, _, _) = make(mock: mock)
        let message = textMessage()
        await controller.request(message: message, source: .en, target: .es, token: "tok")
        XCTAssertEqual(controller.translation(for: message)?.phase, .failed)
        XCTAssertEqual(controller.translation(for: message)?.failure, .upstream)
        XCTAssertTrue(MessageTranslationController.isRetryable(.upstream))

        await controller.retry(messageID: message.id, token: "tok")
        XCTAssertEqual(controller.translation(for: message)?.phase, .success)
        XCTAssertEqual(controller.translation(for: message)?.text, "hola")
    }

    func testDisabledFailureHidesEntryEverywhereAndIsNotRetryable() async {
        let mock = TranslationMock()
        await mock.configure(results: [.failure(NetworkFailure.http(statusCode: 503, message: "translation.disabled"))])
        let (controller, _, _) = make(mock: mock)
        await controller.refreshAvailability(token: "tok")
        XCTAssertTrue(controller.available)
        await controller.request(message: textMessage(), source: .en, target: .es, token: "tok")
        XCTAssertFalse(controller.available)
        XCTAssertFalse(MessageTranslationController.isRetryable(.disabled))
        XCTAssertFalse(MessageTranslationController.isRetryable(.e2eeDisabled))
    }

    func testCacheAvoidsSecondNetworkCallAndSameLanguageSkipsRequest() async {
        let mock = TranslationMock()
        await mock.configure(results: [.success(translateResponse("hola"))])
        let (controller, _, _) = make(mock: mock)
        await controller.request(message: textMessage("a"), source: .en, target: .es, token: "tok")
        await controller.request(message: textMessage("b"), source: .en, target: .es, token: "tok")
        var requests = await mock.translateRequests()
        XCTAssertEqual(requests.count, 1)
        XCTAssertEqual(controller.translation(for: textMessage("b"))?.text, "hola")

        await controller.request(message: textMessage("c", content: "same"), source: .en, target: .en, token: "tok")
        requests = await mock.translateRequests()
        XCTAssertEqual(requests.count, 1)
        XCTAssertEqual(controller.translation(for: textMessage("c", content: "same"))?.text, "same")
    }

    func testOverlongTextFailsLocallyAndEditedMessageInvalidatesTranslation() async {
        let (controller, mock, _) = make()
        let long = textMessage("long", content: String(repeating: "a", count: maxTranslationCharacters + 1))
        await controller.request(message: long, source: .en, target: .es, token: "tok")
        XCTAssertEqual(controller.translation(for: long)?.failure, .textTooLong)
        var requests = await mock.translateRequests()
        XCTAssertTrue(requests.isEmpty)

        await mock.configure(results: [.success(translateResponse("hola"))])
        let original = textMessage("e1", content: "hello")
        await controller.request(message: original, source: .en, target: .es, token: "tok")
        XCTAssertNotNil(controller.translation(for: original))
        let edited = textMessage("e1", content: "hello again")
        XCTAssertNil(controller.translation(for: edited), "原文变化后译文视为过期")
        requests = await mock.translateRequests()
        XCTAssertEqual(requests.count, 1)
    }

    func testToggleCollapsed() async {
        let mock = TranslationMock()
        await mock.configure(results: [.success(translateResponse("hola"))])
        let (controller, _, _) = make(mock: mock)
        let message = textMessage()
        await controller.request(message: message, source: .en, target: .es, token: "tok")
        controller.toggleCollapsed(messageID: message.id)
        XCTAssertEqual(controller.translation(for: message)?.collapsed, true)
        controller.toggleCollapsed(messageID: message.id)
        XCTAssertEqual(controller.translation(for: message)?.collapsed, false)
    }
}

// MARK: - 编辑 / 收藏 / 复制

@MainActor
final class MessageActionsControllerTests: XCTestCase {
    private func make(
        e2ee: Bool = false,
        onEdited: @escaping @MainActor (ChatMessage) -> Void = { _ in }
    ) -> (MessageActionsController, ActionsMock) {
        let mock = ActionsMock()
        return (MessageActionsController(api: mock, isEndToEndEncrypted: { e2ee }, onEdited: onEdited), mock)
    }

    func testCanEditOnlyOwnSentPlainTextMessages() {
        let (controller, _) = make()
        XCTAssertTrue(controller.canEdit(textMessage(), currentUserID: "me"))
        XCTAssertFalse(controller.canEdit(textMessage(sender: "other"), currentUserID: "me"))
        XCTAssertFalse(controller.canEdit(textMessage(status: .failed), currentUserID: "me"))
        XCTAssertFalse(controller.canEdit(textMessage(status: .sending), currentUserID: "me"))
        XCTAssertFalse(controller.canEdit(textMessage("local-1"), currentUserID: "me"))
        XCTAssertFalse(controller.canEdit(textMessage(content: "  "), currentUserID: "me"))
        let image = ChatMessage(id: "i", roomID: "r1", senderID: "me", senderName: "me", content: "cap", messageType: .image, timestamp: Date())
        XCTAssertFalse(controller.canEdit(image, currentUserID: "me"))
        let deleted = ChatMessage(id: "d", roomID: "r1", senderID: "me", senderName: "me", content: "x", timestamp: Date(), isDeleted: true)
        XCTAssertFalse(controller.canEdit(deleted, currentUserID: "me"))
    }

    func testE2EEDisablesEditForwardAndFavorite() {
        let (controller, _) = make(e2ee: true)
        XCTAssertFalse(controller.canEdit(textMessage(), currentUserID: "me"))
        XCTAssertFalse(controller.canForward(textMessage()))
        XCTAssertFalse(controller.canFavorite(textMessage()))
    }

    func testSaveEditSuccessCallsBackAndLeavesEditMode() async throws {
        var edited: ChatMessage?
        let (controller, mock) = make(onEdited: { edited = $0 })
        let updated = ChatMessage(
            id: "m1", roomID: "r1", senderID: "me", senderName: "me", content: "new text",
            timestamp: Date(), isEdited: true, editedAt: Date()
        )
        await mock.setEdit(.success(updated))
        controller.startEdit(textMessage(), currentUserID: "me")
        XCTAssertEqual(controller.editDraft, "hello world")
        controller.editDraft = "  new text  "
        let result = await controller.saveEdit(token: "tok")
        XCTAssertEqual(result?.content, "new text")
        XCTAssertEqual(edited?.isEdited, true)
        XCTAssertNil(controller.editingMessage)
        XCTAssertEqual(controller.editDraft, "")
        let calls = await mock.recorded()
        XCTAssertEqual(calls, [.edit(room: "r1", message: "m1", content: "new text")])
    }

    func testSaveEditFailureKeepsDraftAndReportsError() async {
        var called = false
        let (controller, mock) = make(onEdited: { _ in called = true })
        await mock.setEdit(.failure(NetworkFailure(kind: .forbidden, message: "仅支持编辑自己发送的消息", statusCode: 403)))
        controller.startEdit(textMessage(), currentUserID: "me")
        controller.editDraft = "changed"
        let result = await controller.saveEdit(token: "tok")
        XCTAssertNil(result)
        XCTAssertFalse(called)
        XCTAssertEqual(controller.editDraft, "changed")
        XCTAssertNotNil(controller.editingMessage)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("error_forbidden"))
        XCTAssertFalse(controller.isSavingEdit)
    }

    func testSaveEditRejectsEmptyAndSkipsUnchanged() async {
        let (controller, mock) = make()
        controller.startEdit(textMessage(), currentUserID: "me")
        controller.editDraft = "   "
        _ = await controller.saveEdit(token: "tok")
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("chat_edit_empty"))
        controller.editDraft = "hello world"
        _ = await controller.saveEdit(token: "tok")
        XCTAssertNil(controller.editingMessage, "内容没变直接退出编辑")
        let calls = await mock.recorded()
        XCTAssertTrue(calls.isEmpty)
    }

    func testStartEditIgnoredForForeignMessage() {
        let (controller, _) = make()
        controller.startEdit(textMessage(sender: "other"), currentUserID: "me")
        XCTAssertNil(controller.editingMessage)
    }

    func testFavoriteToggleUpdatesSetAndRollsBackOnFailure() async {
        let (controller, mock) = make()
        await mock.setFavorites([
            FavoriteMessage(messageID: "m9", roomID: "r1"),
            FavoriteMessage(messageID: "other", roomID: "r2"),
        ])
        await controller.loadFavorites(roomID: "r1", token: "tok")
        XCTAssertEqual(controller.favoritedMessageIDs, ["m9"])

        let message = textMessage("m1")
        await controller.toggleFavorite(message, token: "tok")
        XCTAssertTrue(controller.isFavorited(message))
        await controller.toggleFavorite(message, token: "tok")
        XCTAssertFalse(controller.isFavorited(message))

        await mock.setFavoriteFailure(NetworkFailure(kind: .server, message: "boom", statusCode: 500))
        await controller.toggleFavorite(message, token: "tok")
        XCTAssertFalse(controller.isFavorited(message), "失败不改变收藏状态")
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("error_server"), "T051 审查 F2：5xx 不直出原文")
        let calls = await mock.recorded()
        XCTAssertEqual(Array(calls.suffix(3)), [
            .favorite(room: "r1", message: "m1", on: true),
            .favorite(room: "r1", message: "m1", on: false),
            .favorite(room: "r1", message: "m1", on: true),
        ])
    }

    func testCopyTextUsesCaptionOnlyAndHidesWhenEmpty() {
        let (controller, _) = make()
        XCTAssertEqual(controller.copyText(textMessage(content: " hi ")), "hi")
        XCTAssertNil(controller.copyText(textMessage(content: "")))
    }

    func testMenuActionOrderMatchesUnifiedOrder() {
        let message = textMessage()
        func ids(group: Bool, canEdit: Bool = true, translate: Bool = true, forward: Bool = true) -> [String] {
            MessageSheetActionBuilder.actionIDs(.init(
                message: message, currentUserID: "me", isGroup: group, isFavorited: false,
                canEdit: canEdit, canForward: forward, canFavorite: true, canTranslate: translate, canCopy: true
            ))
        }
        // 三端统一顺序：引用、复制、转发、收藏、翻译、已读详情、置顶、编辑、撤回/删除。
        XCTAssertEqual(ids(group: true), ["quote", "copy", "forward", "favorite", "translate", "reads", "pin", "edit", "delete"])
        XCTAssertEqual(ids(group: false, canEdit: false, translate: false, forward: false), ["quote", "copy", "favorite", "pin", "delete"])
        let failed = textMessage(status: .failed)
        let withRetry = MessageSheetActionBuilder.actionIDs(.init(
            message: failed, currentUserID: "me", isGroup: false, isFavorited: false,
            canEdit: false, canForward: false, canFavorite: false, canTranslate: false, canCopy: false
        ))
        XCTAssertEqual(withRetry, ["retry", "quote", "pin", "delete"])
        let foreign = textMessage(sender: "other")
        let noDelete = MessageSheetActionBuilder.actionIDs(.init(
            message: foreign, currentUserID: "me", isGroup: false, isFavorited: false,
            canEdit: false, canForward: true, canFavorite: true, canTranslate: false, canCopy: true
        ))
        XCTAssertFalse(noDelete.contains("delete"))
    }
}

// MARK: - 转发 / 已读 / 收藏夹 / 全局搜索

@MainActor
final class ChatBatchBPagesControllerTests: XCTestCase {
    private func chat(_ id: String, _ name: String) -> ChatSummary {
        ChatSummary(roomID: id, displayName: name)
    }

    func testForwardFiltersSourceRoomAndKeywordAndReportsPartialFailure() async {
        let mock = ActionsMock()
        await mock.setForwardFailures(["bad"])
        let controller = MessageForwardController(
            api: mock, sourceRoomID: "src", messageID: "m1", messagePreview: "hi",
            chats: [chat("src", "Source"), chat("a", "Alice"), chat("bad", "Blocked"), chat("c", "Charlie")]
        )
        XCTAssertEqual(controller.filteredChats.map(\.roomID), ["a", "bad", "c"])
        controller.query = "ali"
        XCTAssertEqual(controller.filteredChats.map(\.roomID), ["a"])
        controller.query = ""

        controller.toggleTarget("a")
        controller.toggleTarget("bad")
        controller.toggleTarget("c")
        controller.toggleTarget("c")
        XCTAssertEqual(controller.selectedRoomIDs, ["a", "bad"])
        await controller.submit(token: "tok")
        XCTAssertEqual(controller.forwardedCount, 1)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("error_forbidden"))
        XCTAssertFalse(controller.isSubmitting)
        let calls = await mock.recorded()
        XCTAssertEqual(calls, [.forward(target: "a", original: "m1"), .forward(target: "bad", original: "m1")])

        controller.resetAfterSuccess()
        XCTAssertTrue(controller.selectedRoomIDs.isEmpty)
        XCTAssertEqual(controller.forwardedCount, 0)
        XCTAssertNil(controller.errorMessage)
    }

    func testForwardSubmitDoesNothingWithoutSelectionAndReloadFailureIsReported() async {
        let mock = ActionsMock()
        let controller = MessageForwardController(
            api: mock, sourceRoomID: "src", messageID: "m1", messagePreview: "",
            chats: [], reloadChats: { throw NetworkFailure(kind: .offline, message: "离线") }
        )
        await controller.submit(token: "tok")
        let calls = await mock.recorded()
        XCTAssertTrue(calls.isEmpty)
        await controller.loadTargets()
        XCTAssertEqual(controller.loadError, RedCodeL10n.string("network_unstable"))
        XCTAssertFalse(controller.isLoading)
    }

    func testReadsSplitsReadAndUnreadExcludingSender() async {
        let mock = ActionsMock()
        await mock.setReads([MessageReadInfo(userID: "u2", username: "bob")])
        let members = [
            RoomMember(userID: "me", username: "me"),
            RoomMember(userID: "u2", username: "bob"),
            RoomMember(userID: "u3", username: "carol"),
        ]
        let controller = MessageReadsController(
            api: mock, loadMembers: { _, _ in members }, roomID: "r1", messageID: "m1", senderID: "me"
        )
        XCTAssertEqual(controller.tab, .read)
        await controller.refresh(token: "tok")
        XCTAssertEqual(controller.readUsers.map(\.userID), ["u2"])
        XCTAssertEqual(controller.unreadMembers.map(\.userID), ["u3"])
        XCTAssertNil(controller.errorMessage)
        XCTAssertEqual(controller.member(for: "u2")?.username, "bob")
    }

    func testReadsFailureSurfacesError() async {
        let mock = ActionsMock()
        await mock.setReads([], error: NetworkFailure(kind: .server, message: "加载失败", statusCode: 500))
        let controller = MessageReadsController(
            api: mock, loadMembers: { _, _ in [] }, roomID: "r1", messageID: "m1", senderID: "me"
        )
        await controller.refresh(token: "tok")
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("error_server"))
        XCTAssertFalse(controller.isLoading)
    }

    func testFavoritesLoadAndRemoveFailureKeepsItem() async {
        let mock = ActionsMock()
        await mock.setFavorites([
            FavoriteMessage(messageID: "m1", roomID: "r1", content: "a"),
            FavoriteMessage(messageID: "m2", roomID: "r1", content: "b"),
        ])
        let controller = FavoritesController(api: mock)
        await controller.refresh(token: "tok")
        XCTAssertEqual(controller.favorites.map(\.messageID), ["m1", "m2"])

        await mock.setFavoriteFailure(NetworkFailure(kind: .server, message: "取消失败", statusCode: 500))
        await controller.remove(controller.favorites[0], token: "tok")
        XCTAssertEqual(controller.favorites.count, 2)
        XCTAssertEqual(controller.removalError, RedCodeL10n.string("error_server"))
        XCTAssertTrue(controller.removingIDs.isEmpty)

        await mock.setFavoriteFailure(nil)
        await controller.remove(controller.favorites[0], token: "tok")
        XCTAssertEqual(controller.favorites.map(\.messageID), ["m2"])
        controller.dismissRemovalError()
        XCTAssertNil(controller.removalError)
    }

    func testFavoritesLoadFailureReportsError() async {
        let mock = ActionsMock()
        await mock.setFavorites([], error: NetworkFailure(kind: .offline, message: "离线"))
        let controller = FavoritesController(api: mock)
        await controller.refresh(token: "tok")
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("network_unstable"))
        XCTAssertTrue(controller.favorites.isEmpty)
    }

    private func makeSearch(
        mock: ActionsMock,
        e2ee: Bool = false
    ) -> GlobalSearchController {
        let search = MessageSearchController(localSearchStore: EmptySearchStore(), remoteAPI: nil)
        return GlobalSearchController(api: mock, search: search, isEndToEndEncrypted: { e2ee })
    }

    func testGlobalSearchSuggestionsNeedTwoCharactersAndSkipInE2EE() async {
        let mock = ActionsMock()
        await mock.setSuggestions(["redcode"])
        let controller = makeSearch(mock: mock)
        controller.onQueryChange("r", token: "tok")
        await controller.loadSuggestions(prefix: "r", token: "tok")
        XCTAssertTrue(controller.suggestions.isEmpty)
        var calls = await mock.recorded()
        XCTAssertTrue(calls.isEmpty, "不足两个字符不请求建议")

        controller.onQueryChange("re", token: "tok")
        await controller.loadSuggestions(prefix: "re", token: "tok")
        XCTAssertEqual(controller.suggestions, ["redcode"])

        let e2eeController = makeSearch(mock: mock, e2ee: true)
        e2eeController.onQueryChange("redcode", token: "tok")
        await e2eeController.loadSuggestions(prefix: "redcode", token: "tok")
        XCTAssertTrue(e2eeController.suggestions.isEmpty)
        await e2eeController.loadTrending(token: "tok")
        calls = await mock.recorded()
        XCTAssertFalse(calls.contains(.trending))
    }

    func testGlobalSearchSubmitUseSuggestionAndClear() async {
        let mock = ActionsMock()
        await mock.setTrending([TrendingKeyword(keyword: "hot", frequency: 9)])
        let controller = makeSearch(mock: mock)
        await controller.loadTrending(token: "tok")
        XCTAssertEqual(controller.trendingKeywords.map(\.keyword), ["hot"])

        controller.onQueryChange("  ", token: "tok")
        await controller.submit(token: "tok")
        XCTAssertFalse(controller.hasSearched, "空白查询不触发搜索")

        await controller.useSuggestion("redcode", token: "tok")
        XCTAssertEqual(controller.query, "redcode")
        XCTAssertTrue(controller.hasSearched)

        await controller.clear(token: "tok")
        XCTAssertEqual(controller.query, "")
        XCTAssertFalse(controller.hasSearched)
        XCTAssertTrue(controller.suggestions.isEmpty)
    }

    func testGlobalSearchTruncatesLongQuery() {
        let controller = makeSearch(mock: ActionsMock())
        controller.onQueryChange(String(repeating: "a", count: 500), token: nil)
        XCTAssertEqual(controller.query.count, GlobalSearchController.maxQueryLength)
    }
}

private final class EmptySearchStore: MessageSearchStore {
    func rebuildIndex(roomNamesByID: [String: String]) throws {}
    func searchMessages(
        query: String, roomID: String?, messageType: String?, limit: Int, offset: Int
    ) throws -> LocalMessageSearchResponse {
        LocalMessageSearchResponse(
            results: [],
            stats: LocalMessageSearchStats(totalResults: 0, searchTimeMilliseconds: 0, query: query),
            hasMore: false
        )
    }
}

// MARK: - 展示逻辑

final class ChatPresentationTests: XCTestCase {
    private var calendar: Calendar {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "UTC")!
        return calendar
    }

    private func date(_ iso: String) -> Date {
        let formatter = ISO8601DateFormatter()
        return formatter.date(from: iso)!
    }

    func testListSectionsPutFavoriteAndPinnedOnTop() {
        let chats = [
            ChatSummary(roomID: "f", displayName: "fav", roomType: .favorite),
            ChatSummary(roomID: "p", displayName: "pin", isPinned: true),
            ChatSummary(roomID: "n", displayName: "normal"),
        ]
        let sections = ChatListSections(chats: chats)
        XCTAssertEqual(sections.topCard.map(\.roomID), ["f", "p"])
        XCTAssertEqual(sections.recent.map(\.roomID), ["n"])
    }

    func testGroupAvatarTilesMoveSelfLastAndAddMoreCell() {
        let members = ["me", "a", "b"].map { RoomMember(userID: $0, username: $0) }
        let tiles = GroupAvatarTile.tiles(members: members, currentUserID: "me", memberCount: 9)
        XCTAssertEqual(tiles.compactMap { $0.member?.userID }, ["a", "b", "me"])
        XCTAssertEqual(tiles.last?.moreCount, 6)
        let many = (0..<6).map { RoomMember(userID: "u\($0)", username: "u\($0)") }
        let capped = GroupAvatarTile.tiles(members: many, currentUserID: "", memberCount: 6)
        XCTAssertEqual(capped.count, 4)
        XCTAssertTrue(capped.allSatisfy { $0.member != nil })
    }

    func testListTimeFormatting() {
        let now = date("2026-11-05T12:00:00Z")
        XCTAssertEqual(ChatPresentation.listTime(date("2026-11-05T08:30:00Z"), now: now, calendar: calendar, yesterdayLabel: "昨天"), "08:30")
        XCTAssertEqual(ChatPresentation.listTime(date("2026-11-04T23:59:00Z"), now: now, calendar: calendar, yesterdayLabel: "昨天"), "昨天")
        XCTAssertEqual(ChatPresentation.listTime(date("2026-10-20T09:05:00Z"), now: now, calendar: calendar, yesterdayLabel: "昨天"), "10-20 09:05")
        XCTAssertEqual(ChatPresentation.listTime(nil, now: now, calendar: calendar, yesterdayLabel: "昨天"), "")
    }

    func testDayLabelsAndTimelineInsertSeparators() {
        let today = date("2026-11-05T12:00:00Z")
        func label(_ iso: String) -> String {
            ChatPresentation.dayLabel(
                for: date(iso), today: today, calendar: calendar, locale: Locale(identifier: "en_US"),
                todayLabel: "Today", yesterdayLabel: "Yesterday", dayBeforeYesterdayLabel: "2 days ago"
            )
        }
        XCTAssertEqual(label("2026-11-05T01:00:00Z"), "Today")
        XCTAssertEqual(label("2026-11-04T01:00:00Z"), "Yesterday")
        XCTAssertEqual(label("2026-11-03T01:00:00Z"), "2 days ago")
        XCTAssertEqual(label("2026-10-20T01:00:00Z"), "Oct 20")

        let messages = [
            textMessage("1", timestamp: date("2026-11-04T10:00:00Z")),
            textMessage("2", timestamp: date("2026-11-04T11:00:00Z")),
            textMessage("3", timestamp: date("2026-11-05T09:00:00Z")),
        ]
        let entries = ChatPresentation.timeline(messages: messages, calendar: calendar) { label(ISO8601DateFormatter().string(from: $0)) }
        XCTAssertEqual(entries.count, 5)
        guard case .day(_, let first) = entries[0], case .day(_, let second) = entries[3] else {
            return XCTFail("日期分隔位置不对")
        }
        XCTAssertEqual([first, second], ["Yesterday", "Today"])
    }

    func testHighlightSegmentsAreCaseInsensitiveAndKeepOriginalText() {
        let segments = ChatPresentation.highlightSegments(text: "Hello RedCode, redcode!", query: " redcode ")
        XCTAssertEqual(segments.filter(\.isMatch).map(\.text), ["RedCode", "redcode"])
        XCTAssertEqual(segments.map(\.text).joined(), "Hello RedCode, redcode!")
        XCTAssertEqual(ChatPresentation.highlightSegments(text: "abc", query: "").map(\.isMatch), [false])
        XCTAssertEqual(ChatPresentation.highlightSegments(text: "abc", query: "zzz").map(\.text), ["abc"])
    }

    func testAvatarToneMatchesJavaHashCode() {
        // Java: "a".hashCode() == 97 -> 97 % 8 == 1；"redcode".hashCode() 同算法。
        XCTAssertEqual(ChatPresentation.avatarToneIndex(seed: "a"), 97 % 8)
        XCTAssertEqual(ChatPresentation.avatarToneIndex(seed: "R"), 82 % 8)
        let index = ChatPresentation.avatarToneIndex(seed: "a very long seed that overflows int hashing for sure")
        XCTAssertTrue((0..<8).contains(index))
    }

    func testDeliveryIconRules() {
        XCTAssertEqual(MessageDeliveryIcon.resolve(isSelf: true, isDeleted: false, status: .sending), .sending)
        XCTAssertEqual(MessageDeliveryIcon.resolve(isSelf: true, isDeleted: false, status: .sent), .delivered)
        XCTAssertEqual(MessageDeliveryIcon.resolve(isSelf: true, isDeleted: false, status: .read), .delivered)
        XCTAssertEqual(MessageDeliveryIcon.resolve(isSelf: false, isDeleted: false, status: .sent), .none)
        XCTAssertEqual(MessageDeliveryIcon.resolve(isSelf: false, isDeleted: false, status: .failed), .failed)
        XCTAssertEqual(MessageDeliveryIcon.resolve(isSelf: true, isDeleted: true, status: .failed), .none)
    }

    func testFavoriteTypeMapping() {
        XCTAssertEqual(ChatPresentation.favoriteTypeLabelKey("contact_card"), "chat_type_contact")
        XCTAssertEqual(ChatPresentation.favoriteTypeLabelKey("weird"), "chat_type_message")
        XCTAssertEqual(ChatPresentation.favoriteTypeSymbol("image"), "photo")
    }

    private func textMessage(_ id: String, timestamp: Date) -> ChatMessage {
        ChatMessage(id: id, roomID: "r", senderID: "u", senderName: "u", content: "x", timestamp: timestamp)
    }
}

// MARK: - 编辑后的聊天控制器合并

@MainActor
final class ChatMessageEditedMergeTests: XCTestCase {
    func testMergedKeepsEditedFlagAndNewContent() {
        let old = ChatMessage(id: "m", roomID: "r", senderID: "u", senderName: "u", content: "old", timestamp: Date(timeIntervalSince1970: 1))
        let edited = ChatMessage(
            id: "m", roomID: "r", senderID: "u", senderName: "u", content: "new",
            timestamp: Date(timeIntervalSince1970: 1), isEdited: true, editedAt: Date(timeIntervalSince1970: 5)
        )
        let merged = ChatDetailController.mergeMessages(current: [old], incoming: [edited])
        XCTAssertEqual(merged.first?.content, "new")
        XCTAssertEqual(merged.first?.isEdited, true)
        // 之后的状态更新（置顶/回应）不丢失已编辑标记。
        XCTAssertEqual(merged.first?.replacingPinned(true).isEdited, true)
        XCTAssertEqual(merged.first?.replacingReactions([]).editedAt, Date(timeIntervalSince1970: 5))
    }
}

@MainActor
final class ChatTranslationContextControllerTests: XCTestCase {
    func testRequestForwardsContextAndIsolatesCacheByContext() async {
        let api = TranslationMock()
        await api.configure(results: [
            .success(translateResponse("太好吃了")),
            .success(translateResponse("太棒了")),
        ])
        let controller = MessageTranslationController(api: api, consent: ConsentMock(accepted: true))
        await controller.refreshAvailability(token: "t", force: true)
        let msg = ChatMessage(
            id: "m1", roomID: "r", senderID: "peer", senderName: "peer",
            content: "está muy buena", timestamp: Date(timeIntervalSince1970: 1)
        )
        let food = [TranslationContextMessage(role: "peer", text: "Qué rica sopa")]
        let event = [TranslationContextMessage(role: "reply", text: "Sobres rojos")]

        await controller.request(message: msg, source: .es, target: .zh, token: "t", context: food)
        XCTAssertEqual(controller.items["m1"]?.text, "太好吃了")

        // 相同上下文命中缓存
        await controller.request(message: msg, source: .es, target: .zh, token: "t", context: food)
        // 不同上下文跳过缓存重新请求
        await controller.request(message: msg, source: .es, target: .zh, token: "t", context: event)
        XCTAssertEqual(controller.items["m1"]?.text, "太棒了")

        let reqs = await api.translateRequests()
        XCTAssertEqual(reqs.count, 2)
        XCTAssertEqual(reqs[0].context, food)
        XCTAssertEqual(reqs[1].context, event)
    }
}
