package com.redcode.im.androidapp.persistence

import android.content.ContentValues
import android.content.Context
import android.database.sqlite.SQLiteDatabase
import androidx.room.Room
import androidx.test.core.app.ApplicationProvider
import androidx.test.ext.junit.runners.AndroidJUnit4
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.MessageSystemEvent
import com.redcode.im.androidapp.core.model.isSystemNotice
import com.redcode.im.androidapp.core.model.systemEvent
import kotlinx.coroutines.test.runTest
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith

/**
 * 011 T021（FR-051）/ T027：v12 → … → v17 本地库迁移（整条链；v16 → v17 带数据的专项见 `RedCodeDatabaseMigration17Test`）；v15 追加 `read_by_others`（水位线已读），旧行为 false。
 * 项目 `exportSchema = false`，没有 schema JSON 可供 MigrationTestHelper 使用；这里按 v12 的建表语句
 * （Room 生成的 createAllTables 去掉 v13、v14 新增列）手工建旧库，再用应用同一份迁移列表打开，
 * Room 会在迁移后校验全部表结构与实体一致。
 * 另覆盖 v3 分支 2.5.0 留下的 v13 库（v3 的 `MIGRATION_12_13` 与本分支逐字一致，并已写入
 * `message_type=system` 与部件 `system_event`）：升级到 v14 后群公告系统消息仍能识别。
 * JVM 侧的同类结构校验见 `src/test/.../RedCodeDatabaseSchemaTest`。
 */
@RunWith(AndroidJUnit4::class)
class RedCodeDatabaseMigrationTest {
    private val context: Context = ApplicationProvider.getApplicationContext()
    private val name = "migration-12-14-${java.util.UUID.randomUUID()}.db"
    private val v3Name = "migration-v3-13-14-${java.util.UUID.randomUUID()}.db"

    @Before
    fun createVersion12Database() {
        context.deleteDatabase(name)
        val db = context.openOrCreateDatabase(name, Context.MODE_PRIVATE, null)
        try {
            V12_SCHEMA.forEach(db::execSQL)
            db.insertOrThrow(
                "chat_messages",
                null,
                ContentValues().apply {
                    put("id", "m-old")
                    put("roomId", "room-a")
                    put("senderId", "user-a")
                    put("senderName", "Alice")
                    put("text", "hola")
                    put("status", MessageStatus.Sent.name)
                    put("createdAtMillis", 1_000L)
                    put("isDeleted", 0)
                    put("isPinned", 0)
                    put("reactionsJson", "[]")
                    put("partsJson", "[{\"position\":0,\"type\":\"Text\",\"text\":\"hola\"}]")
                    put("quotedIsDeleted", 0)
                    put("isEdited", 0)
                    put("recalledByAdmin", 0)
                },
            )
            db.version = 12
        } finally {
            db.close()
        }
    }

    @After
    fun tearDown() {
        context.deleteDatabase(name)
        context.deleteDatabase(v3Name)
    }

    @Test
    fun migrate12To14KeepsExistingRowsAndNewColumnsAreWritable() = runTest {
        val database =
            Room.databaseBuilder(context, RedCodeDatabase::class.java, name)
                .addMigrations(*REDCODE_DATABASE_MIGRATIONS)
                .allowMainThreadQueries()
                .build()
        try {
            val local = RoomChatRepository(database.chatDao())
            val old = local.findMessage("m-old")!!
            assertEquals("hola", old.text)
            assertEquals("Alice", old.senderName)
            assertNull(old.messageType)
            assertNull(old.rawJson)
            assertEquals(false, old.isUnsupported)
            assertEquals(false, old.readByOthers)

            val raw = "{\"id\":\"m-new\",\"message_type\":\"hologram\",\"future\":1}"
            // 未知类型且无任何可显示文字才算 unsupported：旧行的文字部件（"hola"）必须清掉，
            // 否则按 FR-050 会降级显示部件文字而不是占位。
            local.upsertMessage(
                old.copy(id = "m-new", text = "", parts = emptyList(), messageType = "hologram", rawJson = raw),
            )
            val written = local.findMessage("m-new")!!
            assertEquals("hologram", written.messageType)
            assertEquals(raw, written.rawJson)
            assertTrue(written.isUnsupported)
        } finally {
            database.close()
        }
        val reopened = SQLiteDatabase.openDatabase(context.getDatabasePath(name).path, null, SQLiteDatabase.OPEN_READONLY)
        try {
            assertEquals(17, reopened.version)
        } finally {
            reopened.close()
        }
    }

