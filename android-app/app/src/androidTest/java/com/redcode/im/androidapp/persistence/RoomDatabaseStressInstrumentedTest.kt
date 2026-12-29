package com.redcode.im.androidapp.persistence

import android.content.Context
import androidx.room.Room
import androidx.test.core.app.ApplicationProvider
import androidx.test.ext.junit.runners.AndroidJUnit4
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import java.time.Instant
import java.util.UUID
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import org.junit.After
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith

/**
 * 真机 Room 并发压测：模拟“加载更早 + WS 新消息 + 发送 + 会话摘要更新”同时写库。
 * 复现历史问题“滚动消息列表出现数据库权限/数据库异常”。
 */
@RunWith(AndroidJUnit4::class)
class RoomDatabaseStressInstrumentedTest {
    private lateinit var dbName: String
    private lateinit var database: RedCodeDatabase

    @Before
    fun setUp() {
        dbName = "room-stress-${UUID.randomUUID()}.db"
        database =
            Room
                .databaseBuilder(
                    ApplicationProvider.getApplicationContext<Context>(),
                    RedCodeDatabase::class.java,
                    dbName,
                )
                .build()
    }

    @After
    fun tearDown() {
        database.close()
        ApplicationProvider.getApplicationContext<Context>().deleteDatabase(dbName)
    }

    @Test
    fun concurrentChatWritesDoNotRaiseDatabaseErrors() =
        runBlocking {
            val repository = RoomChatRepository(database.chatDao(), maxMessagesPerRoom = 200)
            repository.upsertSummary(
                ChatSummary(
                    roomId = "room-stress",
                    title = "Stress",
                    roomType = ChatRoomType.Direct,
                    lastMessagePreview = "seed",
                    updatedAt = Instant.ofEpochMilli(1),
                ),
            )

            val jobs =
                (0 until 160).map { index ->
                    async(Dispatchers.IO) {
                        when (index % 6) {
                            0 ->
                                repository.replaceMessages(
                                    roomId = "room-stress",
                                    messages =
                                        (0 until 30).map { offset ->
                                            stressMessage(
                                                id = "batch-$index-$offset",
                                                createdAtMillis = index * 1_000L + offset,
                                            )
                                        },
                                )
                            1 ->
                                repository.applyIncomingMessage(
                                    stressMessage(
                                        id = "incoming-$index",
                                        createdAtMillis = 1_000_000L + index,
                                    ),
                                    currentUserId = "me",
                                )
                            2 ->
                                repository.sendText(
                                    roomId = "room-stress",
                                    senderId = "me",
                                    senderName = "Me",
                                    text = "stress $index",
                                )
                            3 ->
                                repository.updateSummary("room-stress") {
                                    it.copy(unreadCount = it.unreadCount + 1)
                                }
                            4 -> repository.searchMessages("room-stress", "batch")
                            5 -> repository.markRead("room-stress")
                        }
                    }
                }
            jobs.awaitAll()

            val messages = repository.messages("room-stress").first()
            assertTrue(messages.isNotEmpty())
            assertTrue("并发写入后应遵守每会话缓存上限", messages.size <= 200)
        }

    private fun stressMessage(id: String, createdAtMillis: Long): ChatMessage =
        ChatMessage(
            id = id,
            roomId = "room-stress",
            senderId = "me",
            senderName = "Me",
            text = "message $id",
            status = MessageStatus.Sent,
            createdAt = Instant.ofEpochMilli(createdAtMillis),
        )
}
