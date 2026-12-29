package com.redcode.im.androidapp.persistence

import android.content.ContentValues
import android.content.Context
import android.database.sqlite.SQLiteDatabase
import androidx.room.Room
import androidx.sqlite.db.SupportSQLiteDatabase
import androidx.sqlite.db.SupportSQLiteOpenHelper
import androidx.sqlite.db.framework.FrameworkSQLiteOpenHelperFactory
import androidx.test.core.app.ApplicationProvider
import androidx.test.ext.junit.runners.AndroidJUnit4
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.test.runTest
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith

/**
 * 017 T018：v16 → v17（`chat_messages.room_seq` 可空列 + `(roomId, room_seq)` 索引 + `room_sync_state` 表）的真实 SQLite 迁移。
 *
 * 项目 `exportSchema = false`，没有 schema JSON，`MigrationTestHelper` 不可用；这里照现有迁移测试的做法手工建旧库：
 * 用 v12 建表语句加上 `MIGRATION_12_13..15_16` 真实执行得到与线上 v16 同形的库，灌入带真实形状的数据（多房间、各种状态、
 * 引用 / 回应 / 部件 / 撤回保留原文、会话摘要、联系人、群设置、E2EE 状态与二进制块），再用应用同一份迁移列表经 Room 打开，
 * Room 在迁移后校验全部表结构与实体一致（索引、可空性、主键），本测试再逐表逐行比对旧数据。
 */
@RunWith(AndroidJUnit4::class)
class RedCodeDatabaseMigration17Test {
    private val context: Context = ApplicationProvider.getApplicationContext()
    private val name = "migration-16-17-${java.util.UUID.randomUUID()}.db"

    private val dataTables =
        listOf("chat_summaries", "chat_messages", "contacts", "rooms_cache", "room_members_cache", "group_settings_cache", "e2ee_states", "e2ee_blobs")

    private lateinit var before: Map<String, List<Map<String, Any?>>>

    @Before
    fun createVersion16DatabaseWithData() {
        context.deleteDatabase(name)
        // 用框架 helper 以 v12 创建库：onCreate 里建 v12 表，再真实执行应用里的 MIGRATION_12_13..15_16（与线上 v12 → v16 同样的 ALTER 序列）。
        val helper =
            FrameworkSQLiteOpenHelperFactory().create(
                SupportSQLiteOpenHelper.Configuration.builder(context)
                    .name(name)
                    .callback(
                        object : SupportSQLiteOpenHelper.Callback(12) {
                            override fun onCreate(db: SupportSQLiteDatabase) {
                                RedCodeDatabaseMigrationTest.V12_SCHEMA.forEach(db::execSQL)
                                listOf(MIGRATION_12_13, MIGRATION_13_14, MIGRATION_14_15, MIGRATION_15_16).forEach { it.migrate(db) }
                            }

                            override fun onUpgrade(db: SupportSQLiteDatabase, oldVersion: Int, newVersion: Int) = Unit
                        },
                    )
                    .build(),
            )
        helper.writableDatabase
        helper.close()
        val db = SQLiteDatabase.openDatabase(context.getDatabasePath(name).path, null, SQLiteDatabase.OPEN_READWRITE)
        try {
            seed(db)
            db.version = 16
            before = dataTables.associateWith { dump(db, it) }
        } finally {
            db.close()
        }
        // 夹具自检：确实是 v16 形状（没有 room_seq、没有同步状态表）。
        val check = SQLiteDatabase.openDatabase(context.getDatabasePath(name).path, null, SQLiteDatabase.OPEN_READONLY)
        try {
            assertFalse(columns(check, "chat_messages").contains("room_seq"))
            assertFalse(tableNames(check).contains("room_sync_state"))
            assertEquals(16, check.version)
            assertTrue(before.getValue("chat_messages").size >= 130)
        } finally {
            check.close()
        }
    }

    @After
    fun tearDown() {
        context.deleteDatabase(name)
    }

