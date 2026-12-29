import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// 订阅套餐 zh_customer 的两项翻译能力：接收自动翻译判定、目标语言、skip、发送前翻译决策与控制器行为。
final class TranslationPolicyTests: XCTestCase {
    // MARK: 夹具

    private let selfID = "me"

    private func message(
        _ id: String, from sender: String = "peer", text: String, type: ChatMessageType = .text,
        status: ChatMessageStatus? = .sent, deleted: Bool = false, originalText: String? = nil
    ) -> ChatMessage {
        ChatMessage(
            id: id, roomID: "r1", senderID: sender, senderName: sender, content: text,
            messageType: type, status: status, timestamp: Date(timeIntervalSince1970: 1_000),
            isDeleted: deleted, originalText: originalText
        )
    }

    private var zhCustomer: AccountEntitlements {
        AccountEntitlements(values: [
            "msg.send_translation": .string("optional"),
            "msg.receive_auto_translate_default": .bool(true),
            "i18n.translation_zh": .bool(true),
        ])
    }

    private func settings(auto: Bool = true, target: String? = nil, skip: [String] = []) -> UserSettings {
        var value = UserSettings.defaults
        value.translateReceiveAuto = auto
        value.translateTargetLang = target
        value.translateSkipLangs = skip
        return value
    }

    private func candidates(
        _ messages: [ChatMessage],
        roomType: ChatType = .privateChat,
        roomMode: Int = 0,
        peerLang: String? = nil,
        account: UserSettings? = nil,
        entitlements: AccountEntitlements? = nil,
        ui: String = "en",
        blocked: Bool = false,
        e2ee: Bool = false,
        available: Bool = true,
        hasRecord: @escaping (String) -> Bool = { _ in false }
    ) -> [AutoTranslateCandidate] {
        ReceiveAutoTranslatePolicy.candidates(
            messages: messages, selfUserID: selfID, roomType: roomType, roomMode: roomMode, peerLang: peerLang,
            account: account ?? settings(), entitlements: entitlements ?? zhCustomer, uiLanguageTag: ui,
            isBlocked: blocked, isEndToEndEncrypted: e2ee, serviceAvailable: available, hasRecord: hasRecord
        )
    }

    // MARK: 开关

    func testEnabledNeedsEntitlementEvenWhenAccountDefaultIsOn() {
        XCTAssertFalse(ReceiveAutoTranslatePolicy.enabled(roomMode: 0, account: settings(), entitlements: .none))
        XCTAssertFalse(ReceiveAutoTranslatePolicy.enabled(roomMode: 1, account: settings(), entitlements: .none))
        XCTAssertTrue(ReceiveAutoTranslatePolicy.enabled(roomMode: 0, account: settings(), entitlements: zhCustomer))
    }

    func testRoomModeOverridesAccountSetting() {
        XCTAssertTrue(ReceiveAutoTranslatePolicy.enabled(roomMode: 1, account: settings(auto: false), entitlements: zhCustomer))
        XCTAssertFalse(ReceiveAutoTranslatePolicy.enabled(roomMode: 2, account: settings(auto: true), entitlements: zhCustomer))
        XCTAssertFalse(ReceiveAutoTranslatePolicy.enabled(roomMode: 0, account: settings(auto: false), entitlements: zhCustomer))
        // 账号设置还没读到：跟随账号时按关闭，不替用户默认开。
        XCTAssertFalse(ReceiveAutoTranslatePolicy.enabled(roomMode: 0, account: nil, entitlements: zhCustomer))
    }

    // MARK: 目标语言

    func testTargetLanguageRules() {
        let zhOwner = zhCustomer
        let noZh = AccountEntitlements(values: ["msg.receive_auto_translate_default": .bool(true)])
        XCTAssertEqual(ReceiveAutoTranslatePolicy.targetLanguage(account: settings(target: "en"), entitlements: noZh, uiLanguageTag: "zh-Hans"), .en)
        XCTAssertEqual(ReceiveAutoTranslatePolicy.targetLanguage(account: settings(target: "es"), entitlements: noZh, uiLanguageTag: "en"), .es)
        XCTAssertEqual(ReceiveAutoTranslatePolicy.targetLanguage(account: settings(target: "zh"), entitlements: zhOwner, uiLanguageTag: "en"), .zh)
        // zh 没有 i18n.translation_zh 权益：回落界面语言映射。
        XCTAssertEqual(ReceiveAutoTranslatePolicy.targetLanguage(account: settings(target: "zh"), entitlements: noZh, uiLanguageTag: "es-ES"), .es)
        XCTAssertEqual(ReceiveAutoTranslatePolicy.targetLanguage(account: settings(target: "zh"), entitlements: noZh, uiLanguageTag: "fr"), .en)
        // 未设置：跟随界面语言。
        XCTAssertEqual(ReceiveAutoTranslatePolicy.targetLanguage(account: settings(), entitlements: noZh, uiLanguageTag: "zh-Hant"), .zh)
        XCTAssertEqual(ReceiveAutoTranslatePolicy.targetLanguage(account: nil, entitlements: noZh, uiLanguageTag: "es"), .es)
        XCTAssertEqual(ReceiveAutoTranslatePolicy.targetLanguage(account: settings(target: "xx"), entitlements: noZh, uiLanguageTag: "de"), .en)
    }

