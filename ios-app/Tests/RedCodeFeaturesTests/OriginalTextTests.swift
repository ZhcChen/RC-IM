import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 发送前翻译“发送人看原文”（`original_text`）：请求契约、本地合并/缓存、重试沿用、附件说明文字、编辑、转发附言、
/// 收藏夹排除、翻译到输入框暂存、受保护片段。
@MainActor
final class OriginalTextTests: XCTestCase {
    private let noWait = MessageSendRetryPolicy(maxAttempts: 1, initialDelayNanoseconds: 1, maxDelayNanoseconds: 1) { _ in }

    private func decode(_ json: String) throws -> ChatMessage {
        try JSONDecoder().decode(ChatMessage.self, from: Data(json.utf8))
    }

    private func message(
        _ id: String = "m1", content: String = "Hola", original: String? = nil, sender: String = "u1",
        type: ChatMessageType = .text, parts: [ChatMessagePart] = []
    ) -> ChatMessage {
        ChatMessage(
            id: id, roomID: "r1", senderID: sender, senderName: "Me", content: content, messageType: type,
            timestamp: Date(timeIntervalSince1970: 100), parts: parts, originalText: original
        )
    }

    private func makeCache() throws -> GRDBMessageCacheStore {
        GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
    }

    private func json<T: Encodable>(_ value: T) throws -> [String: Any] {
        let data = try JSONEncoder().encode(value)
        return try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
    }

    // MARK: 请求与解码契约

    func testRequestsEncodeOriginalTextOnlyWhenNonBlank() throws {
        XCTAssertEqual(try json(SendTextMessageRequest(content: "Hola", originalText: "  你好 "))["original_text"] as? String, "你好")
        XCTAssertNil(try json(SendTextMessageRequest(content: "Hola", originalText: "   "))["original_text"])
        XCTAssertNil(try json(SendTextMessageRequest(content: "Hola"))["original_text"])
        let rich = SendRichMessageRequest(content: "Hola", parts: [.text("Hola")], originalText: "你好")
        XCTAssertEqual(try json(rich)["original_text"] as? String, "你好")
        XCTAssertNil(try json(SendRichMessageRequest(parts: [.text("x")]))["original_text"])
        XCTAssertEqual(try json(EditMessageRequest(content: "Hola", originalText: "你好"))["original_text"] as? String, "你好")
        XCTAssertNil(try json(EditMessageRequest(content: "Hola"))["original_text"], "编辑没带原文 = 清空，不能编码空串")
        XCTAssertNil(try json(EditMessageRequest(content: "Hola", originalText: "  "))["original_text"], "空白原文视为没带")
    }

    func testMessageDecodesOriginalTextAndIgnoresBlankOrMistyped() throws {
        let base = #""id":"m1","room_id":"r1","sender_id":"u1","content":"Hola","message_type":"text","created_at":"2026-12-15T00:00:00Z""#
        XCTAssertEqual(try decode("{\(base),\"original_text\":\"你好\"}").originalText, "你好")
        XCTAssertNil(try decode("{\(base),\"original_text\":\"  \"}").originalText)
        XCTAssertNil(try decode("{\(base),\"original_text\":42}").originalText, "类型不对不能让整条消息解析失败")
        XCTAssertNil(try decode("{\(base)}").originalText)
    }

    // MARK: 本地合并

    func testWebSocketFrameWithoutOriginalKeepsLocalOriginal() {
        let local = message(original: "你好")
        let ws = message(original: nil)
        XCTAssertEqual(local.merged(with: ws).originalText, "你好", "WS 帧不带 original_text，不能把本地原文合并成空")
        XCTAssertEqual(ChatDetailController.mergeMessages(current: [local], incoming: [ws]).first?.originalText, "你好")
    }

