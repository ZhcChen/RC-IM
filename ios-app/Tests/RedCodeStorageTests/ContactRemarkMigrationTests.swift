import XCTest
import GRDB

@testable import RedCodeStorage

/// 迁移 `v7-contact-remark`：联系人缓存表加可空 `remark`；旧行保留且 remark 为 NULL，新增后往返一致。
@MainActor
final class ContactRemarkMigrationTests: XCTestCase {
    private let v6 = "v6-chat-friend-user-id"
    private let base = Date(timeIntervalSince1970: 1_800_000_000)

    func testMigrationAddsRemarkColumnAndKeepsLegacyRows() throws {
        let queue = try DatabaseQueue()
        try RedCodeDatabase.migrator.migrate(queue, upTo: v6)
        try queue.write { db in
            XCTAssertFalse(try db.columns(in: RedCodeContactRecord.databaseTableName).map(\.name).contains("remark"))
            try db.execute(
                sql: "INSERT INTO redCodeContactRecord (userID, username, nickname, friendshipStatus, updatedAt) VALUES ('u9', 'bob', '老王', 'accepted', ?)",
                arguments: [base]
            )
        }
        try RedCodeDatabase.migrator.migrate(queue)
        try queue.read { db in
            XCTAssertTrue(try db.columns(in: RedCodeContactRecord.databaseTableName).map(\.name).contains("remark"))
            let record = try XCTUnwrap(RedCodeContactRecord.fetchOne(db, key: "u9"))
            XCTAssertEqual(record.nickname, "老王")
            XCTAssertNil(record.remark)
            let applied = try String.fetchAll(db, sql: "SELECT identifier FROM grdb_migrations ORDER BY identifier")
            XCTAssertTrue(applied.contains("v7-contact-remark"))
        }
    }

    func testStoreRoundTripPersistsRemarkAndUpsertUpdatesIt() throws {
        let store = GRDBContactCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        try store.saveContacts([
            RedCodeContactDraft(userID: "u1", username: "bob", nickname: "Bob", updatedAt: base, remark: "老王"),
        ])
        var loaded = try XCTUnwrap(store.loadContacts().first)
        XCTAssertEqual(loaded.nickname, "Bob")
        XCTAssertEqual(loaded.remark, "老王")
        XCTAssertEqual(loaded.displayName, "老王")

        try store.upsert(RedCodeContactDraft(userID: "u1", username: "bob", nickname: "Bob", updatedAt: base, remark: nil))
        loaded = try XCTUnwrap(store.loadContacts().first)
        XCTAssertNil(loaded.remark)
        XCTAssertEqual(loaded.displayName, "Bob")
    }
}
