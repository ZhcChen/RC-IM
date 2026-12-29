import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 引用条变空壳（标题“引用”、正文“[消息]”）的回归：缓存落盘/还原、合并与旧缓存补全。
@MainActor
final class QuotedMessageCacheTests: XCTestCase {
    private let fullQuote = ChatMessageQuote(
        id: "q1", roomID: "r1", senderID: "u2", senderName: "hiby", content: "原文内容",
        timestamp: Date(timeIntervalSince1970: 50)
    )
    private let shellQuote = ChatMessageQuote(id: "q1", roomID: "r1", senderID: "", senderName: "", content: "")

    private func reply(quote: ChatMessageQuote?) -> ChatMessage {
        ChatMessage(
            id: "m2", roomID: "r1", senderID: "u1", senderName: "Me", content: "回复",
            timestamp: Date(timeIntervalSince1970: 100), quotedMessage: quote
        )
    }

    private func source() -> ChatMessage {
        ChatMessage(
            id: "q1", roomID: "r1", senderID: "u2", senderName: "hiby", content: "原文内容",
            timestamp: Date(timeIntervalSince1970: 50)
        )
    }

    func testCacheRoundTripKeepsFullQuote() throws {
        let store = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        try store.saveMessages(roomID: "r1", messages: [reply(quote: fullQuote).cacheDraft])
        let restored = try store.loadMessages(roomID: "r1").map(ChatMessage.init(cacheDraft:))
        XCTAssertEqual(restored.first?.quotedMessage, fullQuote)
    }

    func testLegacyCacheWithOnlyQuoteIDRestoresFromServerPayload() throws {
        let payload = """
        {"id":"m2","room_id":"r1","sender_id":"u1","content":"回复","message_type":"text",
         "created_at":"2026-12-16T07:21:00Z",
         "quoted_message":{"id":"q1","room_id":"r1","sender_id":"u2","sender_nickname":"hiby","content":"原文内容"}}
        """
        var draft = reply(quote: fullQuote).cacheDraft
        draft = RedCodeMessageDraft(
            id: draft.id, roomID: draft.roomID, senderID: draft.senderID, senderName: draft.senderName,
            content: draft.content, messageType: draft.messageType, status: draft.status, timestamp: draft.timestamp,
            quotedMessageID: "q1", rawPayloadJSON: nil, serverPayloadJSON: payload
        )
        let restored = ChatMessage(cacheDraft: draft)
        XCTAssertEqual(restored.quotedMessage?.senderName, "hiby")
        XCTAssertEqual(restored.quotedMessage?.content, "原文内容")
    }

    func testShellQuoteIsHydratedFromLocalSourceMessage() {
        let merged = ChatDetailController.mergeMessages(current: [source(), reply(quote: shellQuote)], incoming: [])
        XCTAssertEqual(merged.first { $0.id == "m2" }?.quotedMessage?.senderName, "hiby")
        XCTAssertEqual(merged.first { $0.id == "m2" }?.quotedMessage?.content, "原文内容")
    }

    func testShellQuoteDoesNotOverrideFullQuoteOnMerge() {
        let merged = ChatDetailController.mergeMessages(
            current: [reply(quote: fullQuote)], incoming: [reply(quote: shellQuote)]
        )
        XCTAssertEqual(merged.first?.quotedMessage, fullQuote)
    }

    func testFullQuoteReplacesShellOnMerge() {
        let merged = ChatDetailController.mergeMessages(
            current: [reply(quote: shellQuote)], incoming: [reply(quote: fullQuote)]
        )
        XCTAssertEqual(merged.first?.quotedMessage, fullQuote)
    }
}