    @Test
    fun migrate16To17_keepsAllExistingRowsAndAddsNullableSeqIndexAndSyncState() = runTest {
        val database =
            Room.databaseBuilder(context, RedCodeDatabase::class.java, name)
                .addMigrations(*REDCODE_DATABASE_MIGRATIONS)
                .allowMainThreadQueries()
                .build()
        try {
            // 触发迁移（Room 在首次访问时执行并校验结构）。
            val local = RoomChatRepository(database.chatDao())
            val roomA = local.messages("room-a").first()
            assertEquals("120 条已确认 + 3 条本地待发 / 失败 / 中断", 123, roomA.size)
            // 旧消息没有序号，仍按时间排序（无序号回退）。
            assertTrue(roomA.all { it.roomSeq == null })
            assertEquals(roomA.map { it.createdAt }.sorted(), roomA.map { it.createdAt })
            assertNull(database.chatDao().findSyncState("room-a"))
            assertNull(database.chatDao().maxSeq("room-a"))

            // 新消息与旧消息混排：有序号的新消息可以写入、读出并并入同一房间。
            val template = roomA.first { it.id == "m120" }
            database.chatDao().upsertMessage(ChatMessageEntity.fromDomain(template.copy(id = "m-new", createdAt = template.createdAt.plusSeconds(10), roomSeq = 501)))
            val mixed = local.messages("room-a").first().map { it.id }
            assertEquals(124, mixed.size)
            // 序号消息按时间归位在旧消息之后、本地待发消息之前。
            assertEquals(listOf("m120", "m-new", "local-1", "local-2", "local-3"), mixed.takeLast(5))
            assertEquals(501L, local.findMessage("m-new")?.roomSeq)
        } finally {
            database.close()
        }

        val after = SQLiteDatabase.openDatabase(context.getDatabasePath(name).path, null, SQLiteDatabase.OPEN_READONLY)
        try {
            assertEquals(17, after.version)
            // 逐表逐行：迁移前的列值原样保留（chat_messages 多出的 room_seq 单独断言）。
            dataTables.forEach { table ->
                val rowsAfter = dump(after, table).filterNot { table == "chat_messages" && it["id"] == "m-new" }
                val expected = before.getValue(table)
                assertEquals("$table 行数", expected.size, rowsAfter.size)
                val keyed = { row: Map<String, Any?> -> row.entries.joinToString("|") { "${it.key}=${it.value}" } }
                val sortedAfter = rowsAfter.map { row -> row.filterKeys { key -> !(table == "chat_messages" && key == "room_seq") } }
                assertEquals("$table 数据", expected.map(keyed).sorted(), sortedAfter.map(keyed).sorted())
            }
            // 新列：存在、可空、旧行全部为 NULL（只有新写入的那条有序号）。
            val seqColumn = tableInfo(after, "chat_messages").single { it["name"] == "room_seq" }
            assertEquals("INTEGER", seqColumn["type"])
            assertEquals("room_seq 必须可空", 0L, seqColumn["notnull"])
            assertNull(seqColumn["dflt_value"])
            assertEquals(123L, scalar(after, "SELECT COUNT(*) FROM chat_messages WHERE room_seq IS NULL AND roomId = 'room-a'"))
            assertEquals(1L, scalar(after, "SELECT COUNT(*) FROM chat_messages WHERE room_seq IS NOT NULL"))
            // 索引：(roomId, room_seq) 新增，原 (roomId, createdAtMillis) 仍在。
            val indexes = indexColumns(after, "chat_messages")
            assertEquals(listOf("roomId", "room_seq"), indexes["index_chat_messages_roomId_room_seq"])
            assertEquals(listOf("roomId", "createdAtMillis"), indexes["index_chat_messages_roomId_createdAtMillis"])
            // 同步状态表：已创建且为空（旧库没有状态，首次打开房间时建立）。
            assertTrue(tableNames(after).contains("room_sync_state"))
            assertEquals(0L, scalar(after, "SELECT COUNT(*) FROM room_sync_state"))
            assertEquals(listOf("roomId", "synced_seq", "gap_to"), columns(after, "room_sync_state"))
        } finally {
            after.close()
        }
    }

    @Test
    fun migrate16To17_isIdempotentAcrossReopen() = runTest {
        repeat(2) {
            val database =
                Room.databaseBuilder(context, RedCodeDatabase::class.java, name)
                    .addMigrations(*REDCODE_DATABASE_MIGRATIONS)
                    .allowMainThreadQueries()
                    .build()
            try {
                assertEquals(123, RoomChatRepository(database.chatDao()).messages("room-a").first().size)
            } finally {
                database.close()
            }
        }
    }

