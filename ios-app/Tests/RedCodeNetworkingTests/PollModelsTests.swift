import XCTest
@testable import RedCodeNetworking

final class PollModelsTests: XCTestCase {
    func testCreateTrimsAndEnforcesScalarAndOptionLimits() throws {
        let request = try CreatePollRequest(roomID: "r", question: " Q ", multiple: true, options: [" A ", " B "])
        XCTAssertEqual(request.question, "Q")
        XCTAssertEqual(request.options, ["A", "B"])
        XCTAssertThrowsError(try CreatePollRequest(roomID: "r", question: "Q", multiple: false, options: ["A"]))
        XCTAssertThrowsError(try CreatePollRequest(roomID: "r", question: String(repeating: "x", count: 501), multiple: false, options: ["A", "B"]))
        XCTAssertThrowsError(try CreatePollRequest(roomID: "r", question: "Q", multiple: false, options: Array(repeating: "A", count: 13)))
        XCTAssertThrowsError(try CreatePollRequest(roomID: "r", question: "Q", multiple: false, options: [String(repeating: "x", count: 201), "B"]))
        let data = try JSONSerialization.jsonObject(with: JSONEncoder().encode(request)) as! [String: Any]
        XCTAssertEqual(data["room_id"] as? String, "r")
    }
    func testPollMetadataSurvivesHistoryWebsocketAndCachePartRoundtrip() throws {
        let bytes = Data("""
        {"type":"message","id":"m","room_id":"r","sender_id":"u","sender_username":"Alice","content":"Q","message_type":"text","created_at":"2026-10-27T10:00:00Z","parts":[{"position":0,"part_type":"text","text":"Q","extra":{"poll_id":"p","future_key":true}}]}
        """.utf8)
        let history = try JSONDecoder().decode(ChatMessage.self, from: bytes)
        XCTAssertEqual(history.pollID, "p")
        let socket = try JSONDecoder().decode(WebSocketServerEvent.self, from: bytes)
        XCTAssertEqual(try ChatMessage(webSocketEvent: socket).pollID, "p")
        let part = try JSONDecoder().decode(ChatMessagePart.self, from: JSONEncoder().encode(history.parts[0]))
        XCTAssertEqual(part.extra?.pollID, "p")
        let legacy = try JSONDecoder().decode(ChatMessagePart.self, from: Data(#"{"position":0,"part_type":"text","text":"Q"}"#.utf8))
        XCTAssertNil(legacy.extra)
    }
}
