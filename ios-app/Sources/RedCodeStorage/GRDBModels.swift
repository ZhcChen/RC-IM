import Foundation
import GRDB

public struct RedCodeMessageDraft: Equatable, Sendable {
    public let id: String
    public let roomID: String
    public let senderID: String
    public let senderName: String?
    public let content: String
    public let messageType: String
    public let status: String
    public let timestamp: Date
    public let isDeleted: Bool
    public let isPinned: Bool
    public let quotedMessageID: String?
    /// 客户端缓存的附属信息（分片/表态/撤回标记，历史列名沿用 rawPayloadJSON）。
    public let rawPayloadJSON: String?
    /// 服务端 `is_edited` / `edited_at`（迁移 v3 起持久化）。
    public let isEdited: Bool
    public let editedAt: Date?
    /// 服务端返回的原始消息 JSON（迁移 v4 起持久化，FR-051）；本地发送中的消息为 nil。
    public let serverPayloadJSON: String?
    /// 房间内单调序号（017，迁移 v5 起持久化）；旧消息、本地待发消息与旧服务端为 nil。
    public let roomSeq: Int64?
    /// 发送前翻译时发送人自己的原文（迁移 v8 起持久化）；对方消息与旧缓存为 nil。
    public let originalText: String?

    public init(
        id: String,
        roomID: String,
        senderID: String,
        senderName: String? = nil,
        content: String,
        messageType: String = "text",
        status: String = "sent",
        timestamp: Date,
        isDeleted: Bool = false,
        isPinned: Bool = false,
        quotedMessageID: String? = nil,
        rawPayloadJSON: String? = nil,
        isEdited: Bool = false,
        editedAt: Date? = nil,
        serverPayloadJSON: String? = nil,
        roomSeq: Int64? = nil,
        originalText: String? = nil
    ) {
        self.roomSeq = roomSeq
        self.originalText = originalText
        self.id = id
        self.roomID = roomID
        self.senderID = senderID
        self.senderName = senderName
        self.content = content
        self.messageType = messageType
        self.status = status
        self.timestamp = timestamp
        self.isDeleted = isDeleted
        self.isPinned = isPinned
        self.quotedMessageID = quotedMessageID
        self.rawPayloadJSON = rawPayloadJSON
        self.isEdited = isEdited
        self.editedAt = editedAt
        self.serverPayloadJSON = serverPayloadJSON
    }
}

/// SQLite 数据库入口，替代 SwiftData ModelContainer。
///
/// 所有缓存记录通过 GRDB record（Codable + FetchableRecord + PersistableRecord）
/// 读写，主键即业务主键；数据库文件位于 Application Support/RedCodeIM/redcode.sqlite。
public final class RedCodeDatabase: @unchecked Sendable {
    public let dbQueue: DatabaseQueue

    public init(dbQueue: DatabaseQueue) {
        self.dbQueue = dbQueue
    }

    public static func makeDatabase(inMemory: Bool = false) throws -> RedCodeDatabase {
        let dbQueue = try inMemory ? DatabaseQueue() : DatabaseQueue(path: defaultDatabasePath())
        return try makeDatabase(dbQueue: dbQueue)
    }

    /// 对已有 `DatabaseQueue` 补跑全部迁移（升级旧版本数据库；测试用旧 schema 校验迁移）。
    public static func makeDatabase(dbQueue: DatabaseQueue) throws -> RedCodeDatabase {
        try Self.migrator.migrate(dbQueue)
        return RedCodeDatabase(dbQueue: dbQueue)
    }