    // MARK: 候选消息

    func testTranslatesOnlyPeerPlainTextAndSkipsOwnAndOthers() {
        let list = [
            message("own", from: selfID, text: "你好吗", originalText: "Hello"),
            message("img", text: "你好吗", type: .image),
            message("sys", text: "你好吗", type: .system),
            message("sending", text: "你好吗", status: .sending),
            message("failed", text: "你好吗", status: .failed),
            message("deleted", text: "你好吗", deleted: true),
            message("emoji", text: "😀😀 123"),
            message("link", text: "https://example.com/a"),
            message("ok", text: "你好吗"),
        ]
        let result = candidates(list, ui: "es")
        XCTAssertEqual(result.map(\.messageID), ["ok"])
        XCTAssertEqual(result.first?.source, .zh)
        XCTAssertEqual(result.first?.target, .es)
    }

    func testNothingWhenFavoriteBlockedE2eeUnavailableOrNoEntitlement() {
        let list = [message("a", text: "你好吗")]
        XCTAssertEqual(candidates(list, ui: "es").count, 1)
        XCTAssertTrue(candidates(list, roomType: .favorite, ui: "es").isEmpty)
        XCTAssertTrue(candidates(list, ui: "es", blocked: true).isEmpty)
        XCTAssertTrue(candidates(list, ui: "es", e2ee: true).isEmpty)
        XCTAssertTrue(candidates(list, ui: "es", available: false).isEmpty)
        XCTAssertTrue(candidates(list, entitlements: AccountEntitlements.none, ui: "es").isEmpty)
        XCTAssertTrue(candidates(list, roomMode: 2, ui: "es").isEmpty)
    }

    func testEncryptedMessageIsNeverSent() {
        let encrypted = ChatMessage(
            id: "enc", roomID: "r1", senderID: "peer", senderName: "peer", content: "你好吗",
            encryptionMetadata: ChatEncryptionMetadata(
                protocolName: "mls", version: 1, epoch: 1, senderDeviceID: "d", contentType: "text"
            ),
            timestamp: Date(), isDeleted: false
        )
        XCTAssertTrue(candidates([encrypted], ui: "es").isEmpty)
    }

    func testSkipLanguageAndSameLanguageAreNotTranslated() {
        let zh = message("zh", text: "你好吗")
        let en = message("en", text: "How are you today")
        // 账号“不翻译的语言”命中原文语言（取前两位小写比较）。
        XCTAssertEqual(candidates([zh, en], account: settings(skip: ["ZH"]), ui: "es").map(\.messageID), ["en"])
        XCTAssertEqual(candidates([zh, en], account: settings(skip: ["zh-CN"]), ui: "es").map(\.messageID), ["en"])
        // 原文已是目标语言。
        XCTAssertEqual(candidates([zh, en], ui: "en").map(\.messageID), ["zh"])
        // 会话设置的对方语言优先于文字识别。
        XCTAssertTrue(candidates([en], peerLang: "es", account: settings(target: "es"), ui: "en").isEmpty)
    }

    func testRecentLimitCountsHandledMessagesButDoesNotRepeatThem() {
        let list = (1...9).map { message("m\($0)", text: "你好吗 \($0)") }
        let all = candidates(list, ui: "es")
        XCTAssertEqual(all.map(\.messageID), ["m9", "m8", "m7", "m6", "m5", "m4"])
        // 已有记录（或在途）的不再翻，但仍占最近 6 条的名额。
        let withRecords = candidates(list, ui: "es", hasRecord: { $0 == "m9" || $0 == "m8" })
        XCTAssertEqual(withRecords.map(\.messageID), ["m7", "m6", "m5", "m4"])
    }