    func testHistoryValueIsAuthoritativeAndDeletedDropsOriginal() {
        let local = message(original: "旧原文")
        XCTAssertEqual(local.merged(with: message(original: "新原文")).originalText, "新原文")
        var deleted = message(original: nil)
        deleted = ChatMessage(id: "m1", roomID: "r1", senderID: "u1", senderName: "Me", content: "", status: .deleted,
                              timestamp: Date(timeIntervalSince1970: 100), isDeleted: true)
        XCTAssertNil(local.merged(with: deleted).originalText, "已撤回的消息不再保留原文")
    }

    func testPendingOriginalCarriesOverWhenServerEchoReplacesPending() {
        let pending = ChatMessage(
            id: "local-1", roomID: "r1", senderID: "u1", senderName: "Me", content: "Hola", status: .sending,
            timestamp: Date(timeIntervalSince1970: 99), originalText: "你好"
        )
        let echo = message("s1", content: "Hola", original: nil)
        let merged = ChatDetailController.mergeMessages(current: [pending], incoming: [echo])
        XCTAssertEqual(merged.map(\.id), ["s1"])
        XCTAssertEqual(merged.first?.originalText, "你好", "WS 回推先到并替换待发气泡时，原文不能闪没")
    }

    private func seededController(_ seed: ChatMessage) async throws -> ChatDetailController {
        let controller = ChatDetailController(api: OriginalCaptureAPI(), messageCacheStore: try makeCache(), sendRetryPolicy: noWait)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        try controller.applyIncomingMessage(seed)
        return controller
    }

    func testEditResponseIsAuthoritativeForOriginalAndEchoKeepsIt() async throws {
        // 编辑响应没带原文（服务端已清空）：本地旧原文必须清掉。
        var controller = try await seededController(message(content: "Hola", original: "你好"))
        XCTAssertEqual(controller.messages.first?.originalText, "你好")
        try controller.applyEditedMessage(message(content: "Hola amigo", original: nil))
        XCTAssertNil(controller.messages.first?.originalText)
        // 编辑响应带了新原文。
        controller = try await seededController(message(content: "Hola", original: "你好"))
        try controller.applyEditedMessage(message(content: "Hola amigo", original: "你好朋友"))
        XCTAssertEqual(controller.messages.first?.originalText, "你好朋友")
        // 本机刚保存的编辑回声（WS，正文相同）保留原文；别的设备改了正文且帧不带原文则清掉过期原文。
        try controller.applyMessageEdit(messageID: "m1", content: "Hola amigo", editedAt: nil)
        XCTAssertEqual(controller.messages.first?.originalText, "你好朋友")
        try controller.applyMessageEdit(messageID: "m1", content: "Otra cosa", editedAt: nil)
        XCTAssertNil(controller.messages.first?.originalText)
    }

    // MARK: 缓存

    func testOriginalTextRoundTripsThroughCacheAndLegacyRowsAreNil() throws {
        let cache = try makeCache()
        try cache.saveMessages(roomID: "r1", messages: [message("m1", original: "你好"), message("m2", content: "x")].map(\.cacheDraft))
        let restored = try cache.loadMessages(roomID: "r1").map(ChatMessage.init(cacheDraft:))
        XCTAssertEqual(restored.first { $0.id == "m1" }?.originalText, "你好")
        XCTAssertNil(restored.first { $0.id == "m2" }?.originalText)
    }

    // MARK: 发送、重试沿用

    func testSendTextCarriesTranslationAndOriginalSeparately() async throws {
        let api = OriginalCaptureAPI(outcomes: [.success(message("s1", content: "Hola", original: "你好"))])
        let controller = ChatDetailController(api: api, messageCacheStore: try makeCache(), sendRetryPolicy: noWait)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        let sent = try await controller.sendText("Hola", token: "t", currentUserID: "u1", currentUserName: "Me", originalText: "你好")

        XCTAssertEqual(sent?.originalText, "你好")
        let texts = await api.texts
        XCTAssertEqual(texts.count, 1)
        XCTAssertEqual(texts.first?.content, "Hola", "对方只看译文，正文里不能拼原文")
        XCTAssertEqual(texts.first?.original, "你好")
        XCTAssertEqual(controller.messages.first?.originalText, "你好")
    }

