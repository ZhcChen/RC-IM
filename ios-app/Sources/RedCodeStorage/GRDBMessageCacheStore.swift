import Foundation
import GRDB
import RedCodeCore

/// 每房间的序号同步状态（017）：见 `RedCodeRoomSyncRecord`。
public struct RoomSyncState: Equatable, Sendable {
    public var roomID: String
    /// 连续已同步序号：该序号及之前本地没有空洞（含本人不可见的合法空号）。
    public var syncedSeq: Int64
    /// 已知的房间最大序号（会话列表 `latest_seq` 或 `sync` 响应）。
    public var latestSeq: Int64?
    /// 积压过多时记录的缺口边界（开区间 `(gapFromSeq, gapToSeq)`）：其间的消息上滑时补回。
    public var gapFromSeq: Int64?
    public var gapToSeq: Int64?

    public init(roomID: String, syncedSeq: Int64, latestSeq: Int64? = nil, gapFromSeq: Int64? = nil, gapToSeq: Int64? = nil) {
        self.roomID = roomID
        self.syncedSeq = syncedSeq
        self.latestSeq = latestSeq
        self.gapFromSeq = gapFromSeq
        self.gapToSeq = gapToSeq
    }

    public var hasGap: Bool { gapFromSeq != nil && gapToSeq != nil }
}

@MainActor
public protocol MessageCacheStore: AnyObject {
    func listRoomIDs() throws -> [String]
    func loadMessages(roomID: String) throws -> [RedCodeMessageDraft]
    func saveMessages(roomID: String, messages: [RedCodeMessageDraft]) throws
    /// 增量写入：按 id 插入或更新给定的消息，不动房间里的其它行；超过上限时删最旧的（017）。
    func upsertMessages(roomID: String, messages: [RedCodeMessageDraft]) throws
    /// 本地缓存里该房间最大的 `room_seq`；没有带序号的消息时为 nil。
    func maxRoomSeq(roomID: String) throws -> Int64?
    func loadRoomSyncState(roomID: String) throws -> RoomSyncState?
    func saveRoomSyncState(_ state: RoomSyncState) throws
    /// 删除指定 id 的消息（补拉并入服务端消息后移除被替换的本地待发行，017）。
    func deleteMessages(roomID: String, ids: [String]) throws
    /// 同一事务内增量写入并删除指定 id（补拉并入服务端消息的同时移除被替换的本地待发行，017）。
    func upsertAndDeleteMessages(roomID: String, upserts: [RedCodeMessageDraft], deletingIDs: [String]) throws
    func clear(roomID: String) throws
    func clearAll() throws
    /// 缓存被清空时通知（参数为房间 ID，`nil` 表示全部）：进程内的序号状态据此作废（017）。
    func observeClears(_ handler: @escaping @MainActor (String?) -> Void)
}

public extension MessageCacheStore {
    func upsertMessages(roomID: String, messages: [RedCodeMessageDraft]) throws {
        var byID = Dictionary(uniqueKeysWithValues: try loadMessages(roomID: roomID).map { ($0.id, $0) })
        for draft in messages { byID[draft.id] = draft }
        try saveMessages(roomID: roomID, messages: Array(byID.values))
    }

    func maxRoomSeq(roomID: String) throws -> Int64? {
        try loadMessages(roomID: roomID).compactMap(\.roomSeq).max()
    }

    func deleteMessages(roomID: String, ids: [String]) throws {
        let drop = Set(ids)
        guard !drop.isEmpty else { return }
        try saveMessages(roomID: roomID, messages: try loadMessages(roomID: roomID).filter { !drop.contains($0.id) })
    }

    func upsertAndDeleteMessages(roomID: String, upserts: [RedCodeMessageDraft], deletingIDs: [String]) throws {
        try upsertMessages(roomID: roomID, messages: upserts)
        try deleteMessages(roomID: roomID, ids: deletingIDs)
    }

    func observeClears(_ handler: @escaping @MainActor (String?) -> Void) {}

    func loadRoomSyncState(roomID: String) throws -> RoomSyncState? { nil }
    func saveRoomSyncState(_ state: RoomSyncState) throws {}
}

extension RedCodeMessageDraft {
    /// 缓存裁剪与读取用的顺序：有序号的按序号，其余按时间（017 D6）。
    static func roomOrdered(_ drafts: [RedCodeMessageDraft]) -> [RedCodeMessageDraft] {
        RoomSeqOrdering.sorted(drafts, timestamp: \.timestamp, id: \.id, seq: \.roomSeq)
    }
}

