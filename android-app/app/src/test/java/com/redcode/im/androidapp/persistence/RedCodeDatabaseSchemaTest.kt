package com.redcode.im.androidapp.persistence

import androidx.room.RoomOpenDelegate
import androidx.sqlite.SQLiteConnection
import androidx.sqlite.SQLiteStatement
import androidx.sqlite.db.SupportSQLiteDatabase
import java.lang.reflect.Proxy
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 本地库表结构一致性（JVM 侧）：v12 + `MIGRATION_12_13` … `MIGRATION_16_17` = 当前 v17 实体。
 *
 * `exportSchema = false`，没有 schema JSON，`MigrationTestHelper` 只能在设备上用
 * （设备侧用例见 androidTest `RedCodeDatabaseMigrationTest`）。这里用 Room 生成的 `createAllTables` 取当前实体的
 * v14 建表语句，与“v12 建表语句 + `MIGRATION_12_13`（`message_type`、`raw_json`）+ `MIGRATION_13_14`（会话摘要 6 列）”比对：
 * 两者一致，说明迁移后的旧库与新装库结构相同，Room 迁移后的实体校验能通过。
 * v3 分支 2.5.0 的 `MIGRATION_12_13` 与本分支逐字一致（见 [migration12To13_matchesV3Verbatim]），
 * 所以 v3 留下的 v13 库经 `MIGRATION_13_14` 升到 v4 的 v14 不会因表结构不符而崩溃。
 */
class RedCodeDatabaseSchemaTest {
    @Test
    fun migration12To13_matchesV3Verbatim() {
        val executed = mutableListOf<String>()
        val db =
            Proxy.newProxyInstance(javaClass.classLoader, arrayOf(SupportSQLiteDatabase::class.java)) { _, method, args ->
                if (method.name == "execSQL") executed += args!![0] as String
                defaultValue(method.returnType)
            } as SupportSQLiteDatabase
        MIGRATION_12_13.migrate(db)
        assertEquals(
            listOf(
                "ALTER TABLE chat_messages ADD COLUMN message_type TEXT",
                "ALTER TABLE chat_messages ADD COLUMN raw_json TEXT",
            ),
            executed,
        )
        assertEquals(12, MIGRATION_12_13.startVersion)
        assertEquals(13, MIGRATION_12_13.endVersion)
    }

    @Test
    fun migration13To14_addsSummaryColumns() {
        val executed = mutableListOf<String>()
        val db =
            Proxy.newProxyInstance(javaClass.classLoader, arrayOf(SupportSQLiteDatabase::class.java)) { _, method, args ->
                if (method.name == "execSQL") executed += args!![0] as String
                defaultValue(method.returnType)
            } as SupportSQLiteDatabase
        MIGRATION_13_14.migrate(db)
        assertEquals(V14_SUMMARY_COLUMNS.map { "ALTER TABLE chat_summaries ADD COLUMN $it" }, executed)
        assertEquals(13, MIGRATION_13_14.startVersion)
        assertEquals(14, MIGRATION_13_14.endVersion)
    }

    @Test
    fun migration14To15_addsReadByOthersColumn() {
        val executed = mutableListOf<String>()
        val db =
            Proxy.newProxyInstance(javaClass.classLoader, arrayOf(SupportSQLiteDatabase::class.java)) { _, method, args ->
                if (method.name == "execSQL") executed += args!![0] as String
                defaultValue(method.returnType)
            } as SupportSQLiteDatabase
        MIGRATION_14_15.migrate(db)
        assertEquals(listOf("ALTER TABLE chat_messages ADD COLUMN read_by_others INTEGER NOT NULL DEFAULT 0"), executed)
        assertEquals(14, MIGRATION_14_15.startVersion)
        assertEquals(15, MIGRATION_14_15.endVersion)
    }

