import XCTest
import GRDB

@testable import RedCodeStorage

/// 017 T019：本地库迁移 `v5-message-room-seq`（消息表加可空 `roomSeq` 与 `(roomID, roomSeq)` 索引，新增 `redCodeRoomSyncRecord`）。
///
/// 旧版本数据库用真实的已注册迁移（`RedCodeDatabase.migrator.migrate(_:upTo: "v4-…")`）建出，再灌入各表数据，
/// 然后只跑新迁移，断言已有消息、会话、联系人、群、配置与 E2EE 密文全部原样保留。
@MainActor
final class RoomSeqMigrationTests: XCTestCase {
    private let v4 = "v4-message-server-payload"
    private let v5 = "v5-message-room-seq"
    private let base = Date(timeIntervalSince1970: 1_800_000_000)

    /// 真实的上一版（v4）数据库：跑 v1～v4 迁移，插入各类已有数据。
    private func makeV4Queue() throws -> DatabaseQueue {
        let queue = try DatabaseQueue()
        try RedCodeDatabase.migrator.migrate(queue, upTo: v4)
        try queue.write { db in
            let applied = try String.fetchAll(db, sql: "SELECT identifier FROM grdb_migrations ORDER BY identifier")
            XCTAssertEqual(applied, ["v1", "v2-e2ee-blobs", "v3-message-edited", v4])
            for (index, roomID) in ["r1", "r2"].enumerated() {
                try db.execute(
                    sql: """
                    INSERT INTO redCodeChatRecord
                    (roomID, roomType, displayName, avatarURL, avatarObjectKey, lastMessageID, lastMessagePreview, lastMessageAt,
                     unreadCount, isPinned, isMuted, updatedAt)
                    VALUES (?, 'private', ?, NULL, NULL, ?, ?, ?, ?, ?, 0, ?)
                    """,
                    arguments: [roomID, "Chat \(index)", "m\(index * 10 + 3)", "preview \(index)", base, index + 2, index == 0, base]
                )
            }
            // r1：三条（含已编辑、带服务端原始 JSON、已撤回）；r2：一条。
            let rows: [(String, String, Int, Bool, Bool, String?, String?)] = [
                ("m1", "r1", 1, false, false, #"{"parts":[]}"#, nil),
                ("m2", "r1", 2, true, false, nil, #"{"id":"m2","content":"edited"}"#),
                ("m3", "r1", 3, false, true, nil, nil),
                ("m13", "r2", 4, false, false, nil, #"{"id":"m13"}"#),
            ]
            for (id, room, offset, edited, deleted, extras, serverJSON) in rows {
                try db.execute(
                    sql: """
                    INSERT INTO redCodeMessageRecord
                    (id, roomID, senderID, senderName, content, messageType, status, timestamp, messageIsDeleted, isPinned,
                     quotedMessageID, rawPayloadJSON, isEdited, editedAt, serverPayloadJSON)
                    VALUES (?, ?, 'u2', 'Alice', ?, 'text', 'sent', ?, ?, 1, 'q1', ?, ?, ?, ?)
                    """,
                    arguments: [id, room, "content \(id)", base.addingTimeInterval(Double(offset)), deleted, extras, edited, edited ? base : nil, serverJSON]
                )
            }
            try db.execute(
                sql: "INSERT INTO redCodeContactRecord (userID, username, nickname, friendshipStatus, updatedAt) VALUES ('u9', 'bob', 'Bob', 'accepted', ?)",
                arguments: [base]
            )
            try db.execute(
                sql: "INSERT INTO redCodeGroupRecord (roomID, name, ownerID, currentUserRole, memberCount, updatedAt) VALUES ('g1', 'Group', 'u1', 'member', 7, ?)",
                arguments: [base]
            )
            try db.execute(
                sql: "INSERT INTO redCodeAppConfigRecord (key, valueJSON, updatedAt) VALUES ('draft.r1', '{\"text\":\"half typed\"}', ?)",
                arguments: [base]
            )
            try db.execute(
                sql: "INSERT INTO redCodeE2eeBlobRecord (accountID, blobKey, version, nonce, ciphertext) VALUES ('a1', 'mls', 1, x'0102', x'aabbcc')"
            )
        }
        return queue
    }

    private func count(_ db: Database, _ table: String) throws -> Int {
        try Int.fetchOne(db, sql: "SELECT COUNT(*) FROM \(table)") ?? -1
    }

    // MARK: 从上一版升级

    func testUpgradeFromV4KeepsEveryExistingRowAndAddsNullableSeqColumnAndIndex() throws {
        let queue = try makeV4Queue()
        let before = try queue.read { db in
            (
                messages: try Row.fetchAll(db, sql: "SELECT * FROM redCodeMessageRecord ORDER BY id"),
                chats: try Row.fetchAll(db, sql: "SELECT * FROM redCodeChatRecord ORDER BY roomID"),
                contacts: try count(db, "redCodeContactRecord"),
                groups: try count(db, "redCodeGroupRecord"),
                configs: try Row.fetchAll(db, sql: "SELECT * FROM redCodeAppConfigRecord"),
                blobs: try Row.fetchAll(db, sql: "SELECT * FROM redCodeE2eeBlobRecord")
            )
        }
        XCTAssertEqual(before.messages.count, 4)

        // 只追加：用完整迁移器补跑，已有 v1～v4 不重跑。
        _ = try RedCodeDatabase.makeDatabase(dbQueue: queue)

        try queue.read { db in
            let applied = try String.fetchAll(db, sql: "SELECT identifier FROM grdb_migrations ORDER BY identifier")
            XCTAssertEqual(applied, ["v1", "v2-e2ee-blobs", "v3-message-edited", v4, v5, "v6-chat-friend-user-id", "v7-contact-remark", "v8-message-original-text", "v9-chat-mention-unread"])

            // 行数与每一行的旧列值都不变。
            XCTAssertEqual(try count(db, "redCodeMessageRecord"), 4)
            XCTAssertEqual(try count(db, "redCodeChatRecord"), 2)
            XCTAssertEqual(try count(db, "redCodeContactRecord"), before.contacts)
            XCTAssertEqual(try count(db, "redCodeGroupRecord"), before.groups)
            let after = try Row.fetchAll(db, sql: "SELECT * FROM redCodeMessageRecord ORDER BY id")
            for (old, new) in zip(before.messages, after) {
                for column in old.columnNames {
                    XCTAssertEqual(old[column] as DatabaseValue, new[column] as DatabaseValue, "消息 \(old["id"] ?? "?") 列 \(column) 被改动")
                }
                XCTAssertTrue((new["roomSeq"] as DatabaseValue).isNull, "旧消息没有序号，新列为 NULL")
            }
            // v6 给会话缓存追加可空 `friendUserID`：旧列值不变，新列为 NULL。
            let chatsAfter = try Row.fetchAll(db, sql: "SELECT * FROM redCodeChatRecord ORDER BY roomID")
            XCTAssertEqual(chatsAfter.count, before.chats.count)
            for (old, new) in zip(before.chats, chatsAfter) {
                for column in old.columnNames {
                    XCTAssertEqual(old[column] as DatabaseValue, new[column] as DatabaseValue, "会话 \(old["roomID"] ?? "?") 列 \(column) 被改动")
                }
                XCTAssertTrue((new["friendUserID"] as DatabaseValue).isNull, "旧会话没有对方用户 ID，新列为 NULL")
            }
            XCTAssertEqual(try Row.fetchAll(db, sql: "SELECT * FROM redCodeAppConfigRecord"), before.configs, "草稿类配置不变")
            XCTAssertEqual(try Row.fetchAll(db, sql: "SELECT * FROM redCodeE2eeBlobRecord"), before.blobs, "E2EE 密文不变")

            // 新列可空；索引 (roomID, roomSeq) 存在。
            let seqColumn = try XCTUnwrap(try db.columns(in: "redCodeMessageRecord").first { $0.name == "roomSeq" })
            XCTAssertFalse(seqColumn.isNotNull)
            XCTAssertEqual(seqColumn.type.uppercased(), "INTEGER")
            let index = try XCTUnwrap(try db.indexes(on: "redCodeMessageRecord").first { $0.name == "redCodeMessageRecord_roomID_roomSeq" })
            XCTAssertEqual(index.columns, ["roomID", "roomSeq"])
            XCTAssertFalse(index.isUnique)

            // 同步状态表存在且为空。
            XCTAssertEqual(try count(db, "redCodeRoomSyncRecord"), 0)
            let syncColumns = try db.columns(in: "redCodeRoomSyncRecord").map(\.name)
            XCTAssertEqual(Set(syncColumns), ["roomID", "syncedSeq", "latestSeq", "gapFromSeq", "gapToSeq", "updatedAt"])
        }

        // 升级后经现有存储读取：旧消息完整可读，没有序号。
        let store = GRDBMessageCacheStore(database: RedCodeDatabase(dbQueue: queue))
        let r1 = try store.loadMessages(roomID: "r1")
        XCTAssertEqual(r1.map(\.id), ["m1", "m2", "m3"])
        XCTAssertEqual(r1.map(\.content), ["content m1", "content m2", "content m3"])
        XCTAssertEqual(r1.map(\.isEdited), [false, true, false])
        XCTAssertEqual(r1.map(\.isDeleted), [false, false, true])
        XCTAssertEqual(r1[0].rawPayloadJSON, #"{"parts":[]}"#)
        XCTAssertEqual(r1[1].serverPayloadJSON, #"{"id":"m2","content":"edited"}"#)
        XCTAssertTrue(r1.allSatisfy { $0.roomSeq == nil })
        XCTAssertNil(try store.maxRoomSeq(roomID: "r1"))
        XCTAssertNil(try store.loadRoomSyncState(roomID: "r1"))
        XCTAssertEqual(try store.loadMessages(roomID: "r2").map(\.id), ["m13"])
    }

    func testUpgradedDatabaseAcceptsSeqRowsMixedWithOldRowsAndKeepsOldOnesOnResave() throws {
        let queue = try makeV4Queue()
        let store = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(dbQueue: queue))
        // 新消息带序号并入同一房间；旧消息（无序号）按原样重写后仍无序号、内容不丢。
        try store.upsertMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(id: "m4", roomID: "r1", senderID: "u2", content: "new 4", timestamp: base.addingTimeInterval(10), roomSeq: 41),
            RedCodeMessageDraft(id: "m5", roomID: "r1", senderID: "u2", content: "new 5", timestamp: base.addingTimeInterval(11), roomSeq: 42),
        ])
        var loaded = try store.loadMessages(roomID: "r1")
        XCTAssertEqual(loaded.map(\.id), ["m1", "m2", "m3", "m4", "m5"])
        XCTAssertEqual(loaded.map(\.roomSeq), [nil, nil, nil, 41, 42])
        XCTAssertEqual(try store.maxRoomSeq(roomID: "r1"), 42)

        try store.saveMessages(roomID: "r1", messages: loaded)
        loaded = try store.loadMessages(roomID: "r1")
        XCTAssertEqual(loaded.count, 5)
        XCTAssertEqual(loaded.first { $0.id == "m2" }?.serverPayloadJSON, #"{"id":"m2","content":"edited"}"#)
        // 其它房间不受影响。
        XCTAssertEqual(try store.loadMessages(roomID: "r2").map(\.id), ["m13"])
    }

    func testUpgradeIsIdempotentAcrossRepeatedOpens() throws {
        let queue = try makeV4Queue()
        _ = try RedCodeDatabase.makeDatabase(dbQueue: queue)
        _ = try RedCodeDatabase.makeDatabase(dbQueue: queue)
        _ = try RedCodeDatabase.makeDatabase(dbQueue: queue)
        try queue.read { db in
            XCTAssertEqual(try count(db, "redCodeMessageRecord"), 4)
            XCTAssertEqual(try count(db, "grdb_migrations"), 9)
        }
    }

    /// 迁移要么整体成功要么回滚：v5 在单个事务内，失败时已有数据与版本记录不变（用冲突的同名索引制造失败）。
    func testFailedUpgradeRollsBackAndKeepsV4Data() throws {
        let queue = try makeV4Queue()
        try queue.write { db in
            try db.execute(sql: "CREATE TABLE redCodeRoomSyncRecord (roomID TEXT PRIMARY KEY)")
        }
        XCTAssertThrowsError(try RedCodeDatabase.makeDatabase(dbQueue: queue))
        try queue.read { db in
            XCTAssertEqual(try count(db, "redCodeMessageRecord"), 4)
            XCTAssertFalse(try db.columns(in: "redCodeMessageRecord").contains { $0.name == "roomSeq" }, "失败的迁移不留半截列")
            XCTAssertEqual(try String.fetchAll(db, sql: "SELECT identifier FROM grdb_migrations ORDER BY identifier").last, v4)
        }
    }

    // MARK: 全新安装

    func testFreshInstallRunsAllMigrationsToLatest() throws {
        let queue = try DatabaseQueue()
        let database = try RedCodeDatabase.makeDatabase(dbQueue: queue)
        try queue.read { db in
            XCTAssertEqual(
                try String.fetchAll(db, sql: "SELECT identifier FROM grdb_migrations ORDER BY identifier"),
                ["v1", "v2-e2ee-blobs", "v3-message-edited", v4, v5, "v6-chat-friend-user-id", "v7-contact-remark", "v8-message-original-text", "v9-chat-mention-unread"]
            )
            XCTAssertTrue(try db.columns(in: "redCodeMessageRecord").contains { $0.name == "roomSeq" })
            XCTAssertTrue(try db.indexes(on: "redCodeMessageRecord").contains { $0.name == "redCodeMessageRecord_roomID_roomSeq" })
            XCTAssertEqual(try count(db, "redCodeRoomSyncRecord"), 0)
        }
        // 直接可用：写入带序号消息与同步状态，读回。
        let store = GRDBMessageCacheStore(database: database)
        try store.upsertMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(id: "a", roomID: "r1", senderID: "u", content: "a", timestamp: base, roomSeq: 7),
        ])
        try store.saveRoomSyncState(RoomSyncState(roomID: "r1", syncedSeq: 7, latestSeq: 9, gapFromSeq: 2, gapToSeq: 5))
        XCTAssertEqual(try store.maxRoomSeq(roomID: "r1"), 7)
        XCTAssertEqual(try store.loadRoomSyncState(roomID: "r1"), RoomSyncState(roomID: "r1", syncedSeq: 7, latestSeq: 9, gapFromSeq: 2, gapToSeq: 5))
    }

    func testFreshInstallThroughFileDatabaseReopens() throws {
        let path = FileManager.default.temporaryDirectory.appendingPathComponent("room-seq-\(UUID().uuidString).sqlite").path
        defer { try? FileManager.default.removeItem(atPath: path) }
        do {
            let queue = try DatabaseQueue(path: path)
            let store = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(dbQueue: queue))
            try store.upsertMessages(roomID: "r1", messages: [
                RedCodeMessageDraft(id: "a", roomID: "r1", senderID: "u", content: "a", timestamp: base, roomSeq: 3),
            ])
            try store.saveRoomSyncState(RoomSyncState(roomID: "r1", syncedSeq: 3))
        }
        let reopened = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(dbQueue: try DatabaseQueue(path: path)))
        XCTAssertEqual(try reopened.loadMessages(roomID: "r1").map(\.roomSeq), [3])
        XCTAssertEqual(try reopened.loadRoomSyncState(roomID: "r1")?.syncedSeq, 3)
    }

    // MARK: 存储行为

    func testUpsertTouchesOnlyGivenRowsAndTrimsOldestToLimit() throws {
        let database = try RedCodeDatabase.makeDatabase(inMemory: true)
        let store = GRDBMessageCacheStore(database: database, policy: MessageCachePolicy(maxMessagesPerRoom: 4))
        func draft(_ n: Int, seq: Int64? = nil, content: String? = nil) -> RedCodeMessageDraft {
            RedCodeMessageDraft(id: "m\(n)", roomID: "r1", senderID: "u", content: content ?? "c\(n)", timestamp: base.addingTimeInterval(Double(n)), roomSeq: seq)
        }
        try store.saveMessages(roomID: "r1", messages: [draft(1, seq: 1), draft(2, seq: 2), draft(3, seq: 3)])
        // 增量：只更新 m2，其余行保持；m9 是新行。
        try store.upsertMessages(roomID: "r1", messages: [draft(2, seq: 2, content: "edited"), draft(9, seq: 9)])
        var loaded = try store.loadMessages(roomID: "r1")
        XCTAssertEqual(loaded.map(\.id), ["m1", "m2", "m3", "m9"])
        XCTAssertEqual(loaded[1].content, "edited")
        // 超限：删最旧的（按序号优先的显示顺序）。
        try store.upsertMessages(roomID: "r1", messages: [draft(10, seq: 10)])
        loaded = try store.loadMessages(roomID: "r1")
        XCTAssertEqual(loaded.map(\.id), ["m2", "m3", "m9", "m10"])
        // 空 / 空白 id 与空房间 ID 被忽略。
        try store.upsertMessages(roomID: "  ", messages: [draft(11)])
        try store.upsertMessages(roomID: "r1", messages: [RedCodeMessageDraft(id: " ", roomID: "r1", senderID: "u", content: "x", timestamp: base)])
        XCTAssertEqual(try store.loadMessages(roomID: "r1").count, 4)
    }

    func testResavingWithoutSeqKeepsSavedSeqAndClearDropsSyncState() throws {
        let store = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        try store.upsertMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(id: "m1", roomID: "r1", senderID: "u", content: "x", timestamp: base, roomSeq: 5),
        ])
        try store.saveRoomSyncState(RoomSyncState(roomID: "r1", syncedSeq: 5))
        // 本地副本（如读状态变化）不带序号地整体重存：沿用已保存的序号。
        try store.saveMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(id: "m1", roomID: "r1", senderID: "u", content: "x", status: "read", timestamp: base),
        ])
        XCTAssertEqual(try store.loadMessages(roomID: "r1").first?.roomSeq, 5)
        XCTAssertEqual(try store.loadMessages(roomID: "r1").first?.status, "read")

        try store.clear(roomID: "r1")
        XCTAssertNil(try store.loadRoomSyncState(roomID: "r1"), "清空房间缓存时同步状态一并清除，避免声称已同步却没有消息")
        try store.saveRoomSyncState(RoomSyncState(roomID: "r2", syncedSeq: 1))
        try store.clearAll()
        XCTAssertNil(try store.loadRoomSyncState(roomID: "r2"))
    }

    func testDisplayOrderPrefersSeqAndKeepsSeqlessMessagesByTimestamp() throws {
        let store = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        // m2 / m3 的时间与序号相反（并发提交的毫秒窗口）；无序号的 old 与 pending 按时间留在原位。
        try store.saveMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(id: "old", roomID: "r1", senderID: "u", content: "o", timestamp: base),
            RedCodeMessageDraft(id: "m2", roomID: "r1", senderID: "u", content: "2", timestamp: base.addingTimeInterval(2.002), roomSeq: 12),
            RedCodeMessageDraft(id: "m3", roomID: "r1", senderID: "u", content: "3", timestamp: base.addingTimeInterval(2.001), roomSeq: 11),
            RedCodeMessageDraft(id: "pending", roomID: "r1", senderID: "u", content: "p", timestamp: base.addingTimeInterval(9)),
        ])
        XCTAssertEqual(try store.loadMessages(roomID: "r1").map(\.id), ["old", "m3", "m2", "pending"])
    }
}