    func testFailedSendThenManualResendReusesFinalizedTranslationAndOriginal() async throws {
        let api = OriginalCaptureAPI(outcomes: [
            .failure(NetworkFailure(kind: .offline, message: "offline")),
            .success(message("s1", content: "Hola", original: "你好")),
        ])
        let controller = ChatDetailController(api: api, messageCacheStore: try makeCache(), sendRetryPolicy: noWait)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        do {
            _ = try await controller.sendText("Hola", token: "t", currentUserID: "u1", currentUserName: "Me", originalText: "你好")
            XCTFail("expected failure")
        } catch {}
        let failed = try XCTUnwrap(controller.messages.first)
        XCTAssertEqual(failed.status, .failed)
        XCTAssertEqual(failed.originalText, "你好", "失败的待发消息保留原文")

        _ = try await controller.resendMessage(messageID: failed.id, token: "t")

        let texts = await api.texts
        XCTAssertEqual(texts.map(\.content), ["Hola", "Hola"])
        XCTAssertEqual(texts.map(\.original), ["你好", "你好"], "重发沿用已定稿的译文与原文，不重新翻译")
    }

    func testLinkPreviewTokenPathStillCarriesOriginal() async throws {
        let api = OriginalCaptureAPI(outcomes: [.success(message("s1", content: "Mira https://a.com", original: "看 https://a.com"))])
        let controller = ChatDetailController(api: api, messageCacheStore: try makeCache(), sendRetryPolicy: noWait)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        _ = try await controller.sendText(
            "Mira https://a.com", token: "t", currentUserID: "u1", currentUserName: "Me",
            linkPreviewToken: "tok", originalText: "看 https://a.com"
        )
        let rich = await api.rich
        XCTAssertEqual(rich.count, 1, "翻译路径不能丢链接预览令牌（走 parts）")
        XCTAssertEqual(rich.first?.parts.first?.linkPreviewToken, "tok")
        XCTAssertEqual(rich.first?.original, "看 https://a.com")
    }

    func testMediaCaptionTranslatedAndOriginalSurviveFailureAndResend() async throws {
        let tempURL = FileManager.default.temporaryDirectory.appendingPathComponent("orig-\(UUID().uuidString).png")
        try Data("image-bytes".utf8).write(to: tempURL)
        defer { try? FileManager.default.removeItem(at: tempURL) }
        let prepared = try MediaUploadPreparer.prepareFile(at: tempURL, kind: .image, fileName: "图片.png", contentType: "image/png")
        let api = OriginalCaptureAPI(outcomes: [
            .failure(NetworkFailure(kind: .offline, message: "offline")),
            .success(message("s-media", content: "Hola", original: "你好", type: .mixed)),
        ])
        let controller = ChatDetailController(
            api: api, messageCacheStore: try makeCache(), mediaAPI: MockMediaAPIService(),
            attachmentCache: AttachmentFileCache(rootURL: FileManager.default.temporaryDirectory), sendRetryPolicy: noWait
        )
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        do {
            _ = try await controller.sendPreparedMedia(
                files: [prepared], caption: "Hola", token: "t", currentUserID: "u1", currentUserName: "Me",
                captionOriginalText: "你好"
            )
            XCTFail("expected failure")
        } catch {}
        let failed = try XCTUnwrap(controller.messages.first)
        XCTAssertEqual(failed.status, .failed)
        XCTAssertEqual(failed.originalText, "你好")
        _ = try await controller.resendMessage(messageID: failed.id, token: "t")

        let rich = await api.rich
        XCTAssertEqual(rich.map(\.content), ["Hola", "Hola"])
        XCTAssertEqual(rich.map(\.original), ["你好", "你好"])
        XCTAssertTrue(rich.allSatisfy { $0.parts.allSatisfy { $0.type != .text } }, "说明文字走顶层 content，附件部件不带文字")
        XCTAssertEqual(rich.first?.parts.first?.name, "图片.png", "文件名与附件本身不翻译不改")
    }