    @Test
    fun migration15To16_adds019Columns() {
        val executed = mutableListOf<String>()
        val db =
            Proxy.newProxyInstance(javaClass.classLoader, arrayOf(SupportSQLiteDatabase::class.java)) { _, method, args ->
                if (method.name == "execSQL") executed += args!![0] as String
                defaultValue(method.returnType)
            } as SupportSQLiteDatabase
        MIGRATION_15_16.migrate(db)
        assertEquals(
            V16_MESSAGE_COLUMNS.map { "ALTER TABLE chat_messages ADD COLUMN $it" } +
                V16_SUMMARY_COLUMNS.map { "ALTER TABLE chat_summaries ADD COLUMN $it" } +
                listOf("ALTER TABLE contacts ADD COLUMN accountDeleted INTEGER NOT NULL DEFAULT 0"),
            executed,
        )
        assertEquals(15, MIGRATION_15_16.startVersion)
        assertEquals(16, MIGRATION_15_16.endVersion)
    }

    @Test
    fun migration16To17_addsNullableRoomSeqIndexAndSyncStateTableOnly() {
        val executed = mutableListOf<String>()
        val db =
            Proxy.newProxyInstance(javaClass.classLoader, arrayOf(SupportSQLiteDatabase::class.java)) { _, method, args ->
                if (method.name == "execSQL") executed += args!![0] as String
                defaultValue(method.returnType)
            } as SupportSQLiteDatabase
        MIGRATION_16_17.migrate(db)
        assertEquals(
            listOf(
                "ALTER TABLE chat_messages ADD COLUMN room_seq INTEGER",
                "CREATE INDEX IF NOT EXISTS `index_chat_messages_roomId_room_seq` ON `chat_messages` (`roomId`, `room_seq`)",
                "CREATE TABLE IF NOT EXISTS `room_sync_state` (`roomId` TEXT NOT NULL, `synced_seq` INTEGER NOT NULL, `gap_to` INTEGER, PRIMARY KEY(`roomId`))",
            ),
            executed,
        )
        // 只新增：不删表、不改列、不 UPDATE 旧数据；新列可空（无 NOT NULL / DEFAULT），旧消息保持没有序号。
        assertTrue(executed.none { it.startsWith("DROP") || it.startsWith("UPDATE") || it.startsWith("DELETE") })
        assertEquals(16, MIGRATION_16_17.startVersion)
        assertEquals(17, MIGRATION_16_17.endVersion)
            }

    @Test
    fun migration17To18_addsNullableContactRemarkOnly() {
        val executed = mutableListOf<String>()
        val db =
            Proxy.newProxyInstance(javaClass.classLoader, arrayOf(SupportSQLiteDatabase::class.java)) { _, method, args ->
                if (method.name == "execSQL") executed += args!![0] as String
                defaultValue(method.returnType)
            } as SupportSQLiteDatabase
        MIGRATION_17_18.migrate(db)
        assertEquals(listOf("ALTER TABLE contacts ADD COLUMN remark TEXT"), executed)
        assertEquals(17, MIGRATION_17_18.startVersion)
        assertEquals(18, MIGRATION_17_18.endVersion)
        assertEquals(MIGRATION_17_18, REDCODE_DATABASE_MIGRATIONS[16])
    }

    @Test
    fun migration18To19_addsNullableOriginalTextOnly() {
        val executed = mutableListOf<String>()
        val db =
            Proxy.newProxyInstance(javaClass.classLoader, arrayOf(SupportSQLiteDatabase::class.java)) { _, method, args ->
                if (method.name == "execSQL") executed += args!![0] as String
                defaultValue(method.returnType)
            } as SupportSQLiteDatabase
        MIGRATION_18_19.migrate(db)
        assertEquals(listOf("ALTER TABLE chat_messages ADD COLUMN original_text TEXT"), executed)
        assertEquals(18, MIGRATION_18_19.startVersion)
        assertEquals(19, MIGRATION_18_19.endVersion)
        assertEquals(MIGRATION_18_19, REDCODE_DATABASE_MIGRATIONS[17])
    }

