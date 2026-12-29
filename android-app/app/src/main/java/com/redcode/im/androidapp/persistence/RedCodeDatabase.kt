package com.redcode.im.androidapp.persistence

import androidx.room.Database
import androidx.room.RoomDatabase
import androidx.room.migration.Migration
import androidx.sqlite.db.SupportSQLiteDatabase

@Database(
    entities = [
        ChatSummaryEntity::class,
        ChatMessageEntity::class,
        ContactEntity::class,
        RoomInfoEntity::class,
        RoomMemberEntity::class,
        GroupSettingsEntity::class,
        E2eeStateEntity::class,
        E2eeBlobEntity::class,
        RoomSyncStateEntity::class,
    ],
    version = 20,
    exportSchema = false,
)
abstract class RedCodeDatabase : RoomDatabase() {
    abstract fun chatDao(): ChatDao

    abstract fun contactDao(): ContactDao

    abstract fun roomDao(): RoomDao

    abstract fun e2eeStateDao(): E2eeStateDao

    abstract fun e2eeBlobDao(): E2eeBlobDao
}

val MIGRATION_1_2 =
    object : Migration(1, 2) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN isDeleted INTEGER NOT NULL DEFAULT 0")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN isPinned INTEGER NOT NULL DEFAULT 0")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN pinnedAtMillis INTEGER")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN pinnedBy TEXT")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN reactionsJson TEXT NOT NULL DEFAULT '[]'")
        }
    }

val MIGRATION_2_3 =
    object : Migration(2, 3) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN quotedMessageId TEXT")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN quotedRoomId TEXT")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN quotedSenderId TEXT")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN quotedSenderName TEXT")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN quotedText TEXT")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN quotedCreatedAtMillis INTEGER")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN quotedIsDeleted INTEGER NOT NULL DEFAULT 0")
        }
    }

val MIGRATION_3_4 =
    object : Migration(3, 4) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL(
                """
                CREATE TABLE IF NOT EXISTS rooms_cache (
                    id TEXT NOT NULL PRIMARY KEY,
                    name TEXT NOT NULL,
                    roomType TEXT NOT NULL,
                    description TEXT,
                    avatarUrl TEXT,
                    ownerId TEXT,
                    createdAtMillis INTEGER,
                    updatedAtMillis INTEGER
                )
                """.trimIndent(),
            )
            db.execSQL("CREATE INDEX IF NOT EXISTS index_rooms_cache_name ON rooms_cache(name)")
            db.execSQL("CREATE INDEX IF NOT EXISTS index_rooms_cache_roomType ON rooms_cache(roomType)")
            db.execSQL(
                """
                CREATE TABLE IF NOT EXISTS room_members_cache (
                    roomId TEXT NOT NULL,
                    userId TEXT NOT NULL,
                    username TEXT NOT NULL,
                    nickname TEXT,
                    avatarUrl TEXT,
                    role TEXT NOT NULL,
                    joinedAtMillis INTEGER,
                    PRIMARY KEY(roomId, userId)
                )
                """.trimIndent(),
            )
            db.execSQL("CREATE INDEX IF NOT EXISTS index_room_members_cache_roomId ON room_members_cache(roomId)")
            db.execSQL("CREATE INDEX IF NOT EXISTS index_room_members_cache_userId ON room_members_cache(userId)")
            db.execSQL("CREATE INDEX IF NOT EXISTS index_room_members_cache_role ON room_members_cache(role)")
            db.execSQL(
                """
                CREATE TABLE IF NOT EXISTS group_settings_cache (
                    roomId TEXT NOT NULL PRIMARY KEY,
                    joinApprovalRequired INTEGER NOT NULL,
                    memberCanInvite INTEGER NOT NULL,
                    memberCanAddFriends INTEGER NOT NULL,
                    requireAdminToAddFriends INTEGER NOT NULL,
                    maxMembers INTEGER NOT NULL,
                    globalMuteEnabled INTEGER NOT NULL,
                    globalMuteUntilMillis INTEGER,
                    globalMuteReason TEXT,
                    globalMuteSetBy TEXT,
                    myIsMuted INTEGER NOT NULL,
                    myMuteReason TEXT,
                    myMutedAtMillis INTEGER,
                    myMuteUntilMillis INTEGER
                )
                """.trimIndent(),
            )
        }
    }