    func testMediaWithoutTranslationDoesNotSendOriginal() async throws {
        let tempURL = FileManager.default.temporaryDirectory.appendingPathComponent("orig-\(UUID().uuidString).png")
        try Data("image-bytes".utf8).write(to: tempURL)
        defer { try? FileManager.default.removeItem(at: tempURL) }
        let prepared = try MediaUploadPreparer.prepareFile(at: tempURL, kind: .image, fileName: "a.png", contentType: "image/png")
        let api = OriginalCaptureAPI(outcomes: [.success(message("s-media", content: "hola", type: .mixed))])
        let controller = ChatDetailController(
            api: api, messageCacheStore: try makeCache(), mediaAPI: MockMediaAPIService(),
            attachmentCache: AttachmentFileCache(rootURL: FileManager.default.temporaryDirectory), sendRetryPolicy: noWait
        )
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        _ = try await controller.sendPreparedMedia(files: [prepared], caption: "hola", token: "t", currentUserID: "u1", currentUserName: "Me")
        let rich = await api.rich
        XCTAssertEqual(rich.first?.original, nil)
    }

    func testPlainNoteCarriesOriginalOnlyWhenTranslated() async throws {
        let api = OriginalCaptureAPI(outcomes: [.success(message("n1")), .success(message("n2"))])
        let controller = ChatDetailController(api: api, messageCacheStore: try makeCache(), sendRetryPolicy: noWait)
        _ = try await controller.sendPlainNote(toRoomID: "r2", content: "Hola", originalText: "你好", token: "t")
        _ = try await controller.sendPlainNote(toRoomID: "r2", content: "Hola", token: "t")
        let texts = await api.texts
        XCTAssertEqual(texts.map(\.original), ["你好", nil])
    }

    // MARK: 编辑

    func testSaveEditTranslatesAndSendsOriginalThenBlockedKeepsEditing() async throws {
        let api = EditCaptureAPI()
        let controller = MessageActionsController(api: api)
        let translated = ChatMessage(
            id: "m1", roomID: "r1", senderID: "u1", senderName: "Me", content: "Hola", timestamp: Date(timeIntervalSince1970: 1),
            originalText: "你好"
        )
        // 发送前翻译开启：预填的是原文，译文进 content、新原文进 original_text。
        controller.startEdit(translated, currentUserID: "u1", prefillOriginal: true)
        XCTAssertEqual(controller.editDraft, "你好", "已翻译的消息再次编辑预填原文，不拿译文当原文套娃")
        controller.editDraft = "你好朋友"
        _ = await controller.saveEdit(token: "t") { text in
            XCTAssertEqual(text, "你好朋友")
            return SendTranslationPayload(content: "Hola amigo", originalText: "你好朋友")
        }
        var edits = await api.edits
        XCTAssertEqual(edits.map(\.content), ["Hola amigo"])
        XCTAssertEqual(edits.map(\.original), ["你好朋友"])
        XCTAssertNil(controller.editingMessage)

        // 翻译被拦（返回 nil）：不请求、保留编辑态与草稿。
        controller.startEdit(translated, currentUserID: "u1", prefillOriginal: true)
        controller.editDraft = "改了"
        _ = await controller.saveEdit(token: "t") { _ in nil }
        edits = await api.edits
        XCTAssertEqual(edits.count, 1)
        XCTAssertNotNil(controller.editingMessage)
        XCTAssertEqual(controller.editDraft, "改了")
        XCTAssertFalse(controller.isSavingEdit)

        // 没翻译（开关关）：按原样保存，不带 original_text（服务端清空旧原文）。
        controller.cancelEdit()
        controller.startEdit(translated, currentUserID: "u1")
        controller.editDraft = "Hola otra vez"
        _ = await controller.saveEdit(token: "t")
        edits = await api.edits
        XCTAssertEqual(edits.last?.content, "Hola otra vez")
        XCTAssertNil(edits.last?.original)
    }