@MainActor
public final class GRDBMessageCacheStore: MessageCacheStore {
    private let database: RedCodeDatabase
    private let policy: MessageCachePolicy
    private var clearObservers: [@MainActor (String?) -> Void] = []

    public init(
        database: RedCodeDatabase,
        policy: MessageCachePolicy = MessageCachePolicy()
    ) {
        self.database = database
        self.policy = policy
    }

    public func listRoomIDs() throws -> [String] {
        try database.dbQueue.read { db in
            try String.fetchAll(
                db,
                sql: "SELECT DISTINCT roomID FROM \(RedCodeMessageRecord.databaseTableName) ORDER BY roomID ASC"
            )
        }
    }

    public func loadMessages(roomID: String) throws -> [RedCodeMessageDraft] {
        let roomID = normalizedRoomID(roomID)
        guard !roomID.isEmpty else {
            return []
        }

        return try database.dbQueue.read { db in
            let drafts = try RedCodeMessageRecord
                .filter(Column("roomID") == roomID)
                .order(Column("timestamp").asc)
                .fetchAll(db)
                .map { $0.toDraft() }
            return RedCodeMessageDraft.roomOrdered(drafts)
        }
    }

    public func saveMessages(roomID: String, messages: [RedCodeMessageDraft]) throws {
        let roomID = normalizedRoomID(roomID)
        guard !roomID.isEmpty else {
            return
        }

        let trimmed = RedCodeMessageDraft.roomOrdered(
            messages.filter { !$0.id.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty }
        ).suffix(policy.maxMessagesPerRoom)

        try database.dbQueue.write { db in
            // 整房间替换语义：删掉不在本轮里的行，其余按 id 覆盖写入（同一事务）。
            let keepIDs = Set(trimmed.map(\.id))
            let saved = try Self.savedExtras(db, roomID: roomID)
            for id in saved.allIDs where !keepIDs.contains(id) {
                try db.execute(sql: "DELETE FROM \(RedCodeMessageRecord.databaseTableName) WHERE id = ?", arguments: [id])
            }
            for draft in trimmed {
                try Self.writeRecord(db, draft: draft, roomID: roomID, saved: saved)
            }
        }
    }

    public func upsertMessages(roomID: String, messages: [RedCodeMessageDraft]) throws {
        try upsertAndDeleteMessages(roomID: roomID, upserts: messages, deletingIDs: [])
    }

    public func upsertAndDeleteMessages(roomID: String, upserts messages: [RedCodeMessageDraft], deletingIDs: [String]) throws {
        let roomID = normalizedRoomID(roomID)
        guard !roomID.isEmpty else {
            return
        }
        let incoming = messages.filter { !$0.id.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty }
        guard !incoming.isEmpty || !deletingIDs.isEmpty else {
            return
        }
        try database.dbQueue.write { db in
            if !incoming.isEmpty {
                let saved = try Self.savedExtras(db, roomID: roomID)
                for draft in incoming {
                    try Self.writeRecord(db, draft: draft, roomID: roomID, saved: saved)
                }
                // 超过上限：按显示顺序删最旧的。
                let count = try Int.fetchOne(
                    db,
                    sql: "SELECT COUNT(*) FROM \(RedCodeMessageRecord.databaseTableName) WHERE roomID = ?",
                    arguments: [roomID]
                ) ?? 0
                if count > policy.maxMessagesPerRoom {
                    let all = try RedCodeMessageRecord.filter(Column("roomID") == roomID).fetchAll(db).map { $0.toDraft() }
                    let ordered = RedCodeMessageDraft.roomOrdered(all)
                    for draft in ordered.prefix(count - policy.maxMessagesPerRoom) {
                        try db.execute(
                            sql: "DELETE FROM \(RedCodeMessageRecord.databaseTableName) WHERE id = ?",
                            arguments: [draft.id]
                        )
                    }
                }
            }
            for id in deletingIDs {
                try db.execute(
                    sql: "DELETE FROM \(RedCodeMessageRecord.databaseTableName) WHERE roomID = ? AND id = ?",
                    arguments: [roomID, id]
                )
            }
        }
    }