val MIGRATION_4_5 =
    object : Migration(4, 5) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN partsJson TEXT NOT NULL DEFAULT '[]'")
        }
    }

val MIGRATION_5_6 =
    object : Migration(5, 6) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN avatarUrl TEXT")
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN avatarObjectKey TEXT")
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN friendUserId TEXT")
            db.execSQL("ALTER TABLE contacts ADD COLUMN avatarObjectKey TEXT")
            db.execSQL("ALTER TABLE rooms_cache ADD COLUMN avatarObjectKey TEXT")
            db.execSQL("ALTER TABLE room_members_cache ADD COLUMN avatarObjectKey TEXT")
        }
    }

val MIGRATION_6_7 =
    object : Migration(6, 7) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL(
                """
                CREATE TABLE IF NOT EXISTS e2ee_states (
                    accountId TEXT NOT NULL PRIMARY KEY,
                    version INTEGER NOT NULL,
                    nonce BLOB NOT NULL,
                    ciphertext BLOB NOT NULL
                )
                """.trimIndent(),
            )
        }
    }

val MIGRATION_7_8 =
    object : Migration(7, 8) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL(
                """
                CREATE TABLE IF NOT EXISTS e2ee_blobs (
                    accountId TEXT NOT NULL,
                    blobKey TEXT NOT NULL,
                    version INTEGER NOT NULL,
                    nonce BLOB NOT NULL,
                    ciphertext BLOB NOT NULL,
                    PRIMARY KEY(accountId, blobKey)
                )
                """.trimIndent(),
            )
        }
    }

val MIGRATION_8_9 =
    object : Migration(8, 9) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN isEdited INTEGER NOT NULL DEFAULT 0")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN editedAtMillis INTEGER")
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN notificationMode TEXT NOT NULL DEFAULT '0'")
        }
    }

val MIGRATION_9_10 =
    object : Migration(9, 10) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE group_settings_cache ADD COLUMN memberCanPinMessages INTEGER NOT NULL DEFAULT 0")
        }
    }

val MIGRATION_10_11 =
    object : Migration(10, 11) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE group_settings_cache ADD COLUMN inviteRequiresApproval INTEGER NOT NULL DEFAULT 0")
            db.execSQL("ALTER TABLE group_settings_cache ADD COLUMN memberCanCreatePolls INTEGER NOT NULL DEFAULT 0")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN recalledByAdmin INTEGER NOT NULL DEFAULT 0")
        }
    }

val MIGRATION_11_12 =
    object : Migration(11, 12) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE group_settings_cache ADD COLUMN memberCanContactAdmins INTEGER NOT NULL DEFAULT 0")
        }
    }

/** 011 T021（FR-050/051）：保存服务端原始 `message_type` 与原始消息 JSON；旧行为 NULL。 */
val MIGRATION_12_13 =
    object : Migration(12, 13) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN message_type TEXT")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN raw_json TEXT")
        }
    }

/**
 * 011 T027（FR-028、v4 会话行）：会话摘要保存“手动标为未读”、最后一条消息的 id / 发送者 / 类型，
 * 以及本机归档时间；旧行分别为 0 / NULL，下次拉取会话列表时补齐。
 */
val MIGRATION_13_14 =
    object : Migration(13, 14) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN markedUnread INTEGER NOT NULL DEFAULT 0")
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN lastMessageId TEXT")
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN lastMessageSenderId TEXT")
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN lastMessageSenderName TEXT")
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN lastMessageType TEXT")
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN archivedAtMillis INTEGER")
        }
    }