    func testSaveEditUnchangedAgainstPrefilledOriginalDoesNotCallServer() async throws {
        let api = EditCaptureAPI()
        let controller = MessageActionsController(api: api)
        let translated = ChatMessage(
            id: "m1", roomID: "r1", senderID: "u1", senderName: "Me", content: "Hola", timestamp: Date(timeIntervalSince1970: 1),
            originalText: "你好"
        )
        controller.startEdit(translated, currentUserID: "u1", prefillOriginal: true)
        var translateCalls = 0
        _ = await controller.saveEdit(token: "t") { _ in translateCalls += 1; return nil }
        let edits = await api.edits
        XCTAssertTrue(edits.isEmpty)
        XCTAssertEqual(translateCalls, 0, "没改动不触发翻译")
        XCTAssertNil(controller.editingMessage)
    }

    // MARK: 转发附言

    func testForwardNoteTranslationFailureBlocksTargetBeforeForwardingAndSuccessCarriesOriginal() async {
        let api = ForwardNoteRecorder()
        var sentNotes: [String] = []
        let chats = [ChatSummary(roomID: "a", displayName: "A"), ChatSummary(roomID: "b", displayName: "B")]
        let controller = MessageForwardController(
            api: api, sourceRoomID: "src", messageIDs: ["m1"], messagePreview: "", chats: chats,
            sendNote: { _, _, _ in nil },
            translateNote: { roomID, text, _ in
                if roomID == "a" { throw ForwardNoteTranslationError(message: "offline") }
                return SendTranslationPayload(content: "Hola", originalText: text)
            },
            sendTranslatedNote: { roomID, payload, _ in
                sentNotes.append("\(roomID):\(payload.content):\(payload.originalText ?? "-")")
                return nil
            }
        )
        controller.toggleTarget("a")
        controller.toggleTarget("b")
        controller.note = "你好"
        await controller.submit(token: "t")
        let calls = await api.calls
        XCTAssertEqual(calls, ["b:m1"], "附言翻译失败的目标整体不发，避免重试造成重复转发")
        XCTAssertEqual(sentNotes, ["b:Hola:你好"])
        XCTAssertEqual(controller.forwardedCount, 1)
        XCTAssertEqual(controller.errorMessage, "offline")
    }

    // MARK: 策略

    func testFavoritesRoomDisablesSendTranslationAndReceiveSkipsIt() {
        let entitlements = AccountEntitlements(values: [AccountEntitlements.Key.sendTranslation: .string("forced")])
        XCTAssertEqual(SendTranslationPolicy.effectiveTier(entitlements, hasService: true, isEndToEndEncrypted: false), .forced)
        XCTAssertEqual(
            SendTranslationPolicy.effectiveTier(entitlements, hasService: true, isEndToEndEncrypted: false, isFavoriteRoom: true), .off
        )
    }