    /// 全部已注册迁移（只追加，不改已有项；不使用 `eraseDatabaseOnSchemaChange`）。测试用 `@testable` 按版本迁移构造旧版本数据库。
    static var migrator: DatabaseMigrator {
        var migrator = DatabaseMigrator()
        migrator.registerMigration("v1") { db in
            try db.create(table: RedCodeChatRecord.databaseTableName) { table in
                table.column("roomID", .text).primaryKey()
                table.column("roomType", .text).notNull()
                table.column("displayName", .text).notNull()
                table.column("avatarURL", .text)
                table.column("avatarObjectKey", .text)
                table.column("lastMessageID", .text)
                table.column("lastMessagePreview", .text)
                table.column("lastMessageAt", .datetime)
                table.column("unreadCount", .integer).notNull()
                table.column("isPinned", .boolean).notNull()
                table.column("isMuted", .boolean).notNull()
                table.column("updatedAt", .datetime).notNull()
            }
            try db.create(table: RedCodeMessageRecord.databaseTableName) { table in
                table.column("id", .text).primaryKey()
                table.column("roomID", .text).notNull()
                table.column("senderID", .text).notNull()
                table.column("senderName", .text)
                table.column("content", .text).notNull()
                table.column("messageType", .text).notNull()
                table.column("status", .text).notNull()
                table.column("timestamp", .datetime).notNull()
                table.column("messageIsDeleted", .boolean).notNull()
                table.column("isPinned", .boolean).notNull()
                table.column("quotedMessageID", .text)
                table.column("rawPayloadJSON", .text)
            }
            try db.create(table: RedCodeContactRecord.databaseTableName) { table in
                table.column("userID", .text).primaryKey()
                table.column("username", .text).notNull()
                table.column("nickname", .text)
                table.column("avatarURL", .text)
                table.column("avatarObjectKey", .text)
                table.column("friendshipStatus", .text).notNull()
                table.column("updatedAt", .datetime).notNull()
            }
            try db.create(table: RedCodeGroupRecord.databaseTableName) { table in
                table.column("roomID", .text).primaryKey()
                table.column("name", .text).notNull()
                table.column("ownerID", .text)
                table.column("currentUserRole", .text)
                table.column("memberCount", .integer).notNull()
                table.column("avatarURL", .text)
                table.column("avatarObjectKey", .text)
                table.column("updatedAt", .datetime).notNull()
            }
            try db.create(table: RedCodeAppConfigRecord.databaseTableName) { table in
                table.column("key", .text).primaryKey()
                table.column("valueJSON", .text).notNull()
                table.column("updatedAt", .datetime).notNull()
            }
            try db.create(table: E2eeEncryptedStateRecord.databaseTableName) { table in
                table.column("accountID", .text).primaryKey()
                table.column("version", .integer).notNull()
                table.column("nonce", .blob).notNull()
                table.column("ciphertext", .blob).notNull()
            }
        }
        migrator.registerMigration("v2-e2ee-blobs") { db in
            try db.create(table: E2eeEncryptedBlobRecord.databaseTableName) { table in
                table.column("accountID", .text).notNull()
                table.column("blobKey", .text).notNull()
                table.column("version", .integer).notNull()
                table.column("nonce", .blob).notNull()
                table.column("ciphertext", .blob).notNull()
                table.primaryKey(["accountID", "blobKey"])
            }
        }
        // v3：消息“已编辑”标记持久化。ADD COLUMN 带默认值，旧消息行保持未编辑，不重建表、不丢数据。
        migrator.registerMigration("v3-message-edited") { db in
            try db.alter(table: RedCodeMessageRecord.databaseTableName) { table in
                table.add(column: "isEdited", .boolean).notNull().defaults(to: false)
                table.add(column: "editedAt", .datetime)
            }
        }
        // v4：保存服务端原始消息 JSON（FR-051），升级后可重新渲染旧版本不认识的内容。
        // 只 ADD COLUMN（可空），旧消息行为 NULL，不重建表、不丢数据。
        migrator.registerMigration("v4-message-server-payload") { db in
            try db.alter(table: RedCodeMessageRecord.databaseTableName) { table in
                table.add(column: "serverPayloadJSON", .text)
            }
        }
        // v5：房间内单调序号（017）。只追加：消息表加可空 `roomSeq`（旧消息为 NULL，按旧逻辑排序与补拉）、
        // `(roomID, roomSeq)` 索引；新增每房间同步状态表（连续已同步序号与缺口边界）。不重建表、不丢数据。
        migrator.registerMigration("v5-message-room-seq") { db in
            try db.alter(table: RedCodeMessageRecord.databaseTableName) { table in
                table.add(column: "roomSeq", .integer)
            }
            try db.create(
                index: "redCodeMessageRecord_roomID_roomSeq",
                on: RedCodeMessageRecord.databaseTableName,
                columns: ["roomID", "roomSeq"]
            )
            try db.create(table: RedCodeRoomSyncRecord.databaseTableName) { table in
                table.column("roomID", .text).primaryKey()
                table.column("syncedSeq", .integer).notNull()
                table.column("latestSeq", .integer)
                table.column("gapFromSeq", .integer)
                table.column("gapToSeq", .integer)
                table.column("updatedAt", .datetime).notNull()
            }
        }
        // v6：会话缓存加可空 `friendUserID`（私聊对方用户 ID）。缺它时冷启动的会话行只能按房间 ID 取头像底色，
        // 等服务端列表回来又换成按用户 ID 取色（头像先一个颜色、随后变色）。只追加列，旧行为 NULL。
        migrator.registerMigration("v6-chat-friend-user-id") { db in
            guard try db.tableExists(RedCodeChatRecord.databaseTableName) else { return }
            try db.alter(table: RedCodeChatRecord.databaseTableName) { table in
                table.add(column: "friendUserID", .text)
            }
        }
        // v7：联系人缓存加可空 `remark`（好友备注）。此前缓存只存一个 nickname（实为备注或昵称的展示名），
        // 冷启动恢复后丢失备注。只追加列，旧行为 NULL（旧行 nickname 可能是旧展示名，照原样读取，待远端刷新后纠正）。
        migrator.registerMigration("v7-contact-remark") { db in
            guard try db.tableExists(RedCodeContactRecord.databaseTableName) else { return }
            try db.alter(table: RedCodeContactRecord.databaseTableName) { table in
                table.add(column: "remark", .text)
            }
        }
        // v8：消息缓存加可空 `originalText`（发送前翻译时发送人自己的原文）。只追加列，旧行为 NULL，不重建表。
        migrator.registerMigration("v8-message-original-text") { db in
            try db.alter(table: RedCodeMessageRecord.databaseTableName) { table in
                table.add(column: "originalText", .text)
            }
        }
        // v9：会话缓存加 024 @ 提及两列（未读 @ 数，默认 0；最早一条未读 @ 的消息 ID，可空）。只追加列，旧行为 0 / NULL。
        migrator.registerMigration("v9-chat-mention-unread") { db in
            guard try db.tableExists(RedCodeChatRecord.databaseTableName) else { return }
            try db.alter(table: RedCodeChatRecord.databaseTableName) { table in
                table.add(column: "unreadMentionCount", .integer).notNull().defaults(to: 0)
                table.add(column: "firstUnreadMentionMessageID", .text)
            }
        }
        return migrator
    }

