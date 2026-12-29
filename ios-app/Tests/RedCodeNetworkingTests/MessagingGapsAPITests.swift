import XCTest
@testable import RedCodeNetworking

private final class GapsRecordingTransport: HTTPTransport, @unchecked Sendable {
    private let lock = NSLock()
    private var responses: [(Int, Data)]
    private var requests: [URLRequest] = []

    init(_ responses: [(Int, String)]) {
        self.responses = responses.map { ($0.0, Data($0.1.utf8)) }
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        let (status, data): (Int, Data) = lock.withLock {
            requests.append(request)
            return responses.isEmpty ? (200, Data("{}".utf8)) : responses.removeFirst()
        }
        return (data, HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: nil)!)
    }

    func recorded() -> [URLRequest] { lock.withLock { requests } }
}

/// 019 新接口与新字段（contracts/deletion-and-privacy.md、profile-qr-settings.md）与 014 权益。
final class MessagingGapsAPITests: XCTestCase {
    private func client(_ responses: [(Int, String)]) -> (MessagingGapsAPIClient, GapsRecordingTransport) {
        let transport = GapsRecordingTransport(responses)
        return (MessagingGapsAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport)), transport)
    }

    private func body(_ request: URLRequest) throws -> [String: Any] {
        try XCTUnwrap(JSONSerialization.jsonObject(with: XCTUnwrap(request.httpBody)) as? [String: Any])
    }

    // MARK: 删除 / 撤回 / 删除聊天

    func testHideMessagesPostsDedupedIDsAndDecodesResult() async throws {
        let (api, transport) = client([(200, #"{"room_id":"r1","hidden_ids":["m1","m2"],"skipped_ids":["x"]}"#)])
        let result = try await api.hideMessages(roomID: "r1", messageIDs: ["m1", "m2", "m1", "local-1", " "], token: "t")
        XCTAssertEqual(result, MessageHideResult(roomID: "r1", hiddenIDs: ["m1", "m2"], skippedIDs: ["x"]))
        let request = try XCTUnwrap(transport.recorded().first)
        XCTAssertEqual(request.httpMethod, "POST")
        XCTAssertEqual(request.url?.path, "/rooms/r1/messages/hide")
        XCTAssertEqual(try body(request)["message_ids"] as? [String], ["m1", "m2"])
    }

    func testHideMessagesRejectsEmptyAndOversizedBatches() async {
        let (api, _) = client([])
        do {
            _ = try await api.hideMessages(roomID: "r1", messageIDs: ["local-1"], token: "t")
            XCTFail("empty after filtering")
        } catch {}
        do {
            _ = try await api.hideMessages(roomID: "r1", messageIDs: (0...100).map { "m\($0)" }, token: "t")
            XCTFail("over 100")
        } catch {}
    }

    func testRecallBatchDecodesSkippedReasons() async throws {
        let json = #"{"room_id":"r1","recalled_ids":["m1"],"skipped":[{"id":"m2","reason":"forbidden"},{"id":"m3","reason":"owner_message"},{"id":"m4","reason":"x"}]}"#
        let (api, transport) = client([(200, json)])
        let result = try await api.recallMessages(roomID: "r1", messageIDs: ["m1", "m2", "m3", "m4"], token: "t")
        XCTAssertEqual(result.recalledIDs, ["m1"])
        XCTAssertEqual(result.skipped.map(\.reason), [.forbidden, .ownerMessage, .other("x")])
        XCTAssertEqual(transport.recorded().first?.url?.path, "/rooms/r1/messages/recall-batch")
    }

    func testDeleteChatEncodesOptions() async throws {
        let json = #"{"room_id":"r1","deleted_at":"2026-11-26T12:00:00.123456+00:00","for_both":true,"left_group":false,"deleted_count":3}"#
        let (api, transport) = client([(200, json)])
        let result = try await api.deleteChat(roomID: "r1", options: ChatDeleteOptions(forBoth: true), token: "t")
        XCTAssertTrue(result.forBoth)
        XCTAssertEqual(result.deletedCount, 3)
        XCTAssertNotNil(result.deletedAt)
        let request = try XCTUnwrap(transport.recorded().first)
        XCTAssertEqual(request.url?.path, "/chats/r1/delete")
        let sent = try body(request)
        XCTAssertEqual(sent["for_both"] as? Bool, true)
        XCTAssertEqual(sent["leave_group"] as? Bool, false)
    }

    func testArchivedChatsAndPeerEvents() async throws {
        let (api, transport) = client([
            (200, #"[{"room_id":"r1","name":"A","room_type":"private","peer_deleted":true},{"broken":1}]"#),
            (200, #"{"room_id":"r1","events":[{"type":"history_cleared","at":"2026-11-26T10:00:00Z"},{"type":"chat_deleted","at":"2026-11-26T11:00:00Z"},{"type":"friend_removed","at":null}],"removed_by_peer":true}"#),
        ])
        let archived = try await api.fetchArchivedChats(token: "t")
        XCTAssertEqual(archived.map(\.roomID), ["r1"])
        XCTAssertTrue(archived[0].peerDeleted)
        let events = try await api.fetchPeerEvents(roomID: "r1", token: "t")
        XCTAssertEqual(events.events.map(\.kind), [.historyCleared, .chatDeleted, .friendRemoved])
        XCTAssertTrue(events.removedByPeer)
        let paths = transport.recorded().map { $0.url?.path }
        XCTAssertEqual(paths, ["/chats/archived", "/rooms/r1/peer-events"])
    }

    // MARK: 静音 / 媒体 / 二维码 / 隐私 / 翻译 / 简介

    func testMuteDurationEncodesSecondsAndForeverOmitsField() throws {
        let timed = try XCTUnwrap(JSONSerialization.jsonObject(with: JSONEncoder().encode(
            ChatNotificationSettingsRequest(mode: .muted, muteDuration: .eightHours)
        )) as? [String: Any])
        XCTAssertEqual(timed["notification_settings"] as? Int, 2)
        XCTAssertEqual(timed["mute_duration_seconds"] as? Int, 28_800)
        let forever = try XCTUnwrap(JSONSerialization.jsonObject(with: JSONEncoder().encode(
            ChatNotificationSettingsRequest(mode: .muted, muteDuration: .forever)
        )) as? [String: Any])
        XCTAssertNil(forever["mute_duration_seconds"])
        let unmute = try XCTUnwrap(JSONSerialization.jsonObject(with: JSONEncoder().encode(
            ChatNotificationSettingsRequest(mode: .all, muteDuration: .oneHour)
        )) as? [String: Any])
        XCTAssertNil(unmute["mute_duration_seconds"], "非静音不带时长")
        XCTAssertEqual(ChatMuteDuration.allCases.map(\.seconds), [3_600, 28_800, 86_400, 604_800, nil])
    }

    func testRoomMediaQueryAndDecoding() async throws {
        let json = #"""
        {"kind":"link","available":true,"items":[
          {"message_id":"m1","sender_id":"u1","created_at":"2026-11-26T10:00:00Z","item_type":"link","position":0,"url":"https://a.example"},
          {"message_id":"m2","sender_id":"u1","item_type":"image","position":1,"attachment_key":"messages/a.png","attachment_mime":"image/png","attachment_size":10}
        ],"has_more":true,"next_cursor":"c2"}
        """#
        let (api, transport) = client([(200, json), (200, #"{"kind":"media","available":false,"unavailable_reason":"relay_only","items":[]}"#)])
        let page = try await api.fetchRoomMedia(roomID: "r1", kind: .link, before: "c1", limit: 500, token: "t")
        XCTAssertEqual(page.items.count, 2)
        XCTAssertEqual(page.items[0].url, "https://a.example")
        XCTAssertEqual(page.items[1].attachment?.key, "messages/a.png")
        XCTAssertNil(page.items[0].attachment)
        XCTAssertEqual(page.nextCursor, "c2")
        let unavailable = try await api.fetchRoomMedia(roomID: "r1", kind: .media, before: nil, limit: 50, token: "t")
        XCTAssertFalse(unavailable.available)
        XCTAssertEqual(unavailable.unavailableReason, .relayOnly)
        let url = try XCTUnwrap(transport.recorded().first?.url)
        let query = URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems ?? []
        XCTAssertEqual(url.path, "/rooms/r1/media")
        XCTAssertEqual(query.first { $0.name == "kind" }?.value, "link")
        XCTAssertEqual(query.first { $0.name == "before" }?.value, "c1")
        XCTAssertEqual(query.first { $0.name == "limit" }?.value, "100", "limit 上限 100")
    }

    func testQRTokenEndpointsAndCards() async throws {
        let token = #"{"token":"AbCdEfGhIjKlMnOpQrStUv","created_at":"2026-11-26T10:00:00Z","url":"https://www.imchatly.com/u/AbCdEfGhIjKlMnOpQrStUv","qr_content":"redcode-im://u/AbCdEfGhIjKlMnOpQrStUv"}"#
        let card = #"{"id":"u2","nickname":"Bob","username":"bob","signature":"  hola  ","is_friend":false}"#
        let (api, transport) = client([(200, token), (200, token), (200, card), (200, card)])
        let fetched = try await api.fetchQRToken(token: "t")
        XCTAssertEqual(fetched.qrContent, "redcode-im://u/AbCdEfGhIjKlMnOpQrStUv")
        _ = try await api.resetQRToken(token: "t")
        let byToken = try await api.fetchQRUserCard(source: .token("AbCdEfGhIjKlMnOpQrStUv"), token: "t")
        XCTAssertEqual(byToken.signature, "hola")
        _ = try await api.fetchQRUserCard(source: .legacyUserID("u2"), token: "t")
        let requests = transport.recorded()
        XCTAssertEqual(requests.map(\.httpMethod), ["GET", "POST", "GET", "GET"])
        XCTAssertEqual(requests.map { $0.url?.path }, [
            "/users/me/qr-token", "/users/me/qr-token/reset", "/users/qr/AbCdEfGhIjKlMnOpQrStUv/card", "/users/u2/card",
        ])
        XCTAssertEqual(requests[3].url?.query, "source=qr")
    }

    func testPrivacyExceptionsReadAndReplace() async throws {
        let (api, transport) = client([
            (200, #"{"rules":[{"rule":3,"always_allow":["a"],"never_allow":["b"]},{"rule":9}]}"#),
            (200, #"{"rule":3,"always_allow":["a","c"],"never_allow":[]}"#),
        ])
        let lists = try await api.fetchPrivacyExceptions(rule: nil, token: "t")
        XCTAssertEqual(lists, [PrivacyExceptionList(rule: .groupInvite, alwaysAllow: ["a"], neverAllow: ["b"])])
        let saved = try await api.replacePrivacyExceptions(PrivacyExceptionList(rule: .groupInvite, alwaysAllow: ["a", "c"]), token: "t")
        XCTAssertEqual(saved.alwaysAllow, ["a", "c"])
        let request = try XCTUnwrap(transport.recorded().last)
        XCTAssertEqual(request.httpMethod, "PUT")
        XCTAssertEqual(request.url?.path, "/users/me/privacy-exceptions/3")
        XCTAssertNil(try body(request)["rule"], "规则在路径里")
    }

    func testPrivacyExceptionListKeepsListsMutuallyExclusive() {
        let list = PrivacyExceptionList(rule: .groupInvite, alwaysAllow: ["a"], neverAllow: ["b"])
        XCTAssertEqual(list.setting("a", allow: false), PrivacyExceptionList(rule: .groupInvite, alwaysAllow: [], neverAllow: ["b", "a"]))
        XCTAssertEqual(list.setting("b", allow: nil), PrivacyExceptionList(rule: .groupInvite, alwaysAllow: ["a"], neverAllow: []))
    }

    func testTranslationPreferenceSendsExplicitNullForAutoDetect() async throws {
        let (api, transport) = client([(200, #"{"room_id":"r1","translate_mode":1,"translate_peer_lang":null}"#)])
        let saved = try await api.updateTranslationPreference(RoomTranslationPreference(roomID: "r1", mode: .on), token: "t")
        XCTAssertEqual(saved, RoomTranslationPreference(roomID: "r1", mode: .on, peerLang: nil))
        let request = try XCTUnwrap(transport.recorded().first)
        XCTAssertEqual(request.url?.path, "/rooms/r1/translation-preference")
        let text = String(data: try XCTUnwrap(request.httpBody), encoding: .utf8) ?? ""
        XCTAssertTrue(text.contains("\"peer_lang\":null"), text)
    }

    func testSignatureLimitAndPatch() async throws {
        let (api, transport) = client([(200, "{}"), (200, #"{"id":"u1","signature":" hi "}"#)])
        do {
            try await api.updateSignature(String(repeating: "字", count: 71), token: "t")
            XCTFail("超过 70 字")
        } catch {}
        try await api.updateSignature("  你好  ", token: "t")
        let fetched = try await api.fetchSignature(userID: "u1", token: "t")
        XCTAssertEqual(fetched, "hi")
        let requests = transport.recorded()
        XCTAssertEqual(requests.first?.httpMethod, "PATCH")
        XCTAssertEqual(try body(requests[0])["signature"] as? String, "你好")
    }

    // MARK: 模型新字段

    func testChatMessageDecodesDeletedReasonAndAccountDeleted() throws {
        let json = #"{"id":"m1","room_id":"r1","sender_id":"u2","sender_nickname":"Bob","content":"hola","is_deleted":true,"deleted_reason":4,"deleted_by":"u2","sender_account_deleted":true,"created_at":"2026-11-26T10:00:00Z"}"#
        let message = try JSONDecoder().decode(ChatMessage.self, from: Data(json.utf8))
        XCTAssertEqual(message.deletedReason, .deletedForBoth)
        XCTAssertEqual(message.meta.deletedBy, "u2")
        XCTAssertTrue(message.senderAccountDeleted)
        let notDeleted = try JSONDecoder().decode(ChatMessage.self, from: Data(#"{"id":"m2","room_id":"r1","sender_id":"u2","deleted_reason":"x","sender_account_deleted":"no"}"#.utf8))
        XCTAssertNil(notDeleted.deletedReason, "未删除消息忽略删除原因")
        XCTAssertFalse(notDeleted.senderAccountDeleted)
    }

    func testChatSummaryDecodesNewOptionalFields() throws {
        let json = #"{"room_id":"r1","room_type":"private","name":"Bob","peer_deleted":true,"muted_until":"2026-11-27T10:00:00Z","translate_mode":1,"translate_peer_lang":"es"}"#
        let chat = try JSONDecoder().decode(ChatSummary.self, from: Data(json.utf8))
        XCTAssertTrue(chat.peerDeleted)
        XCTAssertNotNil(chat.mutedUntil)
        XCTAssertEqual(chat.translateMode, 1)
        XCTAssertEqual(chat.translatePeerLang, "es")
        let copy = chat.updating(unreadCount: 3)
        XCTAssertTrue(copy.peerDeleted, "改写副本保留 019 字段")
        XCTAssertEqual(copy.translatePeerLang, "es")
        XCTAssertTrue(chat.isMuteExpired(now: Date(timeIntervalSince1970: 4_000_000_000)))
    }

    func testFriendAccountDeletedAndAddMembersResult() throws {
        let friend = try JSONDecoder().decode(FriendInfo.self, from: Data(#"{"id":"f","user":{"id":"u2","username":"deleted_u2","nickname":"Bob","account_deleted":true},"friend_remark":"Bobby"}"#.utf8))
        XCTAssertTrue(friend.user.isAccountDeleted)
        let result = try JSONDecoder().decode(AddMembersResult.self, from: Data(#"{"added_user_ids":["a"],"invited_user_ids":["b"],"rejected_user_ids":["c"],"readded_user_ids":["a"]}"#.utf8))
        XCTAssertEqual(result.invitedUserIDs, ["b"])
        XCTAssertEqual(result.rejectedUserIDs, ["c"])
        XCTAssertEqual(result.readdedUserIDs, ["a"])
        let legacy = try JSONDecoder().decode(AddMembersResult.self, from: Data(#"{"added_user_ids":["a"]}"#.utf8))
        XCTAssertEqual(legacy.readdedUserIDs, [])
    }

    func testUserSettingsNewFieldsAndPatchEncoding() throws {
        let json = #"{"group_invite_policy":1,"translate_receive_auto":false,"translate_keep_original":false,"translate_target_lang":"es","translate_skip_langs":["zh"]}"#
        let settings = try JSONDecoder().decode(UserSettings.self, from: Data(json.utf8))
        XCTAssertEqual(settings.groupInvitePolicy, .contacts)
        XCTAssertFalse(settings.translateReceiveAuto)
        XCTAssertEqual(settings.translateTargetLang, "es")
        XCTAssertEqual(settings.translateSkipLangs, ["zh"])
        let defaults = try JSONDecoder().decode(UserSettings.self, from: Data("{}".utf8))
        XCTAssertEqual(defaults.groupInvitePolicy, .everyone)
        XCTAssertTrue(defaults.translateReceiveAuto)
        XCTAssertNil(defaults.translateTargetLang)

        var patch = UserSettingsPatch()
        patch.translateTargetLang = .some(nil)
        patch.groupInvitePolicy = .nobody
        let text = String(data: try JSONEncoder().encode(patch), encoding: .utf8) ?? ""
        XCTAssertTrue(text.contains("\"translate_target_lang\":null"), text)
        XCTAssertTrue(text.contains("\"group_invite_policy\":2"), text)
        XCTAssertFalse(patch.isEmpty)
        XCTAssertEqual(UserSettings.defaults.applying(patch).groupInvitePolicy, .nobody)
    }

    // MARK: 权益

    func testEntitlementsDecodingAndAccessors() throws {
        let json = #"""
        {"version":"v1","entitlements":{"msg.send_translation":"forced","msg.send_translation.default_pair":{"source":"zh","target":"es"},
         "msg.receive_auto_translate_default":true,"i18n.translation_zh":true,"msg.view_recalled":true,"chat.peer_history_view":false,
         "contacts.request_conversion_stats":"yes"},
         "plans":[{"code":"zh_customer","name":"中文客户套餐","expires_at":null}],"next_change_at":"2026-12-01T00:00:00Z"}
        """#
        let value = try JSONDecoder().decode(AccountEntitlements.self, from: Data(json.utf8))
        XCTAssertTrue(value.viewRecalled)
        XCTAssertFalse(value.peerHistoryView)
        XCTAssertFalse(value.requestConversionStats, "只认 JSON 布尔")
        XCTAssertEqual(value.sendTranslation, .forced)
        XCTAssertEqual(value.sendTranslationDefaultPair?.target, "es")
        XCTAssertTrue(value.showsAutoTranslationSettings)
        XCTAssertNotNil(value.nextChangeAt)
        let roundTrip = try JSONDecoder().decode(AccountEntitlements.self, from: JSONEncoder().encode(value))
        XCTAssertEqual(roundTrip, value)
        XCTAssertFalse(AccountEntitlements.none.viewRecalled)
        XCTAssertFalse(AccountEntitlements.none.showsAutoTranslationSettings)
    }

    func testEntitlementsEndpointAndEvent() async throws {
        let transport = GapsRecordingTransport([(200, #"{"version":"v","entitlements":{"msg.view_recalled":true}}"#)])
        let api = EntitlementsAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))
        let fetched = try await api.fetchEntitlements(token: "t")
        XCTAssertTrue(fetched.viewRecalled)
        XCTAssertEqual(transport.recorded().first?.url?.path, "/users/me/entitlements")

        let event = WebSocketServerEvent(type: "entitlements_update", fields: [
            "reason": .string("revoked"), "plan_code": .string("zh_customer"),
            "data": .object(["version": .string("v2"), "entitlements": .object(["msg.view_recalled": .bool(false)]), "plans": .array([])]),
        ])
        let update = try XCTUnwrap(EntitlementsUpdateEvent(event: event))
        XCTAssertEqual(update.reason, "revoked")
        XCTAssertFalse(update.entitlements.viewRecalled)
        XCTAssertNil(EntitlementsUpdateEvent(event: WebSocketServerEvent(type: "entitlements_update")))
    }

    // MARK: 反馈与举报

    func testFeedbackSubmissionEncodingAndValidation() throws {
        let submission = try FeedbackSubmission(
            content: "  卡顿  ", contact: " ", category: .performance,
            attachmentKeys: ["k1", "k1", "k2"], diagnosticLogKey: "log",
            clientInfo: FeedbackClientInfo(appVersion: "4.2.0", build: "420", platform: "ios", os: "iOS 26", model: "iPhone", network: "wifi")
        )
        let object = try XCTUnwrap(JSONSerialization.jsonObject(with: JSONEncoder().encode(submission)) as? [String: Any])
        XCTAssertEqual(object["content"] as? String, "卡顿")
        XCTAssertNil(object["contact"])
        XCTAssertEqual(object["category"] as? String, "performance")
        XCTAssertEqual(object["attachment_keys"] as? [String], ["k1", "k2"])
        XCTAssertEqual(object["diagnostic_log_key"] as? String, "log")
        let info = try XCTUnwrap(object["client_info"] as? [String: Any])
        XCTAssertEqual(Set(info.keys), ["app_version", "build", "platform", "os", "model", "network"])
        XCTAssertThrowsError(try FeedbackSubmission(content: " "))
        XCTAssertThrowsError(try FeedbackSubmission(content: "x", attachmentKeys: ["1", "2", "3", "4", "5"]))
        XCTAssertThrowsError(try FeedbackSubmission(content: String(repeating: "a", count: 2_001)))
        XCTAssertEqual(FeedbackClientInfo(model: String(repeating: "m", count: 300)).model?.count, 128)
    }

    func testFeedbackAttachmentUploadSignsWithSha256AndCommits() async throws {
        let api = GapsRecordingTransport([
            (200, #"{"success":true,"key":"feedbacks/u/1/shot.png","signature":{"url":"https://cos.example/put","method":"PUT","headers":{"Content-Type":"image/png"}}}"#),
            (200, #"{"success":true}"#),
            (200, #"{"success":true,"message":"ok","feedback_id":"f1"}"#),
        ])
        let direct = GapsRecordingTransport([(200, "")])
        let client = FeedbackAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: api), directTransport: direct)
        let key = try await client.uploadFeedbackAttachment(
            FeedbackAttachmentPayload(purpose: .screenshot, contentType: "image/png", data: Data("abc".utf8)), token: "t"
        )
        XCTAssertEqual(key, "feedbacks/u/1/shot.png")
        let result = try await client.submitFeedback(try FeedbackSubmission(content: "x", attachmentKeys: [key]), token: "t")
        XCTAssertEqual(result.feedbackID, "f1")
        let requests = api.recorded()
        XCTAssertEqual(requests.map { $0.url?.path }, ["/feedbacks/attachments/signature", "/feedbacks/attachments/commit", "/feedbacks"])
        let sign = try body(requests[0])
        XCTAssertEqual(sign["purpose"] as? String, "screenshot")
        XCTAssertEqual(sign["hash_alg"] as? Int, 2)
        XCTAssertEqual(sign["hash_value"] as? String, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
        XCTAssertEqual(direct.recorded().first?.httpMethod, "PUT")
    }

    func testReportContextEncodingIncludesFlagAndClientMessages() async throws {
        let transport = GapsRecordingTransport([(200, #"{"success":true,"message":"ok","report_id":"r"}"#)])
        let client = ReportAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))
        let context = ReportContextOptions(
            includeRecentMessages: true,
            roomID: "room",
            contextMessages: (0..<25).map {
                ReportContextMessage(messageID: "m\($0)", senderID: "u", senderName: "U", messageType: "text", text: "t", createdAt: Date(timeIntervalSince1970: 0))
            }
        )
        _ = try await client.createReport(targetType: .user, targetID: "u2", content: "spam", attachmentKeys: [], context: context, token: "t")
        let sent = try body(XCTUnwrap(transport.recorded().first))
        XCTAssertEqual(sent["include_recent_messages"] as? Bool, true)
        XCTAssertEqual(sent["room_id"] as? String, "room")
        XCTAssertEqual((sent["context_messages"] as? [Any])?.count, 20, "最多 20 条")
        XCTAssertTrue(context.screenshotsOptional(targetType: .user))
        XCTAssertFalse(ReportContextOptions(includeRecentMessages: false).screenshotsOptional(targetType: .room))
    }

    // MARK: 实时事件

    func testRealtimeEventParsing() throws {
        let hidden = WebSocketServerEvent(type: "messages_hidden", fields: ["room_id": .string("r1"), "message_ids": .array([.string("m1")])])
        XCTAssertEqual(MessagingGapsEvent(event: hidden), .messagesHidden(roomID: "r1", messageIDs: ["m1"]))
        let deleted = WebSocketServerEvent(type: "chat_deleted", fields: [
            "room_id": .string("r1"), "deleted_at": .string("2026-11-26T12:00:00+00:00"), "for_both": .bool(true), "left_group": .bool(false),
        ])
        guard case .chatDeleted(let roomID, let at, let forBoth, let left)? = MessagingGapsEvent(event: deleted) else {
            return XCTFail("chat_deleted")
        }
        XCTAssertEqual(roomID, "r1")
        XCTAssertNotNil(at)
        XCTAssertTrue(forBoth)
        XCTAssertFalse(left)

        let cleared = try XCTUnwrap(RoomHistoryClearedInfo(event: WebSocketServerEvent(type: "room_history_cleared", fields: [
            "room_id": .string("r1"), "cleared_by": .string("u2"), "cleared_at": .string("2026-11-26T12:00:00+00:00"),
            "deleted_reason": .number(4), "for_both": .bool(true), "retained": .bool(true),
        ])))
        XCTAssertEqual(cleared.deletedReason, .deletedForBoth)
        XCTAssertTrue(cleared.retained && cleared.forBoth)
        let legacy = try XCTUnwrap(RoomHistoryClearedInfo(event: WebSocketServerEvent(type: "room_history_cleared", fields: [
            "room_id": .string("r1"), "cleared_at": .string("2026-11-26T12:00:00+00:00"),
        ])))
        XCTAssertNil(legacy.deletedReason)
        XCTAssertFalse(legacy.retained)

        let recall = try XCTUnwrap(MessageRecallInfo(event: WebSocketServerEvent(type: "message_update", fields: [
            "room_id": .string("r1"), "message_id": .string("m1"), "is_deleted": .bool(true), "update_type": .string("deleted"),
            "recalled_by_admin": .bool(false), "deleted_reason": .number(1), "deleted_by": .string("u2"),
        ])))
        XCTAssertEqual(recall.deletedReason, .recalled)
        XCTAssertFalse(recall.isAdminRecall)
        let oldAdmin = try XCTUnwrap(MessageRecallInfo(event: WebSocketServerEvent(type: "message_update", fields: [
            "room_id": .string("r1"), "message_id": .string("m1"), "is_deleted": .bool(true), "recalled_by_admin": .bool(true), "recalled_by": .string("adm"),
        ])))
        XCTAssertTrue(oldAdmin.isAdminRecall)
        XCTAssertEqual(oldAdmin.deletedReason, .recalledByAdmin)
        XCTAssertEqual(oldAdmin.deletedBy, "adm")
        XCTAssertNil(MessageRecallInfo(event: WebSocketServerEvent(type: "message_update", fields: [
            "room_id": .string("r1"), "message_id": .string("m1"), "update_type": .string("edited"),
        ])))

        let qr = try XCTUnwrap(UserQRToken(event: WebSocketServerEvent(type: "user_qr_token_update", fields: [
            "token": .string("AbCdEfGhIjKlMnOpQrStUv"), "created_at": .string("2026-11-26T12:00:00+00:00"),
            "url": .string("https://www.imchatly.com/u/AbCdEfGhIjKlMnOpQrStUv"), "qr_content": .string("redcode-im://u/AbCdEfGhIjKlMnOpQrStUv"),
        ])))
        XCTAssertEqual(qr.token, "AbCdEfGhIjKlMnOpQrStUv")
    }

    func testNetworkFailureCodes() {
        XCTAssertTrue(NetworkFailure(kind: .forbidden, message: "", statusCode: 403, serverCode: 40306).isPeerAccountDeleted)
        XCTAssertTrue(NetworkFailure(kind: .notFound, message: "", statusCode: 404, serverCode: 40411).isQRCodeInvalid)
        XCTAssertTrue(NetworkFailure(kind: .server, message: "", statusCode: 409, serverCode: 40902).isMessageRuntimeConflict)
    }
}