    func testReceiveAutoTranslateIncludesCaptionOfAttachmentMessagesButNotPlaceholders() {
        let image = ChatMessagePart(
            position: 0, partType: .image, attachment: ChatMessageAttachment(key: "k1", name: "中文文件名.png")
        )
        let caption = ChatMessagePart(position: 1, partType: .text, text: "你好，这是图片")
        let withCaption = message("c1", content: "你好，这是图片", sender: "u2", type: .mixed, parts: [image, caption])
        XCTAssertEqual(withCaption.translatableText, "你好，这是图片")
        XCTAssertTrue(ReceiveAutoTranslatePolicy.isIncomingText(withCaption, selfUserID: "me"))

        // 只有图片：content 是服务端写的 `[图片]` 占位摘要，不是说明文字，不翻译；文件名也不翻译。
        let bare = message("c2", content: "[图片]", sender: "u2", type: .image, parts: [image])
        XCTAssertEqual(bare.translatableText, "")
        XCTAssertFalse(ReceiveAutoTranslatePolicy.isIncomingText(bare, selfUserID: "me"))
        // 自己发的不自动翻；系统消息不翻。
        XCTAssertFalse(ReceiveAutoTranslatePolicy.isIncomingText(withCaption, selfUserID: "u2"))
        XCTAssertFalse(ReceiveAutoTranslatePolicy.isIncomingText(message("c3", content: "你好吗", sender: "u2", type: .system), selfUserID: "me"))
        // 纯文字行为不变。
        XCTAssertTrue(ReceiveAutoTranslatePolicy.isIncomingText(message("c4", content: "你好吗", sender: "u2"), selfUserID: "me"))
    }

    func testReceiveAutoTranslateIncludesOwnForeignTextButSkipsChineseAndPreTranslated() {
        let esSelf = message("s-es", content: "Hoy te llevaré a conocer la plataforma", sender: "me")
        let zhSelf = message("s-zh", content: "早上好，今天聊什么", sender: "me")
        let preTranslatedSelf = message("s-orig", content: "Buenos días, Fabian", original: "早上好，Fabian", sender: "me")
        var settings = UserSettings.defaults
        settings.translateReceiveAuto = true
        let entitlements = AccountEntitlements(values: [
            "msg.send_translation": .string("optional"),
            "msg.receive_auto_translate_default": .bool(true),
            "i18n.translation_zh": .bool(true),
        ])
        let picked = ReceiveAutoTranslatePolicy.candidates(
            messages: [esSelf, zhSelf, preTranslatedSelf],
            selfUserID: "me",
            roomType: .privateChat,
            roomMode: 1,
            peerLang: "es",
            account: settings,
            entitlements: entitlements,
            uiLanguageTag: "zh-Hans",
            isBlocked: false,
            isEndToEndEncrypted: false,
            serviceAvailable: true,
            hasRecord: { _ in false }
        )
        XCTAssertEqual(picked.map(\.messageID), ["s-es"])
        XCTAssertEqual(picked.first?.target, .zh)
    }

    // MARK: 翻译到输入框暂存

    func testDraftStashRelatedUntilClearedOrRewritten() {
        let stash = TranslationDraftStash(original: "你好，今天过得怎么样", translated: "Hola, ¿cómo te ha ido hoy?")
        XCTAssertTrue(stash.isRelated(to: "Hola, ¿cómo te ha ido hoy?"))
        XCTAssertTrue(stash.isRelated(to: "Hola, ¿cómo te ha ido hoy amigo?"), "小改仍带原文")
        XCTAssertTrue(stash.isRelated(to: "  Hola, ¿cómo te fue hoy? "), "改一个词仍算相关")
        XCTAssertFalse(stash.isRelated(to: ""), "清空丢弃暂存")
        XCTAssertFalse(stash.isRelated(to: "   "))
        XCTAssertFalse(stash.isRelated(to: "Necesito que me envíes el archivo mañana por la tarde"), "整段重写丢弃暂存")
    }

    // MARK: 受保护片段（提及、链接）

    func testProtectedSpansReachTranslatorVerbatimAndStayInPayload() async {
        let api = RecordingTranslationAPI(reply: "Hola @张三 mira https://example.com/a?b=1 por favor")
        let controller = SendTranslationController(api: api, consent: AcceptedConsent())
        let text = "你好 @张三 看看 https://example.com/a?b=1 谢谢"
        let result = await controller.prepare(original: text, target: .es, keepOriginal: true, token: "t")
        XCTAssertEqual(api.texts, [text], "提及与链接原样交给翻译服务（服务端按占位符保护）")
        XCTAssertEqual(
            result,
            .send(SendTranslationPayload(content: "Hola @张三 mira https://example.com/a?b=1 por favor", originalText: text))
        )
    }