    // MARK: 发送前翻译

    func testSendTierRules() {
        let optional = AccountEntitlements(values: ["msg.send_translation": .string("optional")])
        let forced = AccountEntitlements(values: ["msg.send_translation": .string("forced")])
        XCTAssertEqual(SendTranslationPolicy.effectiveTier(.none, hasService: true, isEndToEndEncrypted: false), .off)
        XCTAssertEqual(SendTranslationPolicy.effectiveTier(optional, hasService: true, isEndToEndEncrypted: false), .optional)
        XCTAssertEqual(SendTranslationPolicy.effectiveTier(optional, hasService: false, isEndToEndEncrypted: false), .off)
        XCTAssertEqual(SendTranslationPolicy.effectiveTier(optional, hasService: true, isEndToEndEncrypted: true), .off)
        XCTAssertEqual(SendTranslationPolicy.effectiveTier(forced, hasService: true, isEndToEndEncrypted: true), .forced)
        XCTAssertTrue(SendTranslationPolicy.isActive(tier: .forced, optionalOn: false))
        XCTAssertFalse(SendTranslationPolicy.isActive(tier: .optional, optionalOn: false))
        XCTAssertTrue(SendTranslationPolicy.isActive(tier: .optional, optionalOn: true))
        XCTAssertFalse(SendTranslationPolicy.isActive(tier: .off, optionalOn: true))
    }

    func testSendPairUsesDefaultPairOtherwiseZhToEs() {
        let custom = AccountEntitlements(values: [
            "msg.send_translation.default_pair": .object(["source": .string("en"), "target": .string("zh")]),
        ])
        XCTAssertEqual(SendTranslationPolicy.pair(custom).source, .en)
        XCTAssertEqual(SendTranslationPolicy.pair(custom).target, .zh)
        XCTAssertEqual(SendTranslationPolicy.pair(.none).source, .zh)
        XCTAssertEqual(SendTranslationPolicy.pair(.none).target, .es)
        let unknown = AccountEntitlements(values: [
            "msg.send_translation.default_pair": .object(["source": .string("fr"), "target": .string("zh")]),
        ])
        XCTAssertEqual(SendTranslationPolicy.pair(unknown).target, .es)
    }

    func testSendDecision() {
        XCTAssertEqual(SendTranslationPolicy.decide(original: "你好", target: .es), .translate(source: .zh, target: .es))
        XCTAssertEqual(SendTranslationPolicy.decide(original: "hello there", target: .es), .translate(source: .en, target: .es))
        XCTAssertEqual(SendTranslationPolicy.decide(original: "Hola, ¿cómo estás?", target: .es), .sendOriginal)
        XCTAssertEqual(SendTranslationPolicy.decide(original: "😀 123", target: .es), .sendOriginal)
        XCTAssertEqual(SendTranslationPolicy.decide(original: "https://example.com", target: .es), .sendOriginal)
        XCTAssertEqual(SendTranslationPolicy.decide(original: String(repeating: "你", count: 5001), target: .es), .tooLong)
        XCTAssertEqual(SendTranslationPolicy.decide(original: String(repeating: "你", count: 5000), target: .es), .translate(source: .zh, target: .es))
    }

    func testSendOutcomeFailureNeverFallsBackToOriginal() {
        let offline = NetworkFailure(kind: .offline, message: "offline")
        XCTAssertEqual(SendTranslationPolicy.outcome(original: "你好", translated: .failure(offline), keepOriginal: true), .blocked(.network))
        let disabled = NetworkFailure(kind: .server, message: "translation.disabled", statusCode: 503)
        XCTAssertEqual(SendTranslationPolicy.outcome(original: "你好", translated: .failure(disabled), keepOriginal: false), .blocked(.disabled))
        XCTAssertEqual(SendTranslationPolicy.outcome(original: "你好", translated: .success("Hola"), keepOriginal: true), .send(SendTranslationPayload(content: "Hola", originalText: "你好")))
        XCTAssertEqual(SendTranslationPolicy.outcome(original: "你好", translated: .success("Hola"), keepOriginal: false), .send(SendTranslationPayload(content: "Hola")))
        // 译文为空：按 compose 规则发原文。
        XCTAssertEqual(SendTranslationPolicy.outcome(original: " 你好 ", translated: .success("  "), keepOriginal: true), .send(SendTranslationPayload(content: "你好")))
    }
}

// MARK: - 控制器