    private static func defaultDatabasePath() -> String {
        let baseURL = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
            ?? FileManager.default.temporaryDirectory
        let directory = baseURL.appendingPathComponent("RedCodeIM", isDirectory: true)
        try? FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        return directory.appendingPathComponent("redcode.sqlite").path
    }
}

public struct RedCodeChatRecord: Codable, Equatable, FetchableRecord, PersistableRecord {
    public static let databaseTableName = "redCodeChatRecord"

    public var roomID: String
    public var roomType: String
    public var displayName: String
    public var avatarURL: String?
    public var avatarObjectKey: String?
    public var lastMessageID: String?
    public var lastMessagePreview: String?
    public var lastMessageAt: Date?
    public var unreadCount: Int
    public var isPinned: Bool
    public var isMuted: Bool
    public var updatedAt: Date
    public var friendUserID: String?
    public var unreadMentionCount: Int
    public var firstUnreadMentionMessageID: String?

    public init(
        roomID: String,
        roomType: String,
        displayName: String,
        avatarURL: String? = nil,
        avatarObjectKey: String? = nil,
        lastMessageID: String? = nil,
        lastMessagePreview: String? = nil,
        lastMessageAt: Date? = nil,
        unreadCount: Int = 0,
        isPinned: Bool = false,
        isMuted: Bool = false,
        updatedAt: Date = Date(),
        friendUserID: String? = nil,
        unreadMentionCount: Int = 0,
        firstUnreadMentionMessageID: String? = nil
    ) {
        self.roomID = roomID
        self.roomType = roomType
        self.displayName = displayName
        self.avatarURL = avatarURL
        self.avatarObjectKey = avatarObjectKey
        self.lastMessageID = lastMessageID
        self.lastMessagePreview = lastMessagePreview
        self.lastMessageAt = lastMessageAt
        self.unreadCount = unreadCount
        self.isPinned = isPinned
        self.isMuted = isMuted
        self.updatedAt = updatedAt
        self.friendUserID = friendUserID
        self.unreadMentionCount = unreadMentionCount
        self.firstUnreadMentionMessageID = firstUnreadMentionMessageID
    }
}