    private fun seed(db: SQLiteDatabase) {
        fun message(id: String, room: String, millis: Long, status: String = "Sent", sender: String = "user-a", extra: ContentValues.() -> Unit = {}) =
            ContentValues().apply {
                put("id", id)
                put("roomId", room)
                put("senderId", sender)
                put("senderName", if (sender == "user-me") "Me" else "Alice")
                put("text", "texto $id")
                put("status", status)
                put("createdAtMillis", millis)
                put("isDeleted", 0)
                put("isPinned", 0)
                put("reactionsJson", "[{\"reaction_key\":\"👍\",\"count\":2,\"has_self\":true}]")
                put("partsJson", "[{\"position\":0,\"type\":\"Text\",\"text\":\"texto $id\"}]")
                put("quotedIsDeleted", 0)
                put("isEdited", 0)
                put("recalledByAdmin", 0)
                put("read_by_others", 0)
                put("sender_account_deleted", 0)
                extra()
            }
        // room-a：120 条已确认消息（部分带引用 / 已编辑 / 置顶 / 撤回保留原文 / 已读）+ 3 条本地待发 / 失败；room-b：7 条。
        (1..120).forEach { i ->
            db.insertOrThrow(
                "chat_messages",
                null,
                message("m$i", "room-a", 1_000L + i * 1_000L, sender = if (i % 3 == 0) "user-me" else "user-a") {
                    if (i % 10 == 0) {
                        put("quotedMessageId", "m${i - 1}")
                        put("quotedRoomId", "room-a")
                        put("quotedSenderId", "user-a")
                        put("quotedSenderName", "Alice")
                        put("quotedText", "texto m${i - 1}")
                        put("quotedCreatedAtMillis", 1_000L + (i - 1) * 1_000L)
                    }
                    if (i % 17 == 0) {
                        put("isEdited", 1)
                        put("editedAtMillis", 900_000L + i)
                    }
                    if (i == 40) {
                        put("isPinned", 1)
                        put("pinnedAtMillis", 77_000L)
                        put("pinnedBy", "user-me")
                    }
                    if (i == 50) {
                        put("isDeleted", 1)
                        put("deleted_reason", 1)
                        put("retained_text", "texto original")
                        put("text", "Mensaje eliminado")
                    }
                    if (i % 4 == 0) put("read_by_others", 1)
                    if (i == 60) put("message_type", "system")
                    if (i == 61) put("raw_json", "{\"id\":\"m61\",\"future\":{\"a\":1}}")
                },
            )
        }
        db.insertOrThrow("chat_messages", null, message("local-1", "room-a", 500_000L, status = "Pending", sender = "user-me"))
        db.insertOrThrow("chat_messages", null, message("local-2", "room-a", 501_000L, status = "Failed", sender = "user-me"))
        db.insertOrThrow("chat_messages", null, message("local-3", "room-a", 502_000L, status = "Interrupted", sender = "user-me"))
        (1..7).forEach { i -> db.insertOrThrow("chat_messages", null, message("b$i", "room-b", 2_000L + i)) }
        listOf("room-a" to "Group", "room-b" to "Direct").forEachIndexed { index, (room, type) ->
            db.insertOrThrow(
                "chat_summaries",
                null,
                ContentValues().apply {
                    put("roomId", room)
                    put("title", "Sala $room")
                    put("roomType", type)
                    put("lastMessagePreview", "texto último")
                    put("avatarUrl", "https://cdn.example/a$index.png")
                    put("unreadCount", index + 3)
                    put("isPinned", index)
                    put("isMuted", 0)
                    put("notificationMode", "All")
                    put("updatedAtMillis", 130_000L + index)
                    put("markedUnread", index)
                    put("lastMessageId", "m120")
                    put("lastMessageSenderId", "user-a")
                    put("lastMessageSenderName", "Alice")
                    put("lastMessageType", "text")
                    put("peerDeleted", 0)
                    put("mutedUntilMillis", if (index == 1) 9_999_999L else null)
                    put("translateMode", 1)
                    put("translatePeerLang", "es")
                },
            )
        }
        db.insertOrThrow(
            "contacts",
            null,
            ContentValues().apply {
                put("userId", "user-a")
                put("accountName", "alice")
                put("displayName", "Alice A")
                put("avatarUrl", "https://cdn.example/alice.png")
                put("accountDeleted", 0)
            },
        )
        db.insertOrThrow(
            "rooms_cache",
            null,
            ContentValues().apply {
                put("id", "room-a")
                put("name", "Sala room-a")
                put("roomType", "group")
                put("ownerId", "user-a")
                put("createdAtMillis", 1_000L)
            },
        )
        db.insertOrThrow(
            "room_members_cache",
            null,
            ContentValues().apply {
                put("roomId", "room-a")
                put("userId", "user-a")
                put("username", "alice")
                put("nickname", "Alice")
                put("role", "owner")
                put("joinedAtMillis", 1_000L)
            },
        )
        db.insertOrThrow(
            "group_settings_cache",
            null,
            ContentValues().apply {
                put("roomId", "room-a")
                put("joinApprovalRequired", 1)
                put("memberCanInvite", 1)
                put("memberCanAddFriends", 0)
                put("memberCanPinMessages", 1)
                put("inviteRequiresApproval", 0)
                put("memberCanCreatePolls", 1)
                put("requireAdminToAddFriends", 0)
                put("memberCanContactAdmins", 1)
                put("maxMembers", 500)
                put("globalMuteEnabled", 0)
                put("myIsMuted", 0)
            },
        )
        db.insertOrThrow(
            "e2ee_states",
            null,
            ContentValues().apply {
                put("accountId", "user-me")
                put("version", 3)
                put("nonce", ByteArray(12) { it.toByte() })
                put("ciphertext", ByteArray(64) { (it * 7).toByte() })
            },
        )
        db.insertOrThrow(
            "e2ee_blobs",
            null,
            ContentValues().apply {
                put("accountId", "user-me")
                put("blobKey", "sessions")
                put("version", 1)
                put("nonce", ByteArray(12) { (255 - it).toByte() })
                put("ciphertext", ByteArray(32) { it.toByte() })
            },
        )
    }