    func testOnlyMentionsOrLinksAreSentUntranslatedAndWithoutOriginal() async {
        let api = RecordingTranslationAPI(reply: "x")
        let controller = SendTranslationController(api: api, consent: AcceptedConsent())
        for text in ["@张三", "@张三 @李四", "https://example.com/x", "@all https://example.com", "a@b.com"] {
            let result = await controller.prepare(original: text, target: .es, keepOriginal: true, token: "t")
            XCTAssertEqual(result, .send(SendTranslationPayload(content: text)), text)
        }
        XCTAssertTrue(api.texts.isEmpty, "只有提及/链接/邮箱时不调用翻译")
        // 提及以空格或标点结束：提及后面有正文就要翻译。（中文里“@张三你好”无空格时整串按提及处理，与服务端 translation_protect 同一规则。）
        XCTAssertEqual(SendTranslationPolicy.decide(original: "@张三 你好", target: .es), .translate(source: .zh, target: .es))
        XCTAssertEqual(SendTranslationPolicy.decide(original: "@张三，你好", target: .es), .translate(source: .zh, target: .es))
    }
}

// MARK: - 替身

private final class AcceptedConsent: TranslationConsentStore, @unchecked Sendable {
    var disclosureAccepted = true
    func setDisclosureAccepted(_ accepted: Bool) { disclosureAccepted = accepted }
}