    @Test
    fun migration19To20_addsMentionColumnsOnly() {
        val executed = mutableListOf<String>()
        val db =
            Proxy.newProxyInstance(javaClass.classLoader, arrayOf(SupportSQLiteDatabase::class.java)) { _, method, args ->
                if (method.name == "execSQL") executed += args!![0] as String
                defaultValue(method.returnType)
            } as SupportSQLiteDatabase
        MIGRATION_19_20.migrate(db)
        assertEquals(
            listOf(
                "ALTER TABLE chat_messages ADD COLUMN mentioned_user_ids TEXT",
                "ALTER TABLE chat_messages ADD COLUMN mention_all INTEGER NOT NULL DEFAULT 0",
                "ALTER TABLE chat_summaries ADD COLUMN unreadMentionCount INTEGER NOT NULL DEFAULT 0",
                "ALTER TABLE chat_summaries ADD COLUMN firstUnreadMentionMessageId TEXT",
            ),
            executed,
        )
        // 只追加列：不删表、不改旧数据。
        assertTrue(executed.none { it.startsWith("DROP") || it.startsWith("UPDATE") || it.startsWith("DELETE") })
        assertEquals(19, MIGRATION_19_20.startVersion)
        assertEquals(20, MIGRATION_19_20.endVersion)
        assertEquals(MIGRATION_19_20, REDCODE_DATABASE_MIGRATIONS.last())
    }

    @Test
    fun migrationChain_isContiguousFromV1ToCurrentVersion() {
        val versions = REDCODE_DATABASE_MIGRATIONS.map { it.startVersion to it.endVersion }
        assertEquals((1..19).map { it to it + 1 }, versions)
    }

    @Test
    fun currentSchema_equalsV12PlusMigrations12To20() {
        val delegate = openDelegate()
        assertEquals(20, delegate.version)
        val created = mutableListOf<String>()
        delegate.createAllTables(recordingConnection(created))
        val actual = created.filterNot { "room_master_table" in it }

        val expected =
            V12_SCHEMA.flatMap { statement ->
                when {
                    statement.startsWith("CREATE TABLE IF NOT EXISTS `chat_messages`") ->
                        // SQLite 的 ALTER TABLE ADD COLUMN 把新列追加在末尾，与 Room 按实体声明顺序生成的语句一致。
                        // v15 的 read_by_others：实体未声明 defaultValue，建表语句不带 DEFAULT（同 v14 的 markedUnread）。
                        // v17 的 room_seq：可空，无 NOT NULL / DEFAULT。
                        listOf(
                            statement.replace(
                                ", PRIMARY KEY(`id`))",
                                ", `message_type` TEXT, `raw_json` TEXT, `read_by_others` INTEGER NOT NULL, " +
                                    V16_MESSAGE_COLUMNS.joinToString(", ") { it.asEntityColumn() } + ", `room_seq` INTEGER, `original_text` TEXT, " +
                                    "`mentioned_user_ids` TEXT, `mention_all` INTEGER NOT NULL, PRIMARY KEY(`id`))",
                            ),
                        )
                    statement.startsWith("CREATE INDEX IF NOT EXISTS `index_chat_messages_roomId_createdAtMillis`") ->
                        listOf(statement, V17_ROOM_SEQ_INDEX)
                    statement.startsWith("CREATE TABLE IF NOT EXISTS `chat_summaries`") -> {
                        // 实体未声明 defaultValue，Room 建表语句不带 DEFAULT；迁移里的 DEFAULT 0 只给旧行补值，
                        // Room 校验在实体无默认值时不比对 defaultValue。
                        val added =
                            (V14_SUMMARY_COLUMNS + V16_SUMMARY_COLUMNS).joinToString(", ") { it.asEntityColumn() } +
                                ", `unreadMentionCount` INTEGER NOT NULL, `firstUnreadMentionMessageId` TEXT"
                        listOf(statement.replace(", PRIMARY KEY(`roomId`))", ", $added, PRIMARY KEY(`roomId`))"))
                    }
                    statement.startsWith("CREATE TABLE IF NOT EXISTS `contacts`") ->
                        listOf(statement.replace(", PRIMARY KEY(`userId`))", ", `accountDeleted` INTEGER NOT NULL, `remark` TEXT, PRIMARY KEY(`userId`))"))
                    else -> listOf(statement)
                }
            } + V17_SYNC_STATE_TABLE
        assertEquals(expected, actual)
    }

    private fun openDelegate(): RoomOpenDelegate {
        val impl = RedCodeDatabase_Impl()
        val method = RedCodeDatabase_Impl::class.java.getDeclaredMethod("createOpenDelegate")
        method.isAccessible = true
        return method.invoke(impl) as RoomOpenDelegate
    }