    /** 逐行取全部列；BLOB 转十六进制字符串以便比较。 */
    private fun dump(db: SQLiteDatabase, table: String): List<Map<String, Any?>> =
        db.rawQuery("SELECT * FROM $table", null).use { cursor ->
            buildList {
                while (cursor.moveToNext()) {
                    add(
                        (0 until cursor.columnCount).associate { i ->
                            cursor.getColumnName(i) to
                                when (cursor.getType(i)) {
                                    android.database.Cursor.FIELD_TYPE_NULL -> null
                                    android.database.Cursor.FIELD_TYPE_INTEGER -> cursor.getLong(i)
                                    android.database.Cursor.FIELD_TYPE_FLOAT -> cursor.getDouble(i)
                                    android.database.Cursor.FIELD_TYPE_BLOB -> cursor.getBlob(i).joinToString("") { "%02x".format(it) }
                                    else -> cursor.getString(i)
                                }
                        },
                    )
                }
            }
        }

    private fun tableInfo(db: SQLiteDatabase, table: String): List<Map<String, Any?>> =
        db.rawQuery("PRAGMA table_info($table)", null).use { c ->
            buildList {
                while (c.moveToNext()) {
                    add(
                        mapOf(
                            "name" to c.getString(c.getColumnIndexOrThrow("name")),
                            "type" to c.getString(c.getColumnIndexOrThrow("type")),
                            "notnull" to c.getLong(c.getColumnIndexOrThrow("notnull")),
                            "dflt_value" to c.getString(c.getColumnIndexOrThrow("dflt_value")),
                        ),
                    )
                }
            }
        }

    private fun columns(db: SQLiteDatabase, table: String): List<String> = tableInfo(db, table).map { it["name"] as String }

    private fun tableNames(db: SQLiteDatabase): Set<String> =
        db.rawQuery("SELECT name FROM sqlite_master WHERE type = 'table'", null).use { c ->
            buildSet { while (c.moveToNext()) add(c.getString(0)) }
        }

    private fun indexColumns(db: SQLiteDatabase, table: String): Map<String, List<String>> {
        val names =
            db.rawQuery("PRAGMA index_list($table)", null).use { c ->
                buildList { while (c.moveToNext()) add(c.getString(c.getColumnIndexOrThrow("name"))) }
            }
        return names.associateWith { index ->
            db.rawQuery("PRAGMA index_info($index)", null).use { c ->
                buildList { while (c.moveToNext()) add(c.getString(c.getColumnIndexOrThrow("name"))) }
            }
        }
    }

    private fun scalar(db: SQLiteDatabase, sql: String): Long = db.rawQuery(sql, null).use { c -> c.moveToFirst(); c.getLong(0) }
}
