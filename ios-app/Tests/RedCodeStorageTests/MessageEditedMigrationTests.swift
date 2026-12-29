import XCTest
import GRDB

@testable import RedCodeStorage

/// 批次 P1：消息表新增 isEdited / editedAt（迁移 v3-message-edited）。
@MainActor
final class MessageEditedMigrationTests: XCTestCase {
    /// 构造一个“已经跑过 v1 + v2”的旧版本数据库，里面有一条旧消息。
    private func makeLegacyQueue() throws -> DatabaseQueue {
        let queue = try DatabaseQueue()
        try queue.write { db in
            try db.execute(sql: "CREATE TABLE grdb_migrations (identifier TEXT NOT NULL PRIMARY KEY)")
            try db.execute(sql: "INSERT INTO grdb_migrations (identifier) VALUES ('v1'), ('v2-e2ee-blobs')")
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
                    rawPayloadJSON TEXT
                )
                """)
            try db.execute(
                sql: """
                INSERT INTO redCodeMessageRecord
                (id, roomID, senderID, senderName, content, messageType, status, timestamp, messageIsDeleted, isPinned)
                VALUES ('old-1', 'r1', 'u2', 'Alice', 'legacy text', 'text', 'sent', ?, 0, 1)
                """,
                arguments: [Date(timeIntervalSince1970: 1_000)]
            )
        }
        return queue
    }

    func testUpgradeKeepsLegacyMessagesAndDefaultsToNotEdited() throws {
        let queue = try makeLegacyQueue()
        let database = try RedCodeDatabase.makeDatabase(dbQueue: queue)
        let store = GRDBMessageCacheStore(database: database)

        let loaded = try store.loadMessages(roomID: "r1")

        XCTAssertEqual(loaded.map(\.id), ["old-1"])
        XCTAssertEqual(loaded.first?.content, "legacy text")
        XCTAssertEqual(loaded.first?.isPinned, true)
        XCTAssertEqual(loaded.first?.isEdited, false)
        XCTAssertNil(loaded.first?.editedAt)
        let columns = try queue.read { db in try db.columns(in: "redCodeMessageRecord").map(\.name) }
        XCTAssertTrue(columns.contains("isEdited"))
        XCTAssertTrue(columns.contains("editedAt"))
    }

    func testMigrationIsIdempotentAcrossReopen() throws {
        let queue = try makeLegacyQueue()
        _ = try RedCodeDatabase.makeDatabase(dbQueue: queue)
        // 再次打开（模拟下次启动）不应重复加列或丢数据。
        let database = try RedCodeDatabase.makeDatabase(dbQueue: queue)
        let store = GRDBMessageCacheStore(database: database)
        XCTAssertEqual(try store.loadMessages(roomID: "r1").map(\.id), ["old-1"])
    }

    func testEditedFlagAndTimestampRoundTripThroughCache() throws {
        let database = try RedCodeDatabase.makeDatabase(inMemory: true)
        let store = GRDBMessageCacheStore(database: database)
        let editedAt = Date(timeIntervalSince1970: 2_000)

        try store.saveMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(
                id: "m1", roomID: "r1", senderID: "u1", content: "edited body",
                timestamp: Date(timeIntervalSince1970: 1_500), isEdited: true, editedAt: editedAt
            ),
            RedCodeMessageDraft(
                id: "m2", roomID: "r1", senderID: "u1", content: "plain",
                timestamp: Date(timeIntervalSince1970: 1_600)
            ),
        ])

        let loaded = try store.loadMessages(roomID: "r1")
        XCTAssertEqual(loaded.map(\.id), ["m1", "m2"])
        XCTAssertEqual(loaded[0].isEdited, true)
        XCTAssertEqual(try XCTUnwrap(loaded[0].editedAt).timeIntervalSince1970, 2_000, accuracy: 0.01)
        XCTAssertEqual(loaded[1].isEdited, false)
        XCTAssertNil(loaded[1].editedAt)
    }

    func testClearRemovesEditedMessages() throws {
        let database = try RedCodeDatabase.makeDatabase(inMemory: true)
        let store = GRDBMessageCacheStore(database: database)
        try store.saveMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(id: "m1", roomID: "r1", senderID: "u1", content: "x", timestamp: Date(), isEdited: true),
        ])
        try store.clear(roomID: "r1")
        XCTAssertTrue(try store.loadMessages(roomID: "r1").isEmpty)
    }
}