    private fun recordingConnection(sink: MutableList<String>): SQLiteConnection =
        Proxy.newProxyInstance(javaClass.classLoader, arrayOf(SQLiteConnection::class.java)) { _, method, args ->
            if (method.name == "prepare") {
                sink += args!![0] as String
                Proxy.newProxyInstance(javaClass.classLoader, arrayOf(SQLiteStatement::class.java)) { _, m, _ ->
                    defaultValue(m.returnType)
                }
            } else {
                defaultValue(method.returnType)
            }
        } as SQLiteConnection

    private fun defaultValue(type: Class<*>): Any? =
        when (type) {
            java.lang.Boolean.TYPE -> false
            java.lang.Integer.TYPE -> 0
            java.lang.Long.TYPE -> 0L
            java.lang.Double.TYPE -> 0.0
            else -> null
        }

    private companion object {
        fun String.asEntityColumn(): String = "`${substringBefore(' ')}` ${substringAfter(' ').removeSuffix(" DEFAULT 0")}"

        const val V17_ROOM_SEQ_INDEX = "CREATE INDEX IF NOT EXISTS `index_chat_messages_roomId_room_seq` ON `chat_messages` (`roomId`, `room_seq`)"
        const val V17_SYNC_STATE_TABLE =
            "CREATE TABLE IF NOT EXISTS `room_sync_state` (`roomId` TEXT NOT NULL, `synced_seq` INTEGER NOT NULL, `gap_to` INTEGER, PRIMARY KEY(`roomId`))"

        /** `MIGRATION_15_16` 追加到 chat_messages / chat_summaries 的列。 */
        val V16_MESSAGE_COLUMNS =
            listOf("deleted_reason INTEGER", "retained_text TEXT", "sender_account_deleted INTEGER NOT NULL DEFAULT 0")
        val V16_SUMMARY_COLUMNS =
            listOf("peerDeleted INTEGER NOT NULL DEFAULT 0", "mutedUntilMillis INTEGER", "translateMode INTEGER NOT NULL DEFAULT 0", "translatePeerLang TEXT")

        /** `MIGRATION_13_14` 依次追加到 chat_summaries 的列（列名 + 类型/约束）。 */
        val V14_SUMMARY_COLUMNS =
            listOf(
                "markedUnread INTEGER NOT NULL DEFAULT 0",
                "lastMessageId TEXT",
                "lastMessageSenderId TEXT",
                "lastMessageSenderName TEXT",
                "lastMessageType TEXT",
                "archivedAtMillis INTEGER",
            )

        /** 与 androidTest `RedCodeDatabaseMigrationTest` 逐字相同的 v12 建表语句。 */
        val V12_SCHEMA =
            listOf(
            "CREATE TABLE IF NOT EXISTS `chat_summaries` (`roomId` TEXT NOT NULL, `title` TEXT NOT NULL, `roomType` TEXT NOT NULL, `lastMessagePreview` TEXT NOT NULL, `avatarUrl` TEXT, `avatarObjectKey` TEXT, `friendUserId` TEXT, `unreadCount` INTEGER NOT NULL, `isPinned` INTEGER NOT NULL, `isMuted` INTEGER NOT NULL, `notificationMode` TEXT NOT NULL, `updatedAtMillis` INTEGER NOT NULL, PRIMARY KEY(`roomId`))",
            "CREATE TABLE IF NOT EXISTS `chat_messages` (`id` TEXT NOT NULL, `roomId` TEXT NOT NULL, `senderId` TEXT NOT NULL, `senderName` TEXT NOT NULL, `text` TEXT NOT NULL, `status` TEXT NOT NULL, `createdAtMillis` INTEGER NOT NULL, `isDeleted` INTEGER NOT NULL, `isPinned` INTEGER NOT NULL, `pinnedAtMillis` INTEGER, `pinnedBy` TEXT, `reactionsJson` TEXT NOT NULL, `partsJson` TEXT NOT NULL, `quotedMessageId` TEXT, `quotedRoomId` TEXT, `quotedSenderId` TEXT, `quotedSenderName` TEXT, `quotedText` TEXT, `quotedCreatedAtMillis` INTEGER, `quotedIsDeleted` INTEGER NOT NULL, `isEdited` INTEGER NOT NULL, `editedAtMillis` INTEGER, `recalledByAdmin` INTEGER NOT NULL, PRIMARY KEY(`id`))",
            "CREATE INDEX IF NOT EXISTS `index_chat_messages_roomId_createdAtMillis` ON `chat_messages` (`roomId`, `createdAtMillis`)",
            "CREATE TABLE IF NOT EXISTS `contacts` (`userId` TEXT NOT NULL, `accountName` TEXT NOT NULL, `displayName` TEXT NOT NULL, `avatarUrl` TEXT, `avatarObjectKey` TEXT, PRIMARY KEY(`userId`))",
            "CREATE INDEX IF NOT EXISTS `index_contacts_accountName` ON `contacts` (`accountName`)",
            "CREATE INDEX IF NOT EXISTS `index_contacts_displayName` ON `contacts` (`displayName`)",
            "CREATE TABLE IF NOT EXISTS `rooms_cache` (`id` TEXT NOT NULL, `name` TEXT NOT NULL, `roomType` TEXT NOT NULL, `description` TEXT, `avatarUrl` TEXT, `avatarObjectKey` TEXT, `ownerId` TEXT, `createdAtMillis` INTEGER, `updatedAtMillis` INTEGER, PRIMARY KEY(`id`))",
            "CREATE INDEX IF NOT EXISTS `index_rooms_cache_name` ON `rooms_cache` (`name`)",
            "CREATE INDEX IF NOT EXISTS `index_rooms_cache_roomType` ON `rooms_cache` (`roomType`)",
            "CREATE TABLE IF NOT EXISTS `room_members_cache` (`roomId` TEXT NOT NULL, `userId` TEXT NOT NULL, `username` TEXT NOT NULL, `nickname` TEXT, `avatarUrl` TEXT, `avatarObjectKey` TEXT, `role` TEXT NOT NULL, `joinedAtMillis` INTEGER, PRIMARY KEY(`roomId`, `userId`))",
            "CREATE INDEX IF NOT EXISTS `index_room_members_cache_roomId` ON `room_members_cache` (`roomId`)",
            "CREATE INDEX IF NOT EXISTS `index_room_members_cache_userId` ON `room_members_cache` (`userId`)",
            "CREATE INDEX IF NOT EXISTS `index_room_members_cache_role` ON `room_members_cache` (`role`)",
            "CREATE TABLE IF NOT EXISTS `group_settings_cache` (`roomId` TEXT NOT NULL, `joinApprovalRequired` INTEGER NOT NULL, `memberCanInvite` INTEGER NOT NULL, `memberCanAddFriends` INTEGER NOT NULL, `memberCanPinMessages` INTEGER NOT NULL, `inviteRequiresApproval` INTEGER NOT NULL, `memberCanCreatePolls` INTEGER NOT NULL, `requireAdminToAddFriends` INTEGER NOT NULL, `memberCanContactAdmins` INTEGER NOT NULL, `maxMembers` INTEGER NOT NULL, `globalMuteEnabled` INTEGER NOT NULL, `globalMuteUntilMillis` INTEGER, `globalMuteReason` TEXT, `globalMuteSetBy` TEXT, `myIsMuted` INTEGER NOT NULL, `myMuteReason` TEXT, `myMutedAtMillis` INTEGER, `myMuteUntilMillis` INTEGER, PRIMARY KEY(`roomId`))",
            "CREATE TABLE IF NOT EXISTS `e2ee_states` (`accountId` TEXT NOT NULL, `version` INTEGER NOT NULL, `nonce` BLOB NOT NULL, `ciphertext` BLOB NOT NULL, PRIMARY KEY(`accountId`))",
            "CREATE TABLE IF NOT EXISTS `e2ee_blobs` (`accountId` TEXT NOT NULL, `blobKey` TEXT NOT NULL, `version` INTEGER NOT NULL, `nonce` BLOB NOT NULL, `ciphertext` BLOB NOT NULL, PRIMARY KEY(`accountId`, `blobKey`))",
            )
    }
}
