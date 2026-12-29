import XCTest
@testable import RedCodeNetworking

private actor RecordingTransport: HTTPTransport {
    private var responses: [(Int, Data)]
    private(set) var requests: [URLRequest] = []

    init(_ responses: [(Int, String)]) {
        self.responses = responses.map { ($0.0, Data($0.1.utf8)) }
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        requests.append(request)
        let (status, data) = responses.isEmpty ? (200, Data("{}".utf8)) : responses.removeFirst()
        let response = HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: nil)!
        return (data, response)
    }

    func recorded() -> [URLRequest] { requests }
}

final class ChatActionsAPITests: XCTestCase {
    private func makeClient(_ responses: [(Int, String)]) -> (ChatActionsAPIClient, RecordingTransport) {
        let transport = RecordingTransport(responses)
        let client = ChatActionsAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))
        return (client, transport)
    }

    func testEndpointsMatchServerRoutes() {
        XCTAssertEqual(ChatActionsEndpoint.editMessage(roomID: "r", messageID: "m").method, .patch)
        XCTAssertEqual(ChatActionsEndpoint.editMessage(roomID: "r", messageID: "m").path, "/rooms/r/messages/m")
        XCTAssertEqual(ChatActionsEndpoint.forwardMessage(targetRoomID: "t").path, "/rooms/t/messages/forward")
        XCTAssertEqual(ChatActionsEndpoint.messageReads(roomID: "r", messageID: "m").path, "/rooms/r/messages/m/reads")
        XCTAssertEqual(ChatActionsEndpoint.messageReads(roomID: "r", messageID: "m").queryItems, [URLQueryItem(name: "meta", value: "1")])
        XCTAssertEqual(ChatActionsEndpoint.favoriteMessage(roomID: "r", messageID: "m", favorite: true).method, .post)
        XCTAssertEqual(ChatActionsEndpoint.favoriteMessage(roomID: "r", messageID: "m", favorite: false).method, .delete)
        XCTAssertEqual(ChatActionsEndpoint.favorites(limit: 500, offset: -3).queryItems.map { "\($0.name)=\($0.value ?? "")" },
                       ["limit=100", "offset=0"])
        XCTAssertEqual(ChatActionsEndpoint.searchSuggestions(prefix: " ab ", limit: 99).queryItems.map { "\($0.name)=\($0.value ?? "")" },
                       ["prefix=ab", "limit=20"])
        XCTAssertEqual(ChatActionsEndpoint.trendingKeywords.path, "/messages/search/trending")
    }

    func testEditMessageSendsPatchWithTrimmedContentAndDecodesEditedFlag() async throws {
        let (client, transport) = makeClient([(200, """
        {"id":"m1","room_id":"r1","sender_id":"u1","content":"new","message_type":"text",
         "created_at":"2026-11-05T10:00:00Z","is_edited":true,"edited_at":"2026-11-05T10:01:00Z"}
        """)])
        let message = try await client.editMessage(roomID: "r1", messageID: "m1", content: "  new \n", token: "tok")
        let recordedRequests = await transport.recorded()
        let request = try XCTUnwrap(recordedRequests.first)
        XCTAssertEqual(request.httpMethod, "PATCH")
        XCTAssertEqual(request.url?.path, "/rooms/r1/messages/m1")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Authorization"), "Bearer tok")
        let body = try JSONSerialization.jsonObject(with: try XCTUnwrap(request.httpBody)) as? [String: Any]
        XCTAssertEqual(body?["content"] as? String, "new")
        XCTAssertTrue(message.isEdited)
        XCTAssertNotNil(message.editedAt)
        XCTAssertEqual(message.content, "new")
    }

    func testEditMessageMapsServerRejectionToNetworkFailure() async {
        let (client, _) = makeClient([(400, #"{"message":"消息内容不能为空"}"#)])
        do {
            _ = try await client.editMessage(roomID: "r1", messageID: "m1", content: "x", token: "tok")
            XCTFail("应当抛出错误")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.statusCode, 400)
            XCTAssertEqual(failure.message, "消息内容不能为空")
        } catch {
            XCTFail("错误类型不对: \(error)")
        }
    }

    func testForwardMessagePostsOriginalIDToTargetRoom() async throws {
        let (client, transport) = makeClient([(200, """
        {"message":{"id":"new","room_id":"t","sender_id":"u1","content":"hi","message_type":"text","created_at":"2026-11-05T10:00:00Z"}}
        """)])
        let forwarded = try await client.forwardMessage(targetRoomID: "t", originalMessageID: "orig", token: "tok")
        let recordedRequests = await transport.recorded()
        let request = try XCTUnwrap(recordedRequests.first)
        XCTAssertEqual(request.httpMethod, "POST")
        XCTAssertEqual(request.url?.path, "/rooms/t/messages/forward")
        let body = try JSONSerialization.jsonObject(with: try XCTUnwrap(request.httpBody)) as? [String: Any]
        XCTAssertEqual(body?["original_message_id"] as? String, "orig")
        XCTAssertNil(body?["idempotency_key"], "不带幂等键时不发送该字段")
        XCTAssertEqual(forwarded.roomID, "t")
    }

    func testForwardMessageSendsIdempotencyKey() async throws {
        let (client, transport) = makeClient([(200, """
        {"message":{"id":"new","room_id":"t","sender_id":"u1","content":"hi","message_type":"text","created_at":"2026-11-05T10:00:00Z"}}
        """)])
        _ = try await client.forwardMessage(targetRoomID: "t", originalMessageID: "orig", idempotencyKey: "k-1", token: "tok")
        let recorded = await transport.recorded()
        let request = try XCTUnwrap(recorded.first)
        let body = try JSONSerialization.jsonObject(with: try XCTUnwrap(request.httpBody)) as? [String: Any]
        XCTAssertEqual(body?["original_message_id"] as? String, "orig")
        XCTAssertEqual(body?["idempotency_key"] as? String, "k-1")
    }

    func testFavoritesDecodeCamelCaseAndFavoriteToggleMethods() async throws {
        let (client, transport) = makeClient([
            (200, """
            {"items":[{"messageId":"m1","roomId":"r1","senderId":"u1","content":"hello","messageType":"text",
            "messageCreatedAt":"2026-11-05T10:00:00.123+00:00","favoritedAt":"2026-11-05T11:00:00Z"}],"total":1}
            """),
            (200, "{}"), (200, "{}"),
        ])
        let items = try await client.fetchFavorites(limit: 50, offset: 0, token: "tok")
        XCTAssertEqual(items.map(\.messageID), ["m1"])
        XCTAssertEqual(items.first?.roomID, "r1")
        XCTAssertNotNil(items.first?.messageCreatedAt)
        XCTAssertNotNil(items.first?.favoritedAt)
        try await client.setMessageFavorite(roomID: "r1", messageID: "m1", favorite: true, token: "tok")
        try await client.setMessageFavorite(roomID: "r1", messageID: "m1", favorite: false, token: "tok")
        let methods = await transport.recorded().map { $0.httpMethod ?? "" }
        XCTAssertEqual(methods, ["GET", "POST", "DELETE"])
    }

    func testReadsSuggestionsAndTrendingDecode() async throws {
        let (client, _) = makeClient([
            (200, #"[{"user_id":"u2","username":"bob","nickname":null,"avatar_url":null,"read_at":"2026-11-05T10:00:00Z"}]"#),
            (200, #"["redcode","red packet"]"#),
            (200, #"[{"keyword":"hello","frequency":3},{"keyword":"x"}]"#),
        ])
        let reads = try await client.fetchMessageReads(roomID: "r", messageID: "m", token: "t")
        XCTAssertEqual(reads.first?.displayName, "bob")
        XCTAssertNotNil(reads.first?.readAt)
        let suggestions = try await client.searchSuggestions(prefix: "re", token: "t")
        XCTAssertEqual(suggestions, ["redcode", "red packet"])
        let trending = try await client.fetchTrendingKeywords(token: "t")
        XCTAssertEqual(trending.map(\.keyword), ["hello", "x"])
        XCTAssertEqual(trending.map(\.frequency), [3, 0])
    }

    func testMessageReadListRequestsMetaAndDecodesRestrictionObject() async throws {
        let (client, transport) = makeClient([
            (200, #"{"readers":[{"user_id":"u2","username":"bob","read_at":"2026-11-05T10:00:00Z","read_at_approximate":true},{"user_id":"u3","username":"carol","read_at":"2026-11-05T10:01:00Z"}],"restricted":false,"restricted_reason":null,"member_limit":100,"expire_seconds":604800}"#),
            (200, #"{"readers":[],"restricted":true,"restricted_reason":"group_too_large","member_limit":100,"expire_seconds":604800}"#),
            (200, #"{"readers":[],"restricted":true,"restricted_reason":"not_sender","member_limit":100,"expire_seconds":604800}"#),
            (200, #"{"readers":[],"restricted":true,"restricted_reason":"some_future_reason"}"#),
        ])
        let open = try await client.fetchMessageReadList(roomID: "r", messageID: "m", token: "t")
        XCTAssertFalse(open.restricted)
        XCTAssertNil(open.restrictedReason)
        XCTAssertEqual(open.memberLimit, 100)
        XCTAssertEqual(open.expireSeconds, 604_800)
        XCTAssertEqual(open.readers.map(\.userID), ["u2", "u3"])
        XCTAssertTrue(open.readers[0].readAtApproximate)
        XCTAssertNotNil(open.readers[0].readAt)
        XCTAssertNil(open.readers[0].displayReadAt, "近似时间不显示")
        XCTAssertFalse(open.readers[1].readAtApproximate, "缺省为精确时间")
        XCTAssertNotNil(open.readers[1].displayReadAt)

        let large = try await client.fetchMessageReadList(roomID: "r", messageID: "m", token: "t")
        XCTAssertTrue(large.restricted)
        XCTAssertEqual(large.restrictedReason, MessageReadList.reasonGroupTooLarge)
        let notSender = try await client.fetchMessageReadList(roomID: "r", messageID: "m", token: "t")
        XCTAssertEqual(notSender.restrictedReason, MessageReadList.reasonNotSender)
        let unknown = try await client.fetchMessageReadList(roomID: "r", messageID: "m", token: "t")
        XCTAssertTrue(unknown.restricted)
        XCTAssertEqual(unknown.restrictedReason, "some_future_reason")
        XCTAssertNil(unknown.memberLimit)

        let urls = await transport.recorded().compactMap { $0.url }
        XCTAssertEqual(urls.count, 4)
        for url in urls {
            XCTAssertTrue(url.path.hasSuffix("/rooms/r/messages/m/reads"))
            XCTAssertEqual(URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems, [URLQueryItem(name: "meta", value: "1")])
        }
    }

    func testMessageReadListFallsBackToLegacyArray() throws {
        let legacy = try JSONDecoder().decode(
            MessageReadList.self,
            from: Data(#"[{"user_id":"u2","username":"bob","read_at":"2026-11-05T10:00:00Z"}]"#.utf8)
        )
        XCTAssertFalse(legacy.restricted)
        XCTAssertEqual(legacy.readers.map(\.userID), ["u2"])
        XCTAssertFalse(legacy.readers[0].readAtApproximate)
        let empty = try JSONDecoder().decode(MessageReadList.self, from: Data("[]".utf8))
        XCTAssertFalse(empty.restricted)
        XCTAssertTrue(empty.readers.isEmpty)
        // 带原因但缺 restricted 字段：保守按受限处理；受限时即便带了 readers 也不展示。
        let reasonOnly = try JSONDecoder().decode(
            MessageReadList.self,
            from: Data(#"{"readers":[{"user_id":"u2","username":"bob"}],"restricted_reason":"message_too_old"}"#.utf8)
        )
        XCTAssertTrue(reasonOnly.restricted)
        XCTAssertTrue(reasonOnly.readers.isEmpty)
    }
}

final class TranslationAPITests: XCTestCase {
    private func makeClient(_ responses: [(Int, String)]) -> (TranslationAPIClient, RecordingTransport) {
        let transport = RecordingTransport(responses)
        return (TranslationAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport)), transport)
    }

    func testTranslateRequestBodyAndResponse() async throws {
        let (client, transport) = makeClient([
            (200, #"{"text":"hola","source":"en","target":"es","provider":"openai","cached":true}"#),
        ])
        let response = try await client.translate(text: "hello", source: "auto", target: "es", token: "tok")
        let recordedRequests = await transport.recorded()
        let request = try XCTUnwrap(recordedRequests.first)
        XCTAssertEqual(request.httpMethod, "POST")
        XCTAssertEqual(request.url?.path, "/translate")
        let body = try JSONSerialization.jsonObject(with: try XCTUnwrap(request.httpBody)) as? [String: String]
        XCTAssertEqual(body, ["text": "hello", "source": "auto", "target": "es"])
        XCTAssertEqual(response.text, "hola")
        XCTAssertTrue(response.cached)
        XCTAssertEqual(response.source, "en")
    }

    func testStatusDecodesAvailability() async throws {
        let (client, transport) = makeClient([(200, #"{"available":true,"provider":"openai"}"#), (200, "{}")])
        let status = try await client.fetchStatus(token: "tok")
        XCTAssertTrue(status.available)
        let missing = try await client.fetchStatus(token: "tok")
        XCTAssertFalse(missing.available)
        let recordedRequests = await transport.recorded()
        let request = try XCTUnwrap(recordedRequests.first)
        XCTAssertEqual(request.httpMethod, "GET")
        XCTAssertEqual(request.url?.path, "/translate/status")
    }

    func testFailureClassificationMatchesServerCodes() {
        func classify(_ status: Int, _ message: String) -> TranslationFailureKind {
            TranslationFailure.classify(NetworkFailure.http(statusCode: status, message: message)).kind
        }
        XCTAssertEqual(classify(409, "translation.e2ee_disabled"), .e2eeDisabled)
        XCTAssertEqual(classify(409, "other"), .unknown)
        XCTAssertEqual(classify(429, "translation.rate_limited"), .rateLimited)
        XCTAssertEqual(classify(503, "translation.disabled"), .disabled)
        XCTAssertEqual(classify(503, "translation.upstream_busy"), .upstream)
        XCTAssertEqual(classify(503, "translation.quota_exceeded"), .upstream)
        XCTAssertEqual(classify(400, "校验失败"), .invalidRequest)
        XCTAssertEqual(classify(401, "x"), .signedOut)
        XCTAssertEqual(TranslationFailure.classify(NetworkFailure(kind: .offline, message: "x")).kind, .network)
        XCTAssertEqual(TranslationFailure.classify(NetworkFailure(kind: .timeout, message: "x")).kind, .timeout)
        XCTAssertEqual(TranslationFailure.classify(URLError(.timedOut)).kind, .timeout)
        XCTAssertEqual(TranslationFailure.classify(URLError(.notConnectedToInternet)).kind, .network)
        XCTAssertEqual(TranslationFailure.classify(CocoaError(.fileNoSuchFile)).kind, .unknown)
    }

    func testSelectableLanguagesExcludeChinese() {
        XCTAssertEqual(TranslationLanguage.selectable, [.en, .es])
        XCTAssertFalse(TranslationLanguage.selectable.contains(.zh))
    }

    func testTargetOptionsIncludeChineseOnlyWithTranslationZhEntitlement() {
        let entitled = AccountEntitlements(values: [AccountEntitlements.Key.translationZh: .bool(true)])
        let noFlag = AccountEntitlements(values: [AccountEntitlements.Key.translationZh: .bool(false)])
        XCTAssertEqual(TranslationLanguage.targetOptions(entitlements: entitled), [.zh, .en, .es])
        XCTAssertEqual(TranslationLanguage.targetOptions(entitlements: .none), [.en, .es])
        XCTAssertEqual(TranslationLanguage.targetOptions(entitlements: noFlag), [.en, .es])
        // 权益撤销（entitlements_update 带来新的空权益）后中文消失。
        XCTAssertEqual(TranslationLanguage.targetOptions(entitlements: .none), TranslationLanguage.selectable)
    }

    func testDefaultTargetFollowsUILanguageAndUsesChineseOnlyWhenEntitled() {
        XCTAssertEqual(TranslationText.defaultTarget(uiLanguageTag: "es-419", source: .en), .es)
        XCTAssertEqual(TranslationText.defaultTarget(uiLanguageTag: "es", source: .es), .en)
        XCTAssertEqual(TranslationText.defaultTarget(uiLanguageTag: "en", source: .zh), .en)
        XCTAssertEqual(TranslationText.defaultTarget(uiLanguageTag: "en", source: .en), .es)
        XCTAssertEqual(TranslationText.defaultTarget(uiLanguageTag: "zh-Hans", source: .es), .en)
        XCTAssertEqual(TranslationText.defaultTarget(uiLanguageTag: "ja", source: .zh), .en)
        // 中文界面 + i18n.translation_zh：默认译成中文；原文已是中文时回落英文。
        XCTAssertEqual(TranslationText.defaultTarget(uiLanguageTag: "zh-Hans", source: .es, translationZhAllowed: true), .zh)
        XCTAssertEqual(TranslationText.defaultTarget(uiLanguageTag: "zh-Hant", source: .en, translationZhAllowed: true), .zh)
        XCTAssertEqual(TranslationText.defaultTarget(uiLanguageTag: "zh-Hans", source: .zh, translationZhAllowed: true), .en)
        // 西语界面仍跟随西语，与中文权益无关。
        XCTAssertEqual(TranslationText.defaultTarget(uiLanguageTag: "es-MX", source: .en, translationZhAllowed: true), .es)
    }

    func testLanguageGuessAndTranslatableText() {
        XCTAssertEqual(TranslationText.guessLanguage("你好，世界"), .zh)
        XCTAssertEqual(TranslationText.guessLanguage("hola, ¿cómo estás?"), .es)
        XCTAssertEqual(TranslationText.guessLanguage("hello world"), .en)
        XCTAssertFalse(TranslationText.hasTranslatableText("😀 123 !!!"))
        XCTAssertFalse(TranslationText.hasTranslatableText("\u{2139}"))
        XCTAssertTrue(TranslationText.hasTranslatableText("ok 😀"))
        XCTAssertTrue(TranslationText.isOnlyProtectedSpans("@小王 https://example.com/a"))
        XCTAssertTrue(TranslationText.isOnlyProtectedSpans("a@b.com"))
        XCTAssertFalse(TranslationText.isOnlyProtectedSpans("@小王 看一下 https://example.com/a"))
        XCTAssertFalse(TranslationText.isOnlyProtectedSpans("plain text"))
    }
}