/// v6：会话缓存保存私聊对方用户 ID（冷启动时头像取色与服务端列表一致）。
@MainActor
final class ChatFriendUserIDCacheTests: XCTestCase {
    func testCacheRoundTripsFriendUserIDAndUpsertKeepsItWhenDraftHasNone() throws {
        let database = try RedCodeDatabase.makeDatabase(dbQueue: try DatabaseQueue())
        let store = GRDBChatSummaryCacheStore(database: database)
        try store.saveChats([
            RedCodeChatSummaryDraft(roomID: "r1", roomType: "private", displayName: "A", friendUserID: "u1"),
            RedCodeChatSummaryDraft(roomID: "g1", roomType: "group", displayName: "G"),
        ])
        var loaded = Dictionary(uniqueKeysWithValues: try store.loadChats().map { ($0.roomID, $0.friendUserID) })
        XCTAssertEqual(loaded["r1"] ?? nil, "u1")
        XCTAssertNil(loaded["g1"] ?? nil)

        // 改写点拿不到对方用户 ID 时不清掉已有值；拿得到时更新。
        try store.upsert(RedCodeChatSummaryDraft(roomID: "r1", roomType: "private", displayName: "A2"))
        loaded = Dictionary(uniqueKeysWithValues: try store.loadChats().map { ($0.roomID, $0.friendUserID) })
        XCTAssertEqual(loaded["r1"] ?? nil, "u1")
        try store.upsert(RedCodeChatSummaryDraft(roomID: "r1", roomType: "private", displayName: "A2", friendUserID: "u2"))
        loaded = Dictionary(uniqueKeysWithValues: try store.loadChats().map { ($0.roomID, $0.friendUserID) })
        XCTAssertEqual(loaded["r1"] ?? nil, "u2")
    }
}