/** 水位线已读：己方消息“已被他人读到”标记（气泡 / 会话行双勾）；旧行为 0，下次拉取历史时按 REST `status` 补齐。 */
val MIGRATION_14_15 =
    object : Migration(14, 15) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN read_by_others INTEGER NOT NULL DEFAULT 0")
        }
    }

/**
 * 019：消息删除原因、保留原文与“发送者已注销”；会话摘要的对方已注销、定时静音到期与按会话翻译偏好。
 * 旧行为 NULL / 0，下次拉取时补齐。
 */
val MIGRATION_15_16 =
    object : Migration(15, 16) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN deleted_reason INTEGER")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN retained_text TEXT")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN sender_account_deleted INTEGER NOT NULL DEFAULT 0")
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN peerDeleted INTEGER NOT NULL DEFAULT 0")
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN mutedUntilMillis INTEGER")
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN translateMode INTEGER NOT NULL DEFAULT 0")
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN translatePeerLang TEXT")
            db.execSQL("ALTER TABLE contacts ADD COLUMN accountDeleted INTEGER NOT NULL DEFAULT 0")
        }
    }

/**
 * 017：房间消息序号。只新增、不改旧数据：`chat_messages.room_seq` 可空（旧消息没有序号，保持 NULL，按旧逻辑按时间排序），
 * `(roomId, room_seq)` 索引，以及每房间序号同步状态表（旧库没有状态，首次打开房间时按最新一页建立）。
 */
val MIGRATION_16_17 =
    object : Migration(16, 17) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN room_seq INTEGER")
            db.execSQL("CREATE INDEX IF NOT EXISTS `index_chat_messages_roomId_room_seq` ON `chat_messages` (`roomId`, `room_seq`)")
            db.execSQL(
                "CREATE TABLE IF NOT EXISTS `room_sync_state` (`roomId` TEXT NOT NULL, `synced_seq` INTEGER NOT NULL, " +
                    "`gap_to` INTEGER, PRIMARY KEY(`roomId`))",
            )
        }
    }

/** 018：好友备注持久化。只新增可空列，旧行 NULL，下次 refreshContacts 成功后补齐。 */
val MIGRATION_17_18 =
    object : Migration(17, 18) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE contacts ADD COLUMN remark TEXT")
        }
    }

/** 发送前翻译“发送人看原文”：chat_messages 加可空 original_text 列（仅追加），旧行 NULL。 */
val MIGRATION_18_19 =
    object : Migration(18, 19) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN original_text TEXT")
        }
    }

/** 024 @ 提及：消息加 `mentioned_user_ids`（可空 JSON）与 `mention_all`，会话摘要加未读 @ 数与最早一条 id（仅追加，旧行为默认值）。 */
val MIGRATION_19_20 =
    object : Migration(19, 20) {
        override fun migrate(db: SupportSQLiteDatabase) {
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN mentioned_user_ids TEXT")
            db.execSQL("ALTER TABLE chat_messages ADD COLUMN mention_all INTEGER NOT NULL DEFAULT 0")
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN unreadMentionCount INTEGER NOT NULL DEFAULT 0")
            db.execSQL("ALTER TABLE chat_summaries ADD COLUMN firstUnreadMentionMessageId TEXT")
        }
    }

/** 全部本地库迁移，按版本顺序；应用启动与迁移测试共用同一份列表。 */
val REDCODE_DATABASE_MIGRATIONS: Array<Migration> =
    arrayOf(
        MIGRATION_1_2,
        MIGRATION_2_3,
        MIGRATION_3_4,
        MIGRATION_4_5,
        MIGRATION_5_6,
        MIGRATION_6_7,
        MIGRATION_7_8,
        MIGRATION_8_9,
        MIGRATION_9_10,
        MIGRATION_10_11,
        MIGRATION_11_12,
        MIGRATION_12_13,
        MIGRATION_13_14,
        MIGRATION_14_15,
        MIGRATION_15_16,
        MIGRATION_16_17,
        MIGRATION_17_18,
        MIGRATION_18_19,
        MIGRATION_19_20,
    )
