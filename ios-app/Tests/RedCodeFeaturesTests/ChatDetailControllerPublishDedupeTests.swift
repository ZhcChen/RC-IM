import Combine
import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 聊天控制器的 `@Published` 同值去重：同值重复写入不发 `objectWillChange`（否则整个聊天页 body 白白重算），
/// 真实变化必发。
@MainActor
final class ChatDetailControllerPublishDedupeTests: XCTestCase {
    private func message(_ id: String, _ content: String = "hola") -> ChatMessage {
        ChatMessage(id: id, roomID: "r1", senderID: "u2", senderName: "Peer", content: content,
                    timestamp: Date(timeIntervalSince1970: 1_700_000_000 + Double(Int(id.dropFirst()) ?? 0)))
    }

    private func makeEnteredController(messages: [ChatMessage]) async throws -> ChatDetailController {
        let controller = ChatDetailController(
            api: MockChatDetailAPIService(messages: messages),
            messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            messageRuntime: { MessageRuntimeSettings() })
        try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        return controller
    }

    func testRepeatedIncomingSameMessageDoesNotPublish() async throws {
        let controller = try await makeEnteredController(messages: [message("m1"), message("m2")])
        let incoming = message("m3")
        try controller.applyIncomingMessage(incoming)
        var changes = 0
        let sub = controller.objectWillChange.sink { changes += 1 }
        defer { sub.cancel() }
        try controller.applyIncomingMessage(incoming)
        try controller.applyIncomingMessage(incoming)
        XCTAssertEqual(changes, 0, "同一条消息重复并入，列表内容不变，不应触发 objectWillChange")
        XCTAssertEqual(controller.messages.map(\.id).filter { $0 == "m3" }.count, 1)
    }

    func testRealChangesStillPublish() async throws {
        let controller = try await makeEnteredController(messages: [message("m1")])
        var changes = 0
        let sub = controller.objectWillChange.sink { changes += 1 }
        defer { sub.cancel() }
        try controller.applyIncomingMessage(message("m2"))
        XCTAssertEqual(changes, 1, "新消息并入必须发 objectWillChange")
        XCTAssertEqual(controller.messages.last?.id, "m2")
        // 同 ID 但内容变化（编辑 / 状态变化）也是真实变化。
        try controller.applyIncomingMessage(message("m2", "editado"))
        XCTAssertEqual(changes, 2)
        XCTAssertEqual(controller.messages.last?.content, "editado")
        controller.quoteMessage(messageID: "m1")
        XCTAssertEqual(changes, 3)
        XCTAssertEqual(controller.quotedMessage?.id, "m1")
        controller.quoteMessage(messageID: "m1")
        XCTAssertEqual(changes, 3, "引用同一条消息是同值写入")
        controller.quoteMessage(messageID: "m2")
        XCTAssertEqual(changes, 4, "换引用目标是真实变化")
    }

    func testSecondLeaveRoomPublishesNothingButFirstDoes() async throws {
        let controller = try await makeEnteredController(messages: [message("m1"), message("m2")])
        var changes = 0
        let sub = controller.objectWillChange.sink { changes += 1 }
        defer { sub.cancel() }
        controller.leaveRoom()
        XCTAssertGreaterThan(changes, 0, "第一次离开房间清空 roomID / messages，必发")
        XCTAssertTrue(controller.messages.isEmpty)
        let afterFirst = changes
        controller.leaveRoom()
        XCTAssertEqual(changes, afterFirst, "所有字段已是复位值，第二次不应再触发")
    }

    func testIsLoadingPublisherEmitsOnlyRealTransitions() async throws {
        let controller = try await makeEnteredController(messages: [message("m1")])
        var values: [Bool] = []
        let sub = controller.isLoadingPublisher.sink { values.append($0) }
        defer { sub.cancel() }
        controller.leaveRoom()
        controller.leaveRoom()
        XCTAssertEqual(values, [false], "订阅给出当前值，且 false→false 的重复写入不再发出")
    }
}