private final class StubTranslationAPI: TranslationAPIService, @unchecked Sendable {
    var calls: [(text: String, source: String, target: String)] = []
    var failure: Error?
    var reply = "Hola"

    func fetchStatus(token: String) async throws -> TranslationStatusResponse { TranslationStatusResponse(available: true) }

    func translate(text: String, source: String, target: String, token: String) async throws -> TranslateResponse {
        calls.append((text, source, target))
        if let failure { throw failure }
        return try JSONDecoder().decode(
            TranslateResponse.self,
            from: Data(#"{"text":"\#(reply)","source":"\#(source)","target":"\#(target)","provider":"t","cached":false}"#.utf8)
        )
    }
}

private final class StubConsent: TranslationConsentStore {
    var disclosureAccepted: Bool
    init(_ accepted: Bool) { disclosureAccepted = accepted }
    func setDisclosureAccepted(_ accepted: Bool) { disclosureAccepted = accepted }
}

@MainActor
final class TranslationControllersTests: XCTestCase {
    func testSendPrepareWaitsForDisclosureWithoutCallingServer() async {
        let api = StubTranslationAPI()
        let consent = StubConsent(false)
        let controller = SendTranslationController(api: api, consent: consent)
        let result = await controller.prepare(original: "你好", target: .es, keepOriginal: true, token: "t")
        XCTAssertEqual(result, .needsDisclosure)
        XCTAssertTrue(controller.pendingDisclosure)
        XCTAssertTrue(api.calls.isEmpty)
        controller.confirmDisclosure()
        XCTAssertTrue(consent.disclosureAccepted)
        let again = await controller.prepare(original: "你好", target: .es, keepOriginal: true, token: "t")
        XCTAssertEqual(again, .send(SendTranslationPayload(content: "Hola", originalText: "你好")))
        XCTAssertEqual(api.calls.first?.source, "zh")
        XCTAssertEqual(api.calls.first?.target, "es")
    }

    func testSendPrepareFailureBlocksAndRecordsReason() async {
        let api = StubTranslationAPI()
        api.failure = NetworkFailure(kind: .timeout, message: "timeout")
        let controller = SendTranslationController(api: api, consent: StubConsent(true))
        let result = await controller.prepare(original: "你好", target: .es, keepOriginal: true, token: "t")
        XCTAssertEqual(result, .blocked)
        XCTAssertEqual(controller.failure, .timeout)
        XCTAssertFalse(controller.isBusy)
    }

    func testSendPrepareBlockedInE2eeAndTooLongAndPassesThroughNonTranslatable() async {
        let api = StubTranslationAPI()
        let e2ee = SendTranslationController(api: api, consent: StubConsent(true), isEndToEndEncrypted: { true })
        let blocked = await e2ee.prepare(original: "你好", target: .es, keepOriginal: true, token: "t")
        XCTAssertEqual(blocked, .blocked)
        XCTAssertEqual(e2ee.failure, .e2eeDisabled)

        let plain = SendTranslationController(api: api, consent: StubConsent(true))
        let tooLong = await plain.prepare(original: String(repeating: "你", count: 5001), target: .es, keepOriginal: true, token: "t")
        XCTAssertEqual(tooLong, .blocked)
        XCTAssertEqual(plain.failure, .textTooLong)
        let emoji = await plain.prepare(original: "😀", target: .es, keepOriginal: true, token: "t")
        XCTAssertEqual(emoji, .send(SendTranslationPayload(content: "😀")))
        XCTAssertTrue(api.calls.isEmpty)
    }

    func testAutoTranslateIsSilentOnFailureAndNotRetried() async throws {
        let api = StubTranslationAPI()
        api.failure = NetworkFailure(kind: .timeout, message: "timeout")
        let controller = MessageTranslationController(api: api, consent: StubConsent(true))
        await controller.refreshAvailability(token: "t", force: true)
        let candidate = AutoTranslateCandidate(messageID: "m1", text: "你好吗", source: .zh, target: .es)
        controller.autoTranslate([candidate], token: "t")
        try await Task.sleep(nanoseconds: 200_000_000)
        XCTAssertNil(controller.items["m1"], "自动翻译失败不在气泡里留错误")
        XCTAssertEqual(api.calls.count, 1)
        controller.autoTranslate([candidate], token: "t")
        try await Task.sleep(nanoseconds: 200_000_000)
        XCTAssertEqual(api.calls.count, 1, "失败的不自动重试")
    }