private final class RecordingTranslationAPI: TranslationAPIService, @unchecked Sendable {
    var texts: [String] = []
    let reply: String
    init(reply: String) { self.reply = reply }
    func fetchStatus(token: String) async throws -> TranslationStatusResponse { TranslationStatusResponse(available: true) }
    func translate(text: String, source: String, target: String, token: String) async throws -> TranslateResponse {
        texts.append(text)
        let escaped = reply.replacingOccurrences(of: "\"", with: "\\\"")
        return try JSONDecoder().decode(
            TranslateResponse.self,
            from: Data(#"{"text":"\#(escaped)","source":"\#(source)","target":"\#(target)","provider":"t","cached":false}"#.utf8)
        )
    }
}

private actor EditCaptureAPI: ChatActionsAPIService {
    struct Edit: Equatable { let content: String; let original: String? }
    private(set) var edits: [Edit] = []

    func editMessage(roomID: String, messageID: String, content: String, token: String) async throws -> ChatMessage {
        try await editMessage(roomID: roomID, messageID: messageID, content: content, originalText: nil, token: token)
    }

    func editMessage(roomID: String, messageID: String, content: String, originalText: String?, token: String) async throws -> ChatMessage {
        edits.append(Edit(content: content, original: originalText))
        return ChatMessage(
            id: messageID, roomID: roomID, senderID: "u1", senderName: "Me", content: content,
            timestamp: Date(timeIntervalSince1970: 1), isEdited: true, originalText: originalText
        )
    }

    func forwardMessage(targetRoomID: String, originalMessageID: String, token: String) async throws -> ChatMessage {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func fetchMessageReads(roomID: String, messageID: String, token: String) async throws -> [MessageReadInfo] { [] }
    func setMessageFavorite(roomID: String, messageID: String, favorite: Bool, token: String) async throws {}
    func fetchFavorites(limit: Int, offset: Int, token: String) async throws -> [FavoriteMessage] { [] }
    func searchSuggestions(prefix: String, token: String) async throws -> [String] { [] }
    func fetchTrendingKeywords(token: String) async throws -> [TrendingKeyword] { [] }
}

private actor ForwardNoteRecorder: ChatActionsAPIService {
    private(set) var calls: [String] = []

    func forwardMessage(targetRoomID: String, originalMessageID: String, token: String) async throws -> ChatMessage {
        calls.append("\(targetRoomID):\(originalMessageID)")
        return ChatMessage(id: "f-\(targetRoomID)", roomID: targetRoomID, senderID: "me", senderName: "me", content: "x", timestamp: Date())
    }
    func editMessage(roomID: String, messageID: String, content: String, token: String) async throws -> ChatMessage {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func fetchMessageReads(roomID: String, messageID: String, token: String) async throws -> [MessageReadInfo] { [] }
    func setMessageFavorite(roomID: String, messageID: String, favorite: Bool, token: String) async throws {}
    func fetchFavorites(limit: Int, offset: Int, token: String) async throws -> [FavoriteMessage] { [] }
    func searchSuggestions(prefix: String, token: String) async throws -> [String] { [] }
    func fetchTrendingKeywords(token: String) async throws -> [TrendingKeyword] { [] }
}

private actor OriginalCaptureAPI: ChatAPIService {
    struct Text: Equatable { let content: String; let original: String? }
    struct Rich { let content: String?; let parts: [OutgoingMessagePart]; let original: String? }
    private(set) var texts: [Text] = []
    private(set) var rich: [Rich] = []
    private var outcomes: [Result<ChatMessage, Error>]

    init(outcomes: [Result<ChatMessage, Error>] = []) { self.outcomes = outcomes }

    private func next() throws -> ChatMessage {
        guard !outcomes.isEmpty else { throw NetworkFailure.http(statusCode: 400, message: "no outcome") }
        return try outcomes.removeFirst().get()
    }

    func sendTextMessage(
        roomID: String, content: String, quotedMessageID: String?, idempotencyKey: String?, originalText: String?, token: String
    ) async throws -> ChatMessage {
        texts.append(Text(content: content, original: originalText))
        return try next()
    }

    func sendRichMessage(
        roomID: String, content: String?, parts: [OutgoingMessagePart], quotedMessageID: String?,
        idempotencyKey: String?, originalText: String?, token: String
    ) async throws -> ChatMessage {
        rich.append(Rich(content: content, parts: parts, original: originalText))
        return try next()
    }

    func sendTextMessage(roomID: String, content: String, quotedMessageID: String?, idempotencyKey: String?, token: String) async throws -> ChatMessage {
        try await sendTextMessage(roomID: roomID, content: content, quotedMessageID: quotedMessageID, idempotencyKey: idempotencyKey, originalText: nil, token: token)
    }
    func sendRichMessage(roomID: String, content: String?, parts: [OutgoingMessagePart], quotedMessageID: String?, idempotencyKey: String?, token: String) async throws -> ChatMessage {
        try await sendRichMessage(roomID: roomID, content: content, parts: parts, quotedMessageID: quotedMessageID, idempotencyKey: idempotencyKey, originalText: nil, token: token)
    }
    func sendTextMessage(roomID: String, content: String, quotedMessageID: String?, token: String) async throws -> ChatMessage {
        try await sendTextMessage(roomID: roomID, content: content, quotedMessageID: quotedMessageID, idempotencyKey: nil, originalText: nil, token: token)
    }
    func sendRichMessage(roomID: String, content: String?, parts: [OutgoingMessagePart], quotedMessageID: String?, token: String) async throws -> ChatMessage {
        try await sendRichMessage(roomID: roomID, content: content, parts: parts, quotedMessageID: quotedMessageID, idempotencyKey: nil, originalText: nil, token: token)
    }

    func fetchChats(token: String) async throws -> [ChatSummary] { [] }
    func loadMessages(roomID: String, token: String, limit: Int, beforeID: String?, sinceID: String?) async throws -> [ChatMessage] { [] }
    func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {}
    func deleteChat(roomID: String, token: String) async throws {}
    func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage {
        throw NetworkFailure(kind: .invalidResponse, message: "unused")
    }
    func setMessagePinned(roomID: String, messageID: String, pinned: Bool, token: String) async throws {}
    func addMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func removeMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func fetchMessageReactions(roomID: String, messageID: String, token: String) async throws -> [MessageReactionSummary] { [] }
}
