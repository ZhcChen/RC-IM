import XCTest
@testable import RedCodeNetworking

private actor V4RecordingTransport: HTTPTransport {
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

/// 011 FR-021 / FR-028：会话分组、标为未读、全部已读的接口与解码（契约 specs/011-client-v4/contracts/api-v4.md）。
final class ChatV4APITests: XCTestCase {
    private func makeClient(_ responses: [(Int, String)]) -> (ChatV4APIClient, V4RecordingTransport) {
        let transport = V4RecordingTransport(responses)
        let client = ChatV4APIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))
        return (client, transport)
    }

    // MARK: 路由

    func testEndpointsMatchServerRoutes() {
        XCTAssertEqual(ChatV4Endpoint.chatFolders().method, .get)
        XCTAssertEqual(ChatV4Endpoint.chatFolders().path, "/chat-folders")
        XCTAssertTrue(ChatV4Endpoint.chatFolders().queryItems.isEmpty)
        XCTAssertTrue(ChatV4Endpoint.chatFolders(since: "").queryItems.isEmpty, "空游标按全量拉取")
        XCTAssertEqual(
            ChatV4Endpoint.chatFolders(since: "2026-11-20T08:00:00.123456Z").queryItems,
            [URLQueryItem(name: "since", value: "2026-11-20T08:00:00.123456Z")]
        )
        XCTAssertEqual(ChatV4Endpoint.markedUnread(roomID: "r", marked: true).method, .put)
        XCTAssertEqual(ChatV4Endpoint.markedUnread(roomID: "r", marked: false).method, .delete)
        XCTAssertEqual(ChatV4Endpoint.markedUnread(roomID: "r", marked: true).path, "/rooms/r/marked-unread")
        XCTAssertEqual(ChatV4Endpoint.readAll.method, .post)
        XCTAssertEqual(ChatV4Endpoint.readAll.path, "/rooms/read-all")
    }

    // MARK: 会话分组解码

    func testDecodesFoldersPage() throws {
        let json = #"""
        {
          "folders": [
            {
              "id": "f1", "name": "Trabajo", "emoji": "💼",
              "include_types": 3, "include_room_ids": ["r1", "r2"],
              "exclude_flags": 1, "exclude_room_ids": ["r9"],
              "position": 2,
              "created_at": "2026-11-20T08:00:00.000000Z",
              "updated_at": "2026-11-20T09:30:00.123456Z",
              "deleted_at": null
            },
            {
              "id": "f2", "name": "Borrada", "emoji": null,
              "include_types": 0, "include_room_ids": [], "exclude_flags": 0, "exclude_room_ids": [],
              "position": 0,
              "created_at": "2026-11-19T08:00:00Z",
              "updated_at": "2026-11-20T10:00:00Z",
              "deleted_at": "2026-11-20T10:00:00Z"
            }
          ],
          "server_time": "2026-11-20T10:00:01.000001Z",
          "max_folders": 20
        }
        """#
        let page = try JSONDecoder().decode(ChatFoldersPage.self, from: Data(json.utf8))
        XCTAssertEqual(page.folders.count, 2)
        XCTAssertEqual(page.serverTime, "2026-11-20T10:00:01.000001Z", "游标原样保留，下次增量请求直接回传")
        XCTAssertEqual(page.maxFolders, 20)

        let work = page.folders[0]
        XCTAssertEqual(work.id, "f1")
        XCTAssertEqual(work.name, "Trabajo")
        XCTAssertEqual(work.emoji, "💼")
        XCTAssertEqual(work.includeTypes, [.privateChats, .groups])
        XCTAssertEqual(work.includeRoomIDs, ["r1", "r2"])
        XCTAssertEqual(work.excludeFlags, [.muted])
        XCTAssertEqual(work.excludeRoomIDs, ["r9"])
        XCTAssertEqual(work.position, 2)
        XCTAssertNotNil(work.createdAt)
        XCTAssertNotNil(work.updatedAt, "微秒精度的时间能解析")
        XCTAssertFalse(work.isDeleted)

        let deleted = page.folders[1]
        XCTAssertNil(deleted.emoji)
        XCTAssertTrue(deleted.isDeleted)
    }

    func testFolderDecodingToleratesMissingAndUnknownFieldsAndSkipsBrokenItems() throws {
        let json = #"""
        {
          "folders": [
            {"id": "ok", "name": "Mínima"},
            {"name": "sin id"},
            {"id": "f3", "name": "Futuro", "include_types": 64, "exclude_flags": "4", "emoji": "",
             "include_room_ids": ["r1", 7, null], "nuevo_campo": {"a": 1}},
            "no es un objeto"
          ]
        }
        """#
        let page = try JSONDecoder().decode(ChatFoldersPage.self, from: Data(json.utf8))
        XCTAssertEqual(page.folders.map(\.id), ["ok", "f3"], "缺必填字段或类型不对的分组单条跳过")
        XCTAssertNil(page.serverTime)
        XCTAssertNil(page.maxFolders)

        let minimal = page.folders[0]
        XCTAssertEqual(minimal.includeTypes, [])
        XCTAssertEqual(minimal.excludeFlags, [])
        XCTAssertEqual(minimal.includeRoomIDs, [])
        XCTAssertEqual(minimal.position, 0)
        XCTAssertNil(minimal.updatedAt)

        let future = page.folders[1]
        XCTAssertEqual(future.includeTypes.rawValue, 64, "不认识的位保留原值，不影响已知位的判断")
        XCTAssertFalse(future.includeTypes.contains(.groups))
        XCTAssertEqual(future.excludeFlags, [.archived], "数字字符串也接受")
        XCTAssertNil(future.emoji, "空串视为没有图标")
        XCTAssertEqual(future.includeRoomIDs, ["r1"], "数组里的坏元素跳过")
    }

    func testEmptyObjectDecodesAsEmptyPage() throws {
        let page = try JSONDecoder().decode(ChatFoldersPage.self, from: Data("{}".utf8))
        XCTAssertTrue(page.folders.isEmpty)
    }

    // MARK: 请求

    func testFetchChatFoldersSendsSinceAndBearerToken() async throws {
        let (client, transport) = makeClient([
            (200, #"{"folders":[{"id":"f1","name":"A"}],"server_time":"2026-11-20T10:00:00Z","max_folders":20}"#)
        ])
        let page = try await client.fetchChatFolders(since: "2026-11-20T08:00:00+00:00", token: "tok")
        XCTAssertEqual(page.folders.map(\.id), ["f1"])
        let recorded = await transport.recorded()
        let request = try XCTUnwrap(recorded.first)
        XCTAssertEqual(request.httpMethod, "GET")
        XCTAssertEqual(request.url?.path, "/chat-folders")
        // 游标原样回传（服务端对查询串里未编码的 “+” 做了兼容，见契约）。
        let query = try XCTUnwrap(request.url?.query)
        XCTAssertTrue(query.contains("since=2026-11-20T08:00:00"), query)
        XCTAssertEqual(request.value(forHTTPHeaderField: "Authorization"), "Bearer tok")
    }

    func testFetchChatFoldersOnV3ServerSurfacesMissingEndpoint() async {
        let (client, _) = makeClient([(404, #"{"message":"Not Found"}"#)])
        do {
            _ = try await client.fetchChatFolders(since: nil, token: "tok")
            XCTFail("v3 服务端没有该接口，应抛错")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .notFound)
            XCTAssertTrue(failure.isMissingEndpoint)
        } catch {
            XCTFail("错误类型不对：\(error)")
        }
    }

    func testMissingEndpointCoversNotFoundAndMethodNotAllowedOnly() {
        XCTAssertTrue(NetworkFailure.http(statusCode: 404, message: "x").isMissingEndpoint)
        // v3 的 `/rooms/{room_id}` 没有 POST：`POST /rooms/read-all` 得到 405。
        XCTAssertTrue(NetworkFailure.http(statusCode: 405, message: "x").isMissingEndpoint)
        XCTAssertFalse(NetworkFailure.http(statusCode: 403, message: "x").isMissingEndpoint)
        XCTAssertFalse(NetworkFailure.http(statusCode: 500, message: "x").isMissingEndpoint)
        XCTAssertFalse(NetworkFailure(kind: .offline, message: "x").isMissingEndpoint)
    }

    func testSetMarkedUnreadUsesPutAndDelete() async throws {
        let (client, transport) = makeClient([
            (200, #"{"room_id":"r1","marked_unread":true,"marked_unread_at":"2026-11-20T10:00:00Z"}"#),
            (200, #"{"room_id":"r1","marked_unread":false,"marked_unread_at":null}"#),
        ])
        try await client.setMarkedUnread(roomID: "r1", marked: true, token: "tok")
        try await client.setMarkedUnread(roomID: "r1", marked: false, token: "tok")
        let recorded = await transport.recorded()
        XCTAssertEqual(recorded.map(\.httpMethod), ["PUT", "DELETE"])
        XCTAssertEqual(recorded.map { $0.url?.path }, ["/rooms/r1/marked-unread", "/rooms/r1/marked-unread"])
        XCTAssertNil(recorded[0].httpBody, "标记接口没有请求体")
        XCTAssertEqual(recorded[0].value(forHTTPHeaderField: "Authorization"), "Bearer tok")
    }

    func testMarkAllRoomsReadDecodesCounts() async throws {
        let (client, transport) = makeClient([(200, #"{"success":true,"rooms_read":4,"marked_unread_cleared":2}"#)])
        let result = try await client.markAllRoomsRead(token: "tok")
        XCTAssertEqual(result, ReadAllRoomsResult(roomsRead: 4, markedUnreadCleared: 2))
        let recorded = await transport.recorded()
        XCTAssertEqual(recorded.first?.httpMethod, "POST")
        XCTAssertEqual(recorded.first?.url?.path, "/rooms/read-all")
    }

    func testReadAllResultToleratesMissingFields() throws {
        let result = try JSONDecoder().decode(ReadAllRoomsResult.self, from: Data(#"{"success":true}"#.utf8))
        XCTAssertEqual(result, ReadAllRoomsResult())
    }

    // MARK: 会话列表 `marked_unread`

    func testChatSummaryDecodesMarkedUnreadAndDefaultsToFalseOnV3Server() throws {
        let decoder = JSONDecoder()
        let v4 = try decoder.decode(
            ChatSummary.self,
            from: Data(#"{"room_id":"r1","name":"G","room_type":"group","unread_count":0,"marked_unread":true}"#.utf8)
        )
        XCTAssertTrue(v4.markedUnread)
        XCTAssertTrue(v4.isUnreadForList, "没有未读消息但被手动标记，也按未读处理")

        let v3 = try decoder.decode(
            ChatSummary.self,
            from: Data(#"{"room_id":"r1","name":"G","room_type":"group","unread_count":0}"#.utf8)
        )
        XCTAssertFalse(v3.markedUnread, "v3 服务端没有该字段")
        XCTAssertFalse(v3.isUnreadForList)

        let odd = try decoder.decode(
            ChatSummary.self,
            from: Data(#"{"room_id":"r1","name":"G","room_type":"group","unread_count":2,"marked_unread":"yes"}"#.utf8)
        )
        XCTAssertFalse(odd.markedUnread, "字段类型不对时按未标记处理，不让整条会话解析失败")
        XCTAssertTrue(odd.isUnreadForList)
    }

    func testUpdatingKeepsUntouchedFieldsAndCanClearOptionals() {
        let chat = ChatSummary(
            roomID: "r1",
            displayName: "Ana",
            roomType: .privateChat,
            avatarObjectKey: "k",
            unreadCount: 3,
            lastReadMessageID: "m0",
            notificationSettings: 2,
            isMuted: true,
            isPinned: true,
            lastMessageID: "m9",
            lastMessagePreview: "hola",
            lastMessageAt: Date(timeIntervalSince1970: 9),
            friendUserID: "u2",
            markedUnread: true
        )
        let read = chat.updating(unreadCount: 0, markedUnread: false)
        XCTAssertEqual(read.unreadCount, 0)
        XCTAssertFalse(read.markedUnread)
        XCTAssertEqual(read.displayName, "Ana")
        XCTAssertEqual(read.avatarObjectKey, "k")
        XCTAssertEqual(read.lastReadMessageID, "m0")
        XCTAssertTrue(read.isMuted)
        XCTAssertTrue(read.isPinned)
        XCTAssertEqual(read.lastMessageID, "m9")
        XCTAssertEqual(read.friendUserID, "u2")

        let cleared = chat.updating(lastMessageID: .some(nil), lastMessagePreview: "")
        XCTAssertNil(cleared.lastMessageID)
        XCTAssertEqual(cleared.lastMessagePreview, "")
        XCTAssertTrue(cleared.markedUnread, "没传的字段保持原值")
    }

    // MARK: 消息原始 JSON 里的转发来源、发送者名、贴纸标识

    func testForwardSourceAndSenderNamesComeFromRawPayload() throws {
        let json = #"""
        {
          "id": "m1", "room_id": "r1", "sender_id": "u2",
          "sender_username": "5215512340000", "sender_nickname": "Ana",
          "content": "hola", "message_type": "text", "created_at": "2026-11-20T10:00:00Z",
          "forward_message": {
            "message_id": "m0", "room_id": "r0", "sender_id": "u3",
            "sender_username": "5215599990000", "sender_nickname": null
          }
        }
        """#
        let message = try JSONDecoder().decode(ChatMessage.self, from: Data(json.utf8))
        let source = try XCTUnwrap(message.forwardSource)
        XCTAssertEqual(source.messageID, "m0")
        XCTAssertEqual(source.roomID, "r0")
        XCTAssertEqual(source.senderID, "u3")
        XCTAssertNil(source.senderNickname)
        XCTAssertEqual(source.senderUsername, "5215599990000")
        XCTAssertEqual(message.rawSenderNames?.nickname, "Ana")
        XCTAssertEqual(message.rawSenderNames?.username, "5215512340000")
        XCTAssertFalse(message.isSticker)
    }

    func testPlainAndLocallyBuiltMessagesHaveNoForwardSource() throws {
        let decoded = try JSONDecoder().decode(
            ChatMessage.self,
            from: Data(#"{"id":"m1","room_id":"r1","sender_id":"u2","content":"hola","forward_message":null}"#.utf8)
        )
        XCTAssertNil(decoded.forwardSource)
        let local = ChatMessage(id: "local-1", roomID: "r1", senderID: "u1", senderName: "Yo", content: "x", timestamp: Date())
        XCTAssertNil(local.forwardSource)
        XCTAssertNil(local.rawSenderNames, "本地构造的消息没有原始 JSON")
    }

    func testStickerFlagReadsPartExtra() throws {
        let json = #"""
        {
          "id": "m1", "room_id": "r1", "sender_id": "u2", "content": "[Sticker]", "message_type": "image",
          "parts": [{"position": 0, "part_type": "image",
                     "attachment": {"key": "messages/r1/a.png", "mime": "image/png"},
                     "extra": {"sticker": {"pack_id": "p1", "item_id": "i1"}}}]
        }
        """#
        let message = try JSONDecoder().decode(ChatMessage.self, from: Data(json.utf8))
        XCTAssertTrue(message.isSticker)
        XCTAssertEqual(message.attachments.count, 1, "贴纸仍是一张图片附件，旧逻辑照常能显示")
    }

    // MARK: WebSocket protobuf：chat_folders_update（29）/ room_marked_unread_update（30）

    func testProtobufChatFoldersUpdateDecodesToJSONShape() throws {
        let folder: [UInt8] =
            proto(string: "f1", field: 1) + proto(string: "Trabajo", field: 2) + proto(string: "💼", field: 3)
            + proto(varint: 3, field: 4) + proto(string: "r1", field: 5) + proto(string: "r2", field: 5)
            + proto(varint: 1, field: 6) + proto(varint: 2, field: 8)
            + proto(string: "2026-11-20T08:00:00+00:00", field: 9) + proto(string: "2026-11-20T09:00:00+00:00", field: 10)
        let payload = proto(message: folder, field: 1)
        let event = proto(message: payload, field: 29)

        let object = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: Data(event)))
        XCTAssertEqual(object["type"] as? String, "chat_folders_update")
        let folders = try XCTUnwrap(object["folders"] as? [[String: Any]])
        XCTAssertEqual(folders.count, 1)
        XCTAssertEqual(folders[0]["id"] as? String, "f1")
        XCTAssertEqual(folders[0]["emoji"] as? String, "💼")
        XCTAssertEqual(folders[0]["include_types"] as? Int, 3)
        XCTAssertEqual(folders[0]["include_room_ids"] as? [String], ["r1", "r2"])
        XCTAssertEqual(folders[0]["exclude_room_ids"] as? [String], [], "repeated 字段缺失时为空数组")
        XCTAssertTrue(folders[0]["deleted_at"] is NSNull, "deleted_at 为空串表示未删除")

        // 还原出的 JSON 能直接按接口模型解码。
        let data = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonData(fromServerEvent: Data(event)))
        let decoded = try JSONDecoder().decode(ChatFoldersPage.self, from: data)
        XCTAssertEqual(decoded.folders.first?.name, "Trabajo")
        XCTAssertEqual(decoded.folders.first?.includeTypes, [.privateChats, .groups])
        XCTAssertEqual(decoded.folders.first?.isDeleted, false)
    }

    func testProtobufMessageReadDecodesWatermarkFieldsAndToleratesLegacyFrames() throws {
        let base = proto(string: "r1", field: 1) + proto(string: "m1", field: 2)
            + proto(string: "u2", field: 3) + proto(string: "2026-11-24T08:00:00Z", field: 4)
        let legacy = try XCTUnwrap(
            try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: Data(proto(message: base, field: 5)))
        )
        XCTAssertEqual(legacy["type"] as? String, "message_read")
        XCTAssertEqual(legacy["message_id"] as? String, "m1")
        XCTAssertTrue(legacy["read_until_at"] is NSNull)
        XCTAssertTrue(legacy["unread_count"] is NSNull)

        let watermark = base + proto(string: "2026-11-24T07:59:00.123Z", field: 5) + proto(varint: 3, field: 6)
        let object = try XCTUnwrap(
            try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: Data(proto(message: watermark, field: 5)))
        )
        XCTAssertEqual(object["read_until_at"] as? String, "2026-11-24T07:59:00.123Z")
        XCTAssertEqual((object["unread_count"] as? NSNumber)?.intValue, 3)
    }

    func testProtobufRoomMarkedUnreadUpdateDecodesToJSONShape() throws {
        let marked = proto(string: "r1", field: 1) + proto(string: "r2", field: 1)
            + proto(varint: 1, field: 2) + proto(string: "2026-11-20T10:00:00+00:00", field: 3)
        let object = try XCTUnwrap(
            try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: Data(proto(message: marked, field: 30)))
        )
        XCTAssertEqual(object["type"] as? String, "room_marked_unread_update")
        XCTAssertEqual(object["room_ids"] as? [String], ["r1", "r2"])
        XCTAssertEqual(object["marked_unread"] as? Bool, true)
        XCTAssertEqual(object["marked_unread_at"] as? String, "2026-11-20T10:00:00+00:00")
        XCTAssertEqual(object["read_all"] as? Bool, false)

        // 全部已读：proto3 默认值不上线，只带 read_all。
        let readAll = try XCTUnwrap(
            try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: Data(proto(message: proto(varint: 1, field: 4), field: 30)))
        )
        XCTAssertEqual(readAll["room_ids"] as? [String], [])
        XCTAssertEqual(readAll["marked_unread"] as? Bool, false)
        XCTAssertTrue(readAll["marked_unread_at"] is NSNull)
        XCTAssertEqual(readAll["read_all"] as? Bool, true)
    }

    // MARK: WebSocket protobuf：user_settings_update（28）

    func testProtobufUserSettingsUpdateDecodesWithProto3Defaults() throws {
        // proto3 不上线 false / 0：只带 last_seen_visibility=2、notify_private=true、updated_at、room_notifications_reset。
        let payload = proto(varint: 2, field: 1) + proto(varint: 1, field: 6)
            + proto(string: "2026-11-20T10:00:00.123456+00:00", field: 10) + proto(varint: 1, field: 11)
        let event = proto(message: payload, field: 28)
        let object = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: Data(event)))
        XCTAssertEqual(object["type"] as? String, "user_settings_update")
        XCTAssertEqual(object["last_seen_visibility"] as? Int, 2)
        XCTAssertEqual(object["phone_visibility"] as? Int, 0)
        XCTAssertEqual(object["read_receipts_enabled"] as? Bool, false)
        XCTAssertEqual(object["notify_private"] as? Bool, true)
        XCTAssertEqual(object["room_notifications_reset"] as? Bool, true)

        let data = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonData(fromServerEvent: Data(event)))
        let settings = try JSONDecoder().decode(UserSettings.self, from: data)
        XCTAssertEqual(settings.lastSeenVisibility, .nobody)
        XCTAssertEqual(settings.phoneVisibility, .everyone)
        XCTAssertFalse(settings.discoverableByPhone)
        XCTAssertFalse(settings.readReceiptsEnabled)
        XCTAssertTrue(settings.notifyPrivate)
        XCTAssertFalse(settings.linkPreviewEnabled)
        XCTAssertNotNil(settings.updatedAt)

        // 从未保存过：updated_at 为空串还原为 null。
        let empty = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: Data(proto(message: [], field: 28))))
        XCTAssertTrue(empty["updated_at"] is NSNull)
    }
}

// MARK: - 手写 protobuf 编码（只用于构造测试帧）

private func protoVarint(_ value: UInt64) -> [UInt8] {
    var value = value
    var bytes: [UInt8] = []
    repeat {
        var byte = UInt8(value & 0x7F)
        value >>= 7
        if value != 0 { byte |= 0x80 }
        bytes.append(byte)
    } while value != 0
    return bytes
}

private func proto(varint value: UInt64, field: Int) -> [UInt8] {
    protoVarint(UInt64(field << 3)) + protoVarint(value)
}

private func proto(message bytes: [UInt8], field: Int) -> [UInt8] {
    protoVarint(UInt64(field << 3 | 2)) + protoVarint(UInt64(bytes.count)) + bytes
}

private func proto(string: String, field: Int) -> [UInt8] {
    proto(message: Array(string.utf8), field: field)
}