    func testAutoTranslateSucceedsAndWaitsForDisclosure() async throws {
        let api = StubTranslationAPI()
        let consent = StubConsent(false)
        let controller = MessageTranslationController(api: api, consent: consent)
        await controller.refreshAvailability(token: "t", force: true)
        let candidate = AutoTranslateCandidate(messageID: "m1", text: "你好吗", source: .zh, target: .es)
        controller.autoTranslate([candidate], token: "t")
        try await Task.sleep(nanoseconds: 100_000_000)
        XCTAssertTrue(api.calls.isEmpty, "首次使用说明没确认前不发送任何文字")
        consent.setDisclosureAccepted(true)
        controller.autoTranslate([candidate], token: "t")
        try await Task.sleep(nanoseconds: 200_000_000)
        XCTAssertEqual(controller.items["m1"]?.phase, .success)
        XCTAssertEqual(controller.items["m1"]?.text, "Hola")
    }

    func testAutoTranslateDisabledInE2ee() async throws {
        let api = StubTranslationAPI()
        let controller = MessageTranslationController(api: api, consent: StubConsent(true), isEndToEndEncrypted: { true })
        await controller.refreshAvailability(token: "t", force: true)
        XCTAssertTrue(controller.available)
        controller.autoTranslate([AutoTranslateCandidate(messageID: "m1", text: "你好吗", source: .zh, target: .es)], token: "t")
        try await Task.sleep(nanoseconds: 100_000_000)
        XCTAssertTrue(api.calls.isEmpty)
    }

    func testConfirmDisclosurePublishesAcceptedStateAndStartsPendingRequest() async throws {
        let api = StubTranslationAPI()
        let consent = StubConsent(false)
        let controller = MessageTranslationController(api: api, consent: consent)
        await controller.refreshAvailability(token: "t", force: true)
        XCTAssertFalse(controller.disclosureAccepted)
        let message = ChatMessage(
            id: "m1", roomID: "r1", senderID: "peer", senderName: "peer", content: "Hola",
            messageType: .text, status: .sent, timestamp: Date(timeIntervalSince1970: 1_000), isDeleted: false
        )
        await controller.request(message: message, source: .es, target: .zh, token: "t")
        XCTAssertNotNil(controller.pendingDisclosure)
        XCTAssertTrue(api.calls.isEmpty)

        controller.confirmDisclosureNow(token: "t")
        XCTAssertTrue(controller.disclosureAccepted)
        try await Task.sleep(nanoseconds: 200_000_000)
        XCTAssertEqual(controller.items["m1"]?.phase, .success)
        XCTAssertEqual(api.calls.count, 1)
        XCTAssertEqual(api.calls.first?.target, "zh")
    }

    func testContextBuilderSkipsDeletedSystemAndDuplicatesQuote() {
        let selfID = "me"
        func msg(
            _ id: String, from sender: String = "peer", text: String,
            type: ChatMessageType = .text, deleted: Bool = false
        ) -> ChatMessage {
            ChatMessage(
                id: id, roomID: "r1", senderID: sender, senderName: sender, content: text,
                messageType: type, status: .sent, timestamp: Date(timeIntervalSince1970: 1_000), isDeleted: deleted
            )
        }
        let q = msg("q1", text: "Hoy empieza la dinámica")
        let target = ChatMessage(
            id: "target", roomID: "r1", senderID: "peer", senderName: "peer",
            content: "está muy buena chicos", messageType: .text, status: .sent,
            timestamp: Date(timeIntervalSince1970: 1_000), isDeleted: false,
            quotedMessage: ChatMessageQuote(
                id: "q1", roomID: "r1", senderID: "peer", senderName: "peer",
                content: "Hoy empieza la dinámica"
            )
        )
        let list = [
            msg("old", text: "demasiado viejo"),
            q,
            msg("sys", text: "alguien entró", type: .system),
            msg("del", text: "borrado", deleted: true),
            msg("me1", from: selfID, text: "voy a mirar"),
            msg("long", text: "  " + String(repeating: "a", count: 260)),
            target,
        ]
        let built = TranslationContextBuilder.build(messages: list, target: target, selfUserID: selfID)
        XCTAssertEqual(built, [
            TranslationContextMessage(role: "peer", text: "demasiado viejo"),
            TranslationContextMessage(role: "self", text: "voy a mirar"),
            TranslationContextMessage(role: "peer", text: String(repeating: "a", count: 240)),
            TranslationContextMessage(role: "reply", text: "Hoy empieza la dinámica"),
        ])
    }
}
