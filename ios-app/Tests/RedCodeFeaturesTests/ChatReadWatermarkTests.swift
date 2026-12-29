import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 已读水位语义（2026-11-24 用户决策）：读到某条 = 之前全部已读；本地已读只升不降。
@MainActor
final class ChatReadWatermarkTests: XCTestCase {
    private func message(
        _ id: String,
        sender: String,
        at seconds: TimeInterval,
        status: ChatMessageStatus? = .sent
    ) -> ChatMessage {
        ChatMessage(
            id: id,
            roomID: "r1",
            senderID: sender,
            senderName: sender,
            content: id,
            status: status,
            timestamp: Date(timeIntervalSince1970: seconds)
        )
    }

    private func makeController(remote: [ChatMessage]) throws -> (ChatDetailController, MockChatDetailAPIService) {
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let api = MockChatDetailAPIService(messages: remote)
        return (ChatDetailController(api: api, messageCacheStore: cache), api)
    }

    private func status(_ controller: ChatDetailController, _ id: String) -> ChatMessageStatus? {
        controller.messages.first { $0.id == id }?.status
    }

    func testReadOfLaterMessageMarksEarlierOwnMessagesWithoutWatermarkField() async throws {
        let (controller, _) = try makeController(remote: [
            message("peer-old", sender: "u2", at: 50),
            message("a", sender: "u1", at: 100),
            message("b", sender: "u1", at: 200),
        ])
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        try controller.applyMessageRead(messageID: "b", readerID: "u2", currentUserID: "u1")

        XCTAssertEqual(status(controller, "a"), .read)
        XCTAssertEqual(status(controller, "b"), .read)
        XCTAssertEqual(status(controller, "peer-old"), .sent, "他人消息不变")
    }

    func testReadUntilAtTakesPrecedenceAndWorksWhenNamedMessageIsNotLoaded() async throws {
        let (controller, _) = try makeController(remote: [
            message("a", sender: "u1", at: 100),
            message("b", sender: "u1", at: 200),
        ])
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        try controller.applyMessageRead(
            messageID: "not-loaded",
            readerID: "u2",
            currentUserID: "u1",
            readUntil: Date(timeIntervalSince1970: 150)
        )

        XCTAssertEqual(status(controller, "a"), .read)
        XCTAssertEqual(status(controller, "b"), .sent)
    }

    func testUnknownMessageWithoutWatermarkChangesNothing() async throws {
        let (controller, _) = try makeController(remote: [message("a", sender: "u1", at: 100)])
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        try controller.applyMessageRead(messageID: "not-loaded", readerID: "u2", currentUserID: "u1")

        XCTAssertEqual(status(controller, "a"), .sent)
    }

    func testRefreshReturningSentNeverDowngradesLocallyReadMessages() async throws {
        let (controller, _) = try makeController(remote: [
            message("a", sender: "u1", at: 100),
            message("b", sender: "u1", at: 200),
        ])
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        try controller.applyMessageRead(messageID: "b", readerID: "u2", currentUserID: "u1")
        XCTAssertEqual(status(controller, "a"), .read)

        // 旧服务端刷新仍把 A 报为 sent（手机单条上报只记了 B）：本地已读不能退回单勾。
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        XCTAssertEqual(status(controller, "a"), .read)
        XCTAssertEqual(status(controller, "b"), .read)
    }

    func testMergedStatusOnlyUpgradesReadButKeepsServerTerminalStates() {
        XCTAssertEqual(ChatMessage.mergedStatus(local: .read, incoming: .sent), .read)
        XCTAssertEqual(ChatMessage.mergedStatus(local: .read, incoming: .sending), .read)
        XCTAssertEqual(ChatMessage.mergedStatus(local: .read, incoming: nil), .read)
        XCTAssertEqual(ChatMessage.mergedStatus(local: .sent, incoming: .read), .read)
        XCTAssertEqual(ChatMessage.mergedStatus(local: .read, incoming: .deleted), .deleted)
        XCTAssertEqual(ChatMessage.mergedStatus(local: .sending, incoming: .sent), .sent)
        XCTAssertEqual(ChatMessage.mergedStatus(local: .sent, incoming: nil), .sent)
    }

    func testReadReportTargetsLatestIncomingMessageEvenWhenLastMessageIsOwn() async throws {
        let (controller, api) = try makeController(remote: [
            message("peer-1", sender: "u2", at: 100),
            message("peer-2", sender: "u2", at: 150),
            message("mine", sender: "u1", at: 200),
        ])

        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        let calls = await api.calls
        XCTAssertTrue(calls.contains(.markRead(roomID: "r1", messageID: "peer-2", token: "t")))
        XCTAssertFalse(calls.contains(.markRead(roomID: "r1", messageID: "mine", token: "t")))
    }
}
