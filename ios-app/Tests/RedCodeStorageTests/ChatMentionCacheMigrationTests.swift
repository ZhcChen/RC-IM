import XCTest
import GRDB

@testable import RedCodeStorage

/// 会话缓存新增 024 的 @ 提及两列（迁移 v9-chat-mention-unread）：旧缓存升级不丢数据，新值随缓存往返。
@MainActor
final class ChatMentionCacheMigrationTests: XCTestCase {
    func testUpgradeFromV8KeepsLegacyChatRowsWithNoMention() throws {
        let queue = try DatabaseQueue()
        _ = try RedCodeDatabase.makeDatabase(dbQueue: queue)
        try queue.write { db in
            try db.execute(sql: "ALTER TABLE redCodeChatRecord DROP COLUMN unreadMentionCount")
            try db.execute(sql: "ALTER TABLE redCodeChatRecord DROP COLUMN firstUnreadMentionMessageID")
            try db.execute(sql: "DELETE FROM grdb_migrations WHERE identifier = 'v9-chat-mention-unread'")
            try db.execute(
                sql: """
                INSERT INTO redCodeChatRecord
                (roomID, roomType, displayName, unreadCount, isPinned, isMuted, updatedAt)
                VALUES ('old', 'group', 'Legacy', 4, 0, 0, ?)
                """,
                arguments: [Date(timeIntervalSince1970: 1_000)]
            )
        }

        let database = try RedCodeDatabase.makeDatabase(dbQueue: queue)
        let store = GRDBChatSummaryCacheStore(database: database)
        let loaded = try store.loadChats()
        XCTAssertEqual(loaded.map(\.roomID), ["old"])
        XCTAssertEqual(loaded.first?.unreadCount, 4)
        XCTAssertEqual(loaded.first?.unreadMentionCount, 0)
        XCTAssertNil(loaded.first?.firstUnreadMentionMessageID)
        // 再次打开不重复加列。
        _ = try RedCodeDatabase.makeDatabase(dbQueue: queue)
    }

    func testMentionFieldsRoundTripThroughSaveUpsertAndLoad() throws {
        let store = GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        try store.saveChats([
            RedCodeChatSummaryDraft(
                roomID: "g1", roomType: "group", displayName: "G", unreadCount: 3,
                unreadMentionCount: 2, firstUnreadMentionMessageID: "m7"
            ),
        ])
        XCTAssertEqual(try store.loadChats().first?.unreadMentionCount, 2)
        XCTAssertEqual(try store.loadChats().first?.firstUnreadMentionMessageID, "m7")

        try store.upsert(
            RedCodeChatSummaryDraft(roomID: "g1", roomType: "group", displayName: "G", unreadCount: 0)
        )
        XCTAssertEqual(try store.loadChats().first?.unreadMentionCount, 0)
        XCTAssertNil(try store.loadChats().first?.firstUnreadMentionMessageID)
    }
}
