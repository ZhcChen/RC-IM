import XCTest
import GRDB

@testable import RedCodeStorage

/// 消息表新增可空 `originalText`（迁移 v8-message-original-text）：旧缓存升级不丢数据，原文随缓存往返。
@MainActor
final class MessageOriginalTextMigrationTests: XCTestCase {
    func testUpgradeFromV7KeepsLegacyRowsWithNilOriginal() throws {
        let queue = try DatabaseQueue()
        // 先在内存库上跑到当前版本以外的旧形状：建 v1..v7 的表结构太长，这里直接用当前迁移建库，再摘掉 v8 的列与记录模拟“升级前”。
        _ = try RedCodeDatabase.makeDatabase(dbQueue: queue)
        try queue.write { db in
            try db.execute(sql: "ALTER TABLE redCodeMessageRecord DROP COLUMN originalText")
            try db.execute(sql: "DELETE FROM grdb_migrations WHERE identifier = 'v8-message-original-text'")
            try db.execute(
                sql: """
                INSERT INTO redCodeMessageRecord
                (id, roomID, senderID, senderName, content, messageType, status, timestamp, messageIsDeleted, isPinned, isEdited)
                VALUES ('old-1', 'r1', 'u1', 'Me', 'legacy', 'text', 'sent', ?, 0, 0, 0)
                """,
                arguments: [Date(timeIntervalSince1970: 1_000)]
            )
        }
        XCTAssertFalse(try queue.read { db in try db.columns(in: "redCodeMessageRecord").map(\.name).contains("originalText") })

        let database = try RedCodeDatabase.makeDatabase(dbQueue: queue)
        let store = GRDBMessageCacheStore(database: database)

        let loaded = try store.loadMessages(roomID: "r1")
        XCTAssertEqual(loaded.map(\.id), ["old-1"])
        XCTAssertNil(loaded.first?.originalText)
        XCTAssertTrue(try queue.read { db in try db.columns(in: "redCodeMessageRecord").map(\.name).contains("originalText") })
        // 再次打开不重复加列。
        _ = try RedCodeDatabase.makeDatabase(dbQueue: queue)
    }

    func testOriginalTextRoundTrips() throws {
        let store = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        try store.saveMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(id: "m1", roomID: "r1", senderID: "u1", content: "Hola", timestamp: Date(timeIntervalSince1970: 1), originalText: "你好"),
            RedCodeMessageDraft(id: "m2", roomID: "r1", senderID: "u1", content: "x", timestamp: Date(timeIntervalSince1970: 2)),
        ])
        let loaded = try store.loadMessages(roomID: "r1")
        XCTAssertEqual(loaded.first { $0.id == "m1" }?.originalText, "你好")
        XCTAssertNil(loaded.first { $0.id == "m2" }?.originalText)
    }
}