    public func observeClears(_ handler: @escaping @MainActor (String?) -> Void) {
        clearObservers.append(handler)
    }

    public func deleteMessages(roomID: String, ids: [String]) throws {
        let roomID = normalizedRoomID(roomID)
        guard !roomID.isEmpty, !ids.isEmpty else {
            return
        }
        try database.dbQueue.write { db in
            for id in ids {
                try db.execute(
                    sql: "DELETE FROM \(RedCodeMessageRecord.databaseTableName) WHERE roomID = ? AND id = ?",
                    arguments: [roomID, id]
                )
            }
        }
    }

    public func maxRoomSeq(roomID: String) throws -> Int64? {
        let roomID = normalizedRoomID(roomID)
        guard !roomID.isEmpty else {
            return nil
        }
        return try database.dbQueue.read { db in
            try Int64.fetchOne(
                db,
                sql: "SELECT MAX(roomSeq) FROM \(RedCodeMessageRecord.databaseTableName) WHERE roomID = ?",
                arguments: [roomID]
            )
        }
    }

    public func loadRoomSyncState(roomID: String) throws -> RoomSyncState? {
        let roomID = normalizedRoomID(roomID)
        guard !roomID.isEmpty else {
            return nil
        }
        return try database.dbQueue.read { db in
            try RedCodeRoomSyncRecord.fetchOne(db, key: roomID).map {
                RoomSyncState(
                    roomID: $0.roomID,
                    syncedSeq: $0.syncedSeq,
                    latestSeq: $0.latestSeq,
                    gapFromSeq: $0.gapFromSeq,
                    gapToSeq: $0.gapToSeq
                )
            }
        }
    }

    public func saveRoomSyncState(_ state: RoomSyncState) throws {
        let roomID = normalizedRoomID(state.roomID)
        guard !roomID.isEmpty else {
            return
        }
        try database.dbQueue.write { db in
            try RedCodeRoomSyncRecord(
                roomID: roomID,
                syncedSeq: state.syncedSeq,
                latestSeq: state.latestSeq,
                gapFromSeq: state.gapFromSeq,
                gapToSeq: state.gapToSeq
            ).save(db)
        }
    }

    /// 本轮写入未携带的字段沿用已保存的值：服务端原始 JSON（FR-051）与房间序号（017）。
    private struct SavedExtras {
        var allIDs: [String] = []
        var payloads: [String: String] = [:]
        var seqs: [String: Int64] = [:]
    }

    private static func savedExtras(_ db: Database, roomID: String) throws -> SavedExtras {
        var saved = SavedExtras()
        let rows = try Row.fetchAll(
            db,
            sql: "SELECT id, serverPayloadJSON, roomSeq FROM \(RedCodeMessageRecord.databaseTableName) WHERE roomID = ?",
            arguments: [roomID]
        )
        for row in rows {
            guard let id: String = row["id"] else { continue }
            saved.allIDs.append(id)
            if let payload: String = row["serverPayloadJSON"] { saved.payloads[id] = payload }
            if let seq: Int64 = row["roomSeq"] { saved.seqs[id] = seq }
        }
        return saved
    }

    private static func writeRecord(_ db: Database, draft: RedCodeMessageDraft, roomID: String, saved: SavedExtras) throws {
        var record = RedCodeMessageRecord(draft: draft, roomID: roomID)
        if record.serverPayloadJSON == nil { record.serverPayloadJSON = saved.payloads[draft.id] }
        if record.roomSeq == nil { record.roomSeq = saved.seqs[draft.id] }
        try record.save(db)
    }

    public func clear(roomID: String) throws {
        let roomID = normalizedRoomID(roomID)
        guard !roomID.isEmpty else {
            return
        }

        try database.dbQueue.write { db in
            _ = try RedCodeMessageRecord.filter(Column("roomID") == roomID).deleteAll(db)
            _ = try RedCodeRoomSyncRecord.deleteOne(db, key: roomID)
        }
        for handler in clearObservers { handler(roomID) }
    }

    public func clearAll() throws {
        try database.dbQueue.write { db in
            try RedCodeMessageRecord.deleteAll(db)
            try RedCodeRoomSyncRecord.deleteAll(db)
        }
        for handler in clearObservers { handler(nil) }
    }

    private func normalizedRoomID(_ roomID: String) -> String {
        roomID.trimmingCharacters(in: .whitespacesAndNewlines)
    }
}