public struct RedCodeMessageRecord: Codable, Equatable, FetchableRecord, PersistableRecord {
    public static let databaseTableName = "redCodeMessageRecord"

    public var id: String
    public var roomID: String
    public var senderID: String
    public var senderName: String?
    public var content: String
    public var messageType: String
    public var status: String
    public var timestamp: Date
    public var messageIsDeleted: Bool
    public var isPinned: Bool
    public var quotedMessageID: String?
    public var rawPayloadJSON: String?
    public var isEdited: Bool
    public var editedAt: Date?
    public var serverPayloadJSON: String?
    public var roomSeq: Int64?
    public var originalText: String?

    public init(
        id: String,
        roomID: String,
        senderID: String,
        senderName: String? = nil,
        content: String,
        messageType: String = "text",
        status: String = "sent",
        timestamp: Date,
        isDeleted: Bool = false,
        isPinned: Bool = false,
        quotedMessageID: String? = nil,
        rawPayloadJSON: String? = nil,
        isEdited: Bool = false,
        editedAt: Date? = nil,
        serverPayloadJSON: String? = nil,
        roomSeq: Int64? = nil,
        originalText: String? = nil
    ) {
        self.roomSeq = roomSeq
        self.originalText = originalText
        self.id = id
        self.roomID = roomID
        self.senderID = senderID
        self.senderName = senderName
        self.content = content
        self.messageType = messageType
        self.status = status
        self.timestamp = timestamp
        self.messageIsDeleted = isDeleted
        self.isPinned = isPinned
        self.quotedMessageID = quotedMessageID
        self.rawPayloadJSON = rawPayloadJSON
        self.isEdited = isEdited
        self.editedAt = editedAt
        self.serverPayloadJSON = serverPayloadJSON
    }

    public init(draft: RedCodeMessageDraft, roomID: String) {
        self.init(
            id: draft.id,
            roomID: roomID,
            senderID: draft.senderID,
            senderName: draft.senderName,
            content: draft.content,
            messageType: draft.messageType,
            status: draft.status,
            timestamp: draft.timestamp,
            isDeleted: draft.isDeleted,
            isPinned: draft.isPinned,
            quotedMessageID: draft.quotedMessageID,
            rawPayloadJSON: draft.rawPayloadJSON,
            isEdited: draft.isEdited,
            editedAt: draft.editedAt,
            serverPayloadJSON: draft.serverPayloadJSON,
            roomSeq: draft.roomSeq,
            originalText: draft.originalText
        )
    }

