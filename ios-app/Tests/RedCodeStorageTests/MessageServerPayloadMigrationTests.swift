import XCTest
import GRDB

@testable import RedCodeStorage

/// T022（FR-051）：消息表新增 serverPayloadJSON（迁移 v4-message-server-payload），保存服务端原始 JSON。
@MainActor
final class MessageServerPayloadMigrationTests: XCTestCase {
    /// 构造一个“已经跑过 v1 + v2 + v3”的旧版本数据库，里面有一条旧消息。
    private func makeV3Queue() throws -> DatabaseQueue {
        let queue = try DatabaseQueue()
        try queue.write { db in
            try db.execute(sql: "CREATE TABLE grdb_migrations (identifier TEXT NOT NULL PRIMARY KEY)")
            try db.execute(sql: "INSERT INTO grdb_migrations (identifier) VALUES ('v1'), ('v2-e2ee-blobs'), ('v3-message-edited')")
            try db.execute(sql: """
                CREATE TABLE redCodeMessageRecord (
                    id TEXT PRIMARY KEY NOT NULL,
                    roomID TEXT NOT NULL,
                    senderID TEXT NOT NULL,
                    senderName TEXT,
                    content TEXT NOT NULL,
                    messageType TEXT NOT NULL,
                    status TEXT NOT NULL,
                    timestamp DATETIME NOT NULL,
                    messageIsDeleted BOOLEAN NOT NULL,
                    isPinned BOOLEAN NOT NULL,
                    quotedMessageID TEXT,
                    rawPayloadJSON TEXT,
                    isEdited BOOLEAN NOT NULL DEFAULT 0,
                    editedAt DATETIME
                )
                """)
            try db.execute(
                sql: """
                INSERT INTO redCodeMessageRecord
                (id, roomID, senderID, senderName, content, messageType, status, timestamp, messageIsDeleted, isPinned, rawPayloadJSON, isEdited)
                VALUES ('old-1', 'r1', 'u2', 'Alice', 'legacy text', 'text', 'sent', ?, 0, 0, '{"parts":[]}', 1)
                """,
                arguments: [Date(timeIntervalSince1970: 1_000)]
            )
        }
        return queue
    }

    func testUpgradeFromV3AddsNullableServerPayloadColumnAndKeepsRows() throws {
        let queue = try makeV3Queue()
        let database = try RedCodeDatabase.makeDatabase(dbQueue: queue)
        let store = GRDBMessageCacheStore(database: database)

        let loaded = try store.loadMessages(roomID: "r1")
        XCTAssertEqual(loaded.map(\.id), ["old-1"])
        XCTAssertEqual(loaded.first?.content, "legacy text")
        XCTAssertEqual(loaded.first?.rawPayloadJSON, #"{"parts":[]}"#)
        XCTAssertEqual(loaded.first?.isEdited, true)
        XCTAssertNil(loaded.first?.serverPayloadJSON)
        let columns = try queue.read { db in try db.columns(in: "redCodeMessageRecord").map(\.name) }
        XCTAssertTrue(columns.contains("serverPayloadJSON"))

        // 再次打开不重复加列、不丢数据。
        let reopened = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(dbQueue: queue))
        XCTAssertEqual(try reopened.loadMessages(roomID: "r1").map(\.id), ["old-1"])
    }

    func testServerPayloadAndRawMessageTypeRoundTrip() throws {
        let store = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let raw = #"{"id":"m1","message_type":"Sticker","parts":[{"part_type":"sticker"}]}"#
        try store.saveMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(
                id: "m1", roomID: "r1", senderID: "u1", content: "",
                messageType: "Sticker", timestamp: Date(timeIntervalSince1970: 1_500),
                serverPayloadJSON: raw
            ),
        ])

        let loaded = try XCTUnwrap(try store.loadMessages(roomID: "r1").first)
        XCTAssertEqual(loaded.messageType, "Sticker")
        XCTAssertEqual(loaded.serverPayloadJSON, raw)
    }

    func testSavingWithoutPayloadKeepsPreviouslySavedServerPayload() throws {
        let store = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let raw = #"{"id":"m1","content":"x"}"#
        try store.saveMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(id: "m1", roomID: "r1", senderID: "u1", content: "x", timestamp: Date(timeIntervalSince1970: 1), serverPayloadJSON: raw),
            RedCodeMessageDraft(id: "m2", roomID: "r1", senderID: "u1", content: "y", timestamp: Date(timeIntervalSince1970: 2), serverPayloadJSON: #"{"id":"m2"}"#),
        ])
        // 本地改动后的副本不带原始 JSON：沿用已保存的那份；新原始 JSON 则覆盖旧值。
        try store.saveMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(id: "m1", roomID: "r1", senderID: "u1", content: "x", status: "read", timestamp: Date(timeIntervalSince1970: 1)),
            RedCodeMessageDraft(id: "m2", roomID: "r1", senderID: "u1", content: "y2", timestamp: Date(timeIntervalSince1970: 2), serverPayloadJSON: #"{"id":"m2","v":2}"#),
        ])

        let loaded = try store.loadMessages(roomID: "r1")
        XCTAssertEqual(loaded.map(\.status), ["read", "sent"])
        XCTAssertEqual(loaded.map(\.serverPayloadJSON), [raw, #"{"id":"m2","v":2}"#])
    }

    func testPayloadIsScopedToRoom() throws {
        let store = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        try store.saveMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(id: "m1", roomID: "r1", senderID: "u1", content: "x", timestamp: Date(), serverPayloadJSON: "{}"),
        ])
        try store.saveMessages(roomID: "r2", messages: [
            RedCodeMessageDraft(id: "m9", roomID: "r2", senderID: "u1", content: "x", timestamp: Date()),
        ])
        XCTAssertNil(try store.loadMessages(roomID: "r2").first?.serverPayloadJSON)
        XCTAssertEqual(try store.loadMessages(roomID: "r1").first?.serverPayloadJSON, "{}")
    }
}
