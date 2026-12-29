import XCTest
@testable import RedCodeNetworking

private actor ConversationRecordingTransport: HTTPTransport {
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

final class ChatConversationAPITests: XCTestCase {
    private func makeClient(_ responses: [(Int, String)]) -> (ChatConversationAPIClient, ConversationRecordingTransport) {
        let transport = ConversationRecordingTransport(responses)
        let client = ChatConversationAPIClient(
            apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport)
        )
        return (client, transport)
    }

    func testEndpointsMatchServerRoutes() {
        XCTAssertEqual(ChatConversationEndpoint.restoreChat(roomID: "r").method, .post)
        XCTAssertEqual(ChatConversationEndpoint.restoreChat(roomID: "r").path, "/chats/r/restore")
        XCTAssertEqual(ChatConversationEndpoint.clearMessages(roomID: "r").method, .delete)
        XCTAssertEqual(ChatConversationEndpoint.clearMessages(roomID: "r").path, "/rooms/r/messages")
        // 归档沿用既有的 DELETE /chats/{id}，置顶 / 通知设置沿用 RoomAPIEndpoint。
        XCTAssertEqual(ChatAPIEndpoint.deleteChat(roomID: "r").path, "/chats/r")
        XCTAssertEqual(RoomAPIEndpoint.pin(roomID: "r", method: .post).path, "/rooms/r/pin")
        XCTAssertEqual(RoomAPIEndpoint.pin(roomID: "r", method: .delete).method, .delete)
        XCTAssertEqual(RoomAPIEndpoint.notificationSettings(roomID: "r").path, "/rooms/r/notification-settings")
    }

    func testRestoreChatPostsWithBearerToken() async throws {
        let (client, transport) = makeClient([(200, #"{"success":true}"#)])
        try await client.restoreChat(roomID: "r1", token: "tok")
        let recorded = await transport.recorded()
        let request = try XCTUnwrap(recorded.first)
        XCTAssertEqual(request.httpMethod, "POST")
        XCTAssertEqual(request.url?.path, "/chats/r1/restore")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Authorization"), "Bearer tok")
    }

    func testClearMessagesDeletesAndDecodesDeletedCount() async throws {
        let (client, transport) = makeClient([(200, #"{"room_id":"r1","deleted_count":12}"#)])
        let result = try await client.clearMessages(roomID: "r1", token: "tok")
        let recorded = await transport.recorded()
        let request = try XCTUnwrap(recorded.first)
        XCTAssertEqual(request.httpMethod, "DELETE")
        XCTAssertEqual(request.url?.path, "/rooms/r1/messages")
        XCTAssertEqual(result, ClearRoomMessagesResult(roomID: "r1", deletedCount: 12))
    }

    func testClearMessagesMapsForbiddenToNetworkFailure() async {
        let (client, _) = makeClient([(403, #"{"message":"仅群主可以清空聊天记录"}"#)])
        do {
            _ = try await client.clearMessages(roomID: "r1", token: "tok")
            XCTFail("应当抛出错误")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.statusCode, 403)
            XCTAssertEqual(failure.message, "仅群主可以清空聊天记录")
        } catch {
            XCTFail("错误类型不对: \(error)")
        }
    }

    func testNotificationModeWireValuesMatchServer() {
        XCTAssertEqual(ChatNotificationMode.all.wireValue, 0)
        XCTAssertEqual(ChatNotificationMode.mentionsOnly.wireValue, 1)
        XCTAssertEqual(ChatNotificationMode.muted.wireValue, 2)
        XCTAssertEqual(ChatNotificationMode(wireValue: 9), .all)
    }

    func testChatSummaryNotificationModePrefersMutedFlag() {
        XCTAssertEqual(ChatSummary(roomID: "a", displayName: "A", notificationSettings: 1).notificationMode, .mentionsOnly)
        XCTAssertEqual(ChatSummary(roomID: "a", displayName: "A", notificationSettings: 0, isMuted: true).notificationMode, .muted)
        XCTAssertEqual(ChatSummary(roomID: "a", displayName: "A").notificationMode, .all)
    }

    func testSelfMessageEventKeepsEditedFlag() throws {
        let event = WebSocketServerEvent(type: "message", fields: [
            "message_id": .string("m1"),
            "room_id": .string("r1"),
            "sender_id": .string("u1"),
            "content": .string("hi"),
            "message_type": .string("text"),
            "timestamp": .string("2026-11-06T10:00:00Z"),
            "is_edited": .bool(true),
            "edited_at": .string("2026-11-06T10:05:00Z"),
        ])
        let message = try ChatMessage(webSocketEvent: event, currentUserID: "u1")
        XCTAssertEqual(message.status, .sent)
        XCTAssertTrue(message.isEdited)
        XCTAssertNotNil(message.editedAt)
    }
}