    public func toDraft() -> RedCodeMessageDraft {
        RedCodeMessageDraft(
            id: id,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: content,
            messageType: messageType,
            status: status,
            timestamp: timestamp,
            isDeleted: messageIsDeleted,
            isPinned: isPinned,
            quotedMessageID: quotedMessageID,
            rawPayloadJSON: rawPayloadJSON,
            isEdited: isEdited,
            editedAt: editedAt,
            serverPayloadJSON: serverPayloadJSON,
            roomSeq: roomSeq,
            originalText: originalText
        )
    }
}

/// 每房间的序号同步状态（017，迁移 v5）：连续已同步序号 `syncedSeq`（该序号及之前本地已无空洞）、
/// 已知的房间最大序号 `latestSeq`，以及积压过多时记录的缺口边界 `(gapFromSeq, gapToSeq)`（开区间，其间的消息待上滑补回）。
public struct RedCodeRoomSyncRecord: Codable, Equatable, FetchableRecord, PersistableRecord {
    public static let databaseTableName = "redCodeRoomSyncRecord"

    public var roomID: String
    public var syncedSeq: Int64
    public var latestSeq: Int64?
    public var gapFromSeq: Int64?
    public var gapToSeq: Int64?
    public var updatedAt: Date

    public init(
        roomID: String,
        syncedSeq: Int64,
        latestSeq: Int64? = nil,
        gapFromSeq: Int64? = nil,
        gapToSeq: Int64? = nil,
        updatedAt: Date = Date()
    ) {
        self.roomID = roomID
        self.syncedSeq = syncedSeq
        self.latestSeq = latestSeq
        self.gapFromSeq = gapFromSeq
        self.gapToSeq = gapToSeq
        self.updatedAt = updatedAt
    }
}

public struct RedCodeContactRecord: Codable, Equatable, FetchableRecord, PersistableRecord {
    public static let databaseTableName = "redCodeContactRecord"

    public var userID: String
    public var username: String
    public var nickname: String?
    public var avatarURL: String?
    public var avatarObjectKey: String?
    public var friendshipStatus: String
    public var updatedAt: Date
    public var remark: String?

    public init(
        userID: String,
        username: String,
        nickname: String? = nil,
        avatarURL: String? = nil,
        avatarObjectKey: String? = nil,
        friendshipStatus: String = "accepted",
        updatedAt: Date = Date(),
        remark: String? = nil
    ) {
        self.userID = userID
        self.username = username
        self.nickname = nickname
        self.avatarURL = avatarURL
        self.avatarObjectKey = avatarObjectKey
        self.friendshipStatus = friendshipStatus
        self.updatedAt = updatedAt
        self.remark = remark
    }
}

public struct RedCodeGroupRecord: Codable, Equatable, FetchableRecord, PersistableRecord {
    public static let databaseTableName = "redCodeGroupRecord"

    public var roomID: String
    public var name: String
    public var ownerID: String?
    public var currentUserRole: String?
    public var memberCount: Int
    public var avatarURL: String?
    public var avatarObjectKey: String?
    public var updatedAt: Date

    public init(
        roomID: String,
        name: String,
        ownerID: String? = nil,
        currentUserRole: String? = nil,
        memberCount: Int = 0,
        avatarURL: String? = nil,
        avatarObjectKey: String? = nil,
        updatedAt: Date = Date()
    ) {
        self.roomID = roomID
        self.name = name
        self.ownerID = ownerID
        self.currentUserRole = currentUserRole
        self.memberCount = memberCount
        self.avatarURL = avatarURL
        self.avatarObjectKey = avatarObjectKey
        self.updatedAt = updatedAt
    }
}

public struct RedCodeAppConfigRecord: Codable, Equatable, FetchableRecord, PersistableRecord {
    public static let databaseTableName = "redCodeAppConfigRecord"

    public var key: String
    public var valueJSON: String
    public var updatedAt: Date

    public init(
        key: String,
        valueJSON: String,
        updatedAt: Date = Date()
    ) {
        self.key = key
        self.valueJSON = valueJSON
        self.updatedAt = updatedAt
    }
}