    @Test
    fun migrateV3Version13To14KeepsAnnouncementSystemMessages() = runTest {
        context.deleteDatabase(v3Name)
        val legacy = context.openOrCreateDatabase(v3Name, Context.MODE_PRIVATE, null)
        try {
            V12_SCHEMA.forEach(legacy::execSQL)
            // v3 的 MIGRATION_12_13（与本分支逐字一致）。
            legacy.execSQL("ALTER TABLE chat_messages ADD COLUMN message_type TEXT")
            legacy.execSQL("ALTER TABLE chat_messages ADD COLUMN raw_json TEXT")
            legacy.insertOrThrow(
                "chat_summaries",
                null,
                ContentValues().apply {
                    put("roomId", "room-g")
                    put("title", "Grupo")
                    put("roomType", "Group")
                    put("lastMessagePreview", "Ana actualizó el anuncio del grupo")
                    put("unreadCount", 0)
                    put("isPinned", 0)
                    put("isMuted", 0)
                    put("notificationMode", "All")
                    put("updatedAtMillis", 2_000L)
                },
            )
            legacy.insertOrThrow(
                "chat_messages",
                null,
                ContentValues().apply {
                    put("id", "m-sys")
                    put("roomId", "room-g")
                    put("senderId", "user-admin")
                    put("senderName", "Ana")
                    put("text", "Ana actualizó el anuncio del grupo")
                    put("status", MessageStatus.Sent.name)
                    put("createdAtMillis", 2_000L)
                    put("isDeleted", 0)
                    put("isPinned", 0)
                    put("reactionsJson", "[]")
                    // v3 的部件缓存格式：系统事件落在独立的 `system_event` 键。
                    put(
                        "partsJson",
                        "[{\"position\":0,\"type\":\"Text\",\"text\":\"Ana actualizó el anuncio del grupo\"," +
                            "\"system_event\":{\"system_event\":\"group_announcement\",\"action\":\"updated\",\"actor_id\":\"user-admin\"}}]",
                    )
                    put("quotedIsDeleted", 0)
                    put("isEdited", 0)
                    put("recalledByAdmin", 0)
                    put("message_type", "system")
                },
            )
            legacy.version = 13
        } finally {
            legacy.close()
        }

        val database =
            Room.databaseBuilder(context, RedCodeDatabase::class.java, v3Name)
                .addMigrations(*REDCODE_DATABASE_MIGRATIONS)
                .allowMainThreadQueries()
                .build()
        try {
            val local = RoomChatRepository(database.chatDao())
            val message = local.findMessage("m-sys")!!
            assertEquals("system", message.messageType)
            assertEquals(MessageSystemEvent("group_announcement", "updated", "user-admin"), message.systemEvent)
            assertTrue(message.isSystemNotice)
            val summary = database.chatDao().findSummary("room-g")
            assertEquals(false, summary?.markedUnread)
            assertNull(summary?.lastMessageType)
        } finally {
            database.close()
        }
        val reopened = SQLiteDatabase.openDatabase(context.getDatabasePath(v3Name).path, null, SQLiteDatabase.OPEN_READONLY)
        try {
            assertEquals(17, reopened.version)
        } finally {
            reopened.close()
        }
    }

    internal companion object {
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
