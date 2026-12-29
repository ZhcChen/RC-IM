package com.redcode.im.androidapp.realtime

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageSystemEvent
import com.redcode.im.androidapp.core.model.isSystemNotice
import com.redcode.im.androidapp.core.model.systemEvent
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.e2ee.E2eeMessageSource
import com.redcode.im.androidapp.e2ee.E2eeRoomEventHandling
import com.redcode.im.androidapp.e2ee.IncomingChatMessageResolver
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonPrimitive
import java.time.Instant
import com.redcode.im.androidapp.core.model.visibleText
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test

class RealtimeEventProcessorTest {
    private val json = Json { ignoreUnknownKeys = true }

    @Test fun pollMetadataAndUpdatesReachActiveCards() = runTest {
        val cache = FakeChatCache()
        var revisions = 0
        val processor = RealtimeEventProcessor(cache, FakeContactsRepository(), { "me" }, refreshPolls = { revisions++ })
        processor.handle(event("""{"type":"message","message_id":"m","room_id":"r","sender_id":"u","content":"Q","parts":[{"part_type":"text","text":"Q","extra":{"poll_id":"p"}}]}"""))
        assertEquals("p", cache.messages.single().parts.single().pollId)
        processor.handle(event("""{"type":"poll_update","room_id":"r","poll_id":"p"}"""))
        assertEquals(1, revisions)
    }

    @Test fun groupAnnouncementSystemMessageKeepsTypeAndExtra() = runTest {
        val cache = FakeChatCache()
        processor(cache).handle(
            event(
                """{"type":"message","message_id":"s","room_id":"r","sender_id":"u","message_type":"system",""" +
                    """"content":"Ana actualizó el anuncio del grupo","parts":[{"part_type":"text","text":"Ana actualizó el anuncio del grupo",""" +
                    """"extra":{"system_event":"group_announcement","action":"updated","actor_id":"u"}}]}""",
            ),
        )
        val message = cache.messages.single()
        assertEquals("system", message.messageType)
        assertEquals(MessageSystemEvent("group_announcement", "updated", "u"), message.systemEvent)
        assertTrue(message.isSystemNotice)
    }

    @Test
    fun messageEvent_isMappedAndDelegatedToChatCache() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache)

            processor.handle(
                event(
                    """
                    {
                      "type":"message",
                      "message_id":"m-1",
                      "room_id":"room-1",
                      "sender_id":"user-a",
                      "sender_username":"alice",
                      "content":"hello",
                      "timestamp":"2026-07-05T00:00:00Z"
                    }
                    """.trimIndent(),
                ),
            )

            val message = cache.messages.single()
            assertEquals("m-1", message.id)
            assertEquals("room-1", message.roomId)
            assertEquals("alice", message.senderName)
            assertEquals("hello", message.text)
            assertEquals(Instant.parse("2026-07-05T00:00:00Z"), message.createdAt)
            assertEquals("user-me", cache.currentUserIds.single())
        }

    @Test
    fun messageEvent_carriesRoomSeqAndOmitsItForLegacyFrames() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache)
            processor.handle(event("""{"type":"message","message_id":"m-1","room_id":"r","sender_id":"u","content":"a","room_seq":42}"""))
            processor.handle(event("""{"type":"message","message_id":"m-2","room_id":"r","sender_id":"u","content":"b"}"""))
            processor.handle(event("""{"type":"message","message_id":"m-3","room_id":"r","sender_id":"u","content":"c","room_seq":0}"""))
            assertEquals(listOf<Long?>(42L, null, null), cache.messages.map { it.roomSeq })
        }

    @Test
    fun messageEvent_carriesMentionFieldsAndDefaultsWhenAbsent() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache)
            processor.handle(event("""{"type":"message","message_id":"m-1","room_id":"r","sender_id":"u","content":"@me","mentioned_user_ids":["user-me","u2"],"mention_all":true}"""))
            // 旧服务端 / 没有 @ 的帧：缺省按没有 @；字段为 null 或类型不符也不影响消息。
            processor.handle(event("""{"type":"message","message_id":"m-2","room_id":"r","sender_id":"u","content":"b"}"""))
            processor.handle(event("""{"type":"message","message_id":"m-3","room_id":"r","sender_id":"u","content":"c","mentioned_user_ids":null,"mention_all":null}"""))
            assertEquals(listOf("user-me", "u2"), cache.messages[0].mentionedUserIds)
            assertTrue(cache.messages[0].mentionAll)
            assertEquals(emptyList<String>(), cache.messages[1].mentionedUserIds)
            assertFalse(cache.messages[1].mentionAll)
            assertEquals(emptyList<String>(), cache.messages[2].mentionedUserIds)
            assertEquals(3, cache.messages.size)
        }

    @Test
    fun messageReadBySelf_recomputesMentionsFromReadUntilAt() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache)
            processor.handle(event("""{"type":"message_read","room_id":"room-1","message_id":"m-1","reader_id":"user-me","unread_count":3,"read_until_at":"2026-11-24T10:00:00Z"}"""))
            // 没带 read_until_at（旧服务端）且本地无未读 @ 时不重算不补拉；完全已读走清零。
            processor.handle(event("""{"type":"message_read","room_id":"room-2","message_id":"m-1","reader_id":"user-me","unread_count":3}"""))
            processor.handle(event("""{"type":"message_read","room_id":"room-3","message_id":"m-1","reader_id":"user-me","unread_count":0,"read_until_at":"2026-11-24T10:00:00Z"}"""))
            assertEquals(listOf("room-1:2026-11-24T10:00:00Z:user-me"), cache.mentionRecomputes)
            assertEquals(listOf("room-3"), cache.markReadRooms)
            assertEquals(0, cache.resyncRequests)
        }

    @Test
    fun messageReadBySelf_missingOrInvalidReadUntilAt_resyncsChatsWhenUnreadMentionsExist() =
        runTest {
            val cache = FakeChatCache()
            cache.unreadMentionRooms += "room-1"
            cache.unreadMentionRooms += "room-2"
            val processor = processor(cache)
            processor.handle(event("""{"type":"message_read","room_id":"room-1","message_id":"m-1","reader_id":"user-me","unread_count":2}"""))
            processor.handle(event("""{"type":"message_read","room_id":"room-2","message_id":"m-2","reader_id":"user-me","unread_count":1,"read_until_at":"not-a-timestamp"}"""))
            // 无未读 @ 的会话不触发补拉。
            processor.handle(event("""{"type":"message_read","room_id":"room-3","message_id":"m-3","reader_id":"user-me","unread_count":1}"""))
            assertEquals(2, cache.resyncRequests)
        }

    @Test
    fun messageReadBySelf_ignoresStaleOwnReadWhenCacheRejectsWatermark() =
        runTest {
            val cache = FakeChatCache()
            cache.rejectOwnReadRooms += "room-stale"
            val processor = processor(cache)
            processor.handle(event("""{"type":"message_read","room_id":"room-stale","message_id":"m-old","reader_id":"user-me","unread_count":4,"read_until_at":"2026-11-24T09:00:00Z"}"""))
            assertTrue(cache.partialReads.isEmpty())
            assertTrue(cache.mentionRecomputes.isEmpty())
            assertTrue(cache.markReadRooms.isEmpty())
        }

    @Test
    fun messageEvent_withPartsPreservesAttachmentMetadata() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache)

            processor.handle(
                event(
                    """
                    {
                      "type":"message",
                      "message_id":"m-1",
                      "room_id":"room-1",
                      "sender_id":"user-a",
                      "sender_username":"alice",
                      "content":"caption [图片]",
                      "timestamp":"2026-07-05T00:00:00Z",
                      "parts":[
                        {"position":0,"part_type":"text","text":"caption"},
                        {
                          "position":1,
                          "part_type":"image",
                          "attachment":{
                            "key":"messages/room-1/images_20260705/a.png",
                            "name":"a.png",
                            "mime":"image/png",
                            "size":128,
                            "width":16,
                            "height":16
                          }
                        }
                      ]
                    }
                    """.trimIndent(),
                ),
            )

            val imagePart = cache.messages.single().parts.single { it.type == MessagePartType.Image }
            assertEquals("messages/room-1/images_20260705/a.png", imagePart.attachment?.key)
            assertEquals("a.png", imagePart.attachment?.name)
            assertEquals(128L, imagePart.attachment?.size)
        }

    @Test
    fun messageEvent_mapsMediaPartTypesAndQuotedUnknownMessages() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache)
            processor.handle(
                event(
                    """
                    {"type":"message","message_id":"m-q","room_id":"room-1","sender_id":"user-a","content":"",
                     "timestamp":"2026-11-20T10:00:00Z",
                     "parts":[
                       {"position":0,"part_type":"video","attachment":{"key":"k/v.mp4"}},
                       {"position":1,"part_type":"voice","attachment":{"key":"k/a.m4a"}},
                       {"position":2,"part_type":"file","attachment":{"key":"k/f.pdf"}}
                     ],
                     "quoted_message":{"message_id":"q1","room_id":"room-1","sender_id":"user-b","sender_nickname":"Bea",
                       "message_type":"hologram","timestamp":"2026-11-20T09:00:00Z","parts":[{"position":0,"part_type":"text","text":""}]}}
                    """.trimIndent(),
                ),
            )
            processor.handle(
                event(
                    """
                    {"type":"message","message_id":"m-q2","room_id":"room-1","sender_id":"user-a","content":"re",
                     "timestamp":"2026-11-20T10:01:00Z",
                     "quoted_message":{"id":"q2","sender_id":"user-b","is_deleted":true}}
                    """.trimIndent(),
                ),
            )
            val first = cache.messages.first { it.id == "m-q" }
            assertEquals(listOf(MessagePartType.Video, MessagePartType.Audio, MessagePartType.File), first.parts.map { it.type })
            assertEquals("q1", first.quotedMessage?.id)
            assertTrue(first.quotedMessage?.text.orEmpty().isNotBlank())
            assertEquals(true, cache.messages.first { it.id == "m-q2" }.quotedMessage?.isDeleted)
        }

    /** 011 T032：贴纸正文与普通图片同为 `[图片]`；引用贴纸按部件 `extra.sticker` 显示为贴纸占位。 */
    @Test
    fun messageEvent_quotedStickerUsesStickerPlaceholderFromExtra() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache)
            val sticker = """{"sticker":{"pack_id":"0b8a3c1e-7d2f-4c55-9a61-3f0e2d1c4b5a","item_id":"9f1e2d3c-4b5a-4c69-8d7e-6f5a4b3c2d1e"}}"""
            processor.handle(
                event(
                    """
                    {"type":"message","message_id":"m-qs","room_id":"room-1","sender_id":"user-a","content":"jaja",
                     "timestamp":"2026-11-21T10:00:00Z",
                     "quoted_message":{"message_id":"q-s","room_id":"room-1","sender_id":"user-b","content":"[图片]","message_type":"image",
                       "parts":[{"position":0,"part_type":"image","attachment":{"key":"messages/room-1/s.webp"},"extra":$sticker}]}}
                    """.trimIndent(),
                ),
            )
            processor.handle(
                event(
                    """
                    {"type":"message","message_id":"m-qi","room_id":"room-1","sender_id":"user-a","content":"ok",
                     "timestamp":"2026-11-21T10:01:00Z",
                     "quoted_message":{"message_id":"q-i","room_id":"room-1","sender_id":"user-b","content":"[图片]","message_type":"image",
                       "parts":[{"position":0,"part_type":"image","attachment":{"key":"messages/room-1/i.jpg"}}]}}
                    """.trimIndent(),
                ),
            )
            assertEquals("[Sticker]", cache.messages.first { it.id == "m-qs" }.quotedMessage?.text)
            assertEquals("[图片]", cache.messages.first { it.id == "m-qi" }.quotedMessage?.text)
        }

    @Test
    fun messageEvent_parsesRfc3339OffsetTimestamp() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache)

            processor.handle(
                event(
                    """
                    {
                      "type":"message",
                      "message_id":"m-ts",
                      "room_id":"room-1",
                      "sender_id":"user-a",
                      "content":"hello",
                      "timestamp":"2026-08-13T08:30:09.868495+00:00"
                    }
                    """.trimIndent(),
                ),
            )

            assertEquals(Instant.parse("2026-08-13T08:30:09.868495Z"), cache.messages.single().createdAt)
        }

    @Test
    fun encryptedMessageEventUsesSharedWebSocketResolverBeforeCaching() =
        runTest {
            val cache = FakeChatCache()
            val resolver = RecordingIncomingResolver()
            val processor = processor(cache, incomingResolver = resolver)

            processor.handle(
                event(
                    """
                    {
                      "type":"message",
                      "message_id":"m-secret",
                      "room_id":"room-1",
                      "sender_id":"user-a",
                      "encrypted_content":"CQ==",
                      "encryption_metadata":{
                        "protocol":"mls",
                        "version":1,
                        "epoch":1,
                        "sender_device_id":"device-a",
                        "content_type":"application",
                        "control_message_id":"commit-1"
                      },
                      "timestamp":"2026-08-05T00:00:00Z"
                    }
                    """.trimIndent(),
                ),
            )

            assertEquals("decrypted websocket", cache.messages.single().text)
            assertEquals(listOf(E2eeMessageSource.WebSocket), resolver.sources)
            assertEquals("CQ==", resolver.messages.single().encryptedContent)
        }

    @Test
    fun messageReadUpdateRoomAndFriendEvents_callExpectedRepositories() =
        runTest {
            val cache = FakeChatCache()
            val contacts = FakeContactsRepository()
            val processor = processor(cache = cache, contacts = contacts)

            processor.handle(event("""{"type":"message_read","room_id":"room-1","reader_id":"user-me"}"""))
            processor.handle(event("""{"type":"message_update","room_id":"room-1","message_id":"m-1","is_deleted":true}"""))
            processor.handle(
                event(
                    """{"type":"message_update","room_id":"room-1","message_id":"m-2","update_type":"edited","content":"修改后的消息","edited_at":"2026-07-05T00:01:00Z"}""",
                ),
            )
            processor.handle(
                event(
                    """{"type":"pin_update","room_id":"room-1","message_id":"m-1","is_pinned":true,"pinned_at":"2026-07-05T00:00:00Z","pinned_by":"user-me"}""",
                ),
            )
            processor.handle(
                event(
                    """{"type":"reaction_update","room_id":"room-1","message_id":"m-1","reaction_key":"👍","user_id":"user-me","action":"add"}""",
                ),
            )
            processor.handle(event("""{"type":"room_updated","room_id":"room-1"}"""))
            processor.handle(event("""{"type":"room_history_cleared","room_id":"room-1"}"""))
            processor.handle(event("""{"type":"friend_request_update","pending_count":3}"""))

            assertEquals(listOf("room-1"), cache.markReadRooms)
            assertEquals(listOf("room-1:m-1"), cache.deletedMessages)
            assertEquals(listOf("room-1:m-2:修改后的消息:2026-07-05T00:01:00Z"), cache.editedMessages)
            assertEquals(listOf("room-1:m-1:true:user-me"), cache.pinUpdates)
            assertEquals(listOf("room-1:m-1:👍:user-me:true:user-me"), cache.reactionUpdates)
            assertEquals(1, cache.refreshCount)
            assertEquals(listOf("room-1"), cache.removedRooms)
            assertEquals(1, contacts.refreshFriendRequestsCount)
        }

    @Test
    fun friendshipDeletedEvent_refreshesContactsSoRemarksDisappear() =
        runTest {
            val contacts = FakeContactsRepository()
            val processor = RealtimeEventProcessor(FakeChatCache(), contacts, { "user-me" })

            processor.handle(event("""{"type":"friendship_deleted","user_id":"u-1"}"""))

            assertEquals(1, contacts.refreshContactsCount)
        }

    /** 011 T052（W5）：对方删好友——合并重读会话列表，并把对方 id 通知打开中的私聊（重读“对方已删除你”）。 */
    @Test
    fun friendshipDeletedEvent_resyncsChatsAndSignalsOpenDirectChat() =
        runTest {
            val cache = FakeChatCache()
            val contacts = FakeContactsRepository()
            val peers = mutableListOf<String>()
            val processor =
                RealtimeEventProcessor(
                    chatCache = cache,
                    contactsRepository = contacts,
                    currentUserIdProvider = { "user-me" },
                    peerSignals = { peers += it },
                )

            processor.handle(event("""{"type":"friendship_deleted","user_id":"u-1"}"""))

            assertEquals(1, contacts.refreshContactsCount)
            assertEquals(1, cache.resyncRequests)
            assertEquals(listOf("u-1"), peers)
            assertNull(processor.lastError)
        }

    /** D14：对方“正在输入”只转给会话页，不触发重读会话列表等副作用；字段不全的事件丢弃。 */
    @Test
    fun typingUpdate_isForwardedToSignalsWithoutSideEffects() =
        runTest {
            val cache = FakeChatCache()
            val typing = mutableListOf<TypingUpdate>()
            val processor =
                RealtimeEventProcessor(
                    chatCache = cache,
                    contactsRepository = FakeContactsRepository(),
                    currentUserIdProvider = { "user-me" },
                    typingSignals = { typing += it },
                )

            processor.handle(event("""{"type":"typing_update","room_id":"r1","user_id":"u1","is_typing":true,"expires_in_ms":6000}"""))
            processor.handle(event("""{"type":"typing_update","room_id":"r1","user_id":"u1","is_typing":false,"expires_in_ms":0}"""))
            processor.handle(event("""{"type":"typing_update","room_id":"r1","is_typing":true}"""))

            assertEquals(listOf(TypingUpdate("r1", "u1", true, 6000), TypingUpdate("r1", "u1", false, 0)), typing)
            assertEquals(0, cache.resyncRequests)
            assertNull(processor.lastError)
        }

    /** 011 T052：群名 / 头像变化时重读群资料（写入房间仓储，打开中的群资料页随之更新）；私聊不请求群资料。 */
    @Test
    fun roomUpdated_refreshesGroupRoomForOpenProfile() =
        runTest {
            val cache = FakeChatCache()
            val rooms = mutableListOf<String>()
            val processor =
                RealtimeEventProcessor(
                    chatCache = cache,
                    contactsRepository = FakeContactsRepository(),
                    currentUserIdProvider = { "user-me" },
                    refreshGroupRoom = { rooms += it },
                )

            processor.handle(event("""{"type":"room_updated","room_id":"g-1","room_name":"新群名","room_type":"group","avatar_url":"https://x/a.png"}"""))
            processor.handle(event("""{"type":"room_updated","room_id":"d-1","room_type":"direct"}"""))
            processor.handle(event("""{"type":"room_updated","room_id":"g-2"}"""))

            assertEquals(listOf("g-1", "g-2"), rooms)
            assertEquals(3, cache.resyncRequests)
            assertNull(processor.lastError)
        }

    @Test
    fun chatFoldersUpdate_refreshesFoldersIncrementally() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache)
            processor.handle(event("""{"type":"chat_folders_update","folders":[{"id":"f1","name":"VIP"}]}"""))
            assertEquals(1, cache.folderRefreshCount)
            assertEquals(0, cache.refreshCount)
            assertEquals(null, processor.lastError)
        }

    @Test
    fun userSettingsUpdate_forwardsPayloadAndRefreshesChatsOnlyAfterNotificationReset() =
        runTest {
            val cache = FakeChatCache()
            val received = mutableListOf<kotlinx.serialization.json.JsonObject>()
            val processor = RealtimeEventProcessor(cache, FakeContactsRepository(), { "me" }, applyUserSettings = { received += it })
            processor.handle(event("""{"type":"user_settings_update","notify_private":false,"room_notifications_reset":false}"""))
            assertEquals(1, received.size)
            assertEquals(0, cache.refreshCount)
            processor.handle(event("""{"type":"user_settings_update","room_notifications_reset":true}"""))
            assertEquals(2, received.size)
            assertEquals(1, cache.refreshCount)
            assertEquals(null, processor.lastError)
        }

    @Test
    fun roomMarkedUnreadUpdate_appliesMarksAndReadAllFromOtherDevices() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache)
            // 其它设备标为未读 / 取消标记。
            processor.handle(event("""{"type":"room_marked_unread_update","room_ids":["r1","r2"],"marked_unread":true,"marked_unread_at":"2026-11-20T10:00:00+00:00","read_all":false}"""))
            processor.handle(event("""{"type":"room_marked_unread_update","room_ids":["r1"],"marked_unread":false,"marked_unread_at":null,"read_all":false}"""))
            assertEquals(listOf("r1:true", "r2:true", "r1:false"), cache.markedUnreadUpdates)
            assertEquals(0, cache.markAllReadCount)
            // 全部已读：本机所有会话清零，不逐个处理 room_ids。
            processor.handle(event("""{"type":"room_marked_unread_update","room_ids":["r2"],"marked_unread":false,"marked_unread_at":null,"read_all":true}"""))
            assertEquals(1, cache.markAllReadCount)
            assertEquals(3, cache.markedUnreadUpdates.size)
            // 缺字段、空数组的事件直接忽略，不报错。
            processor.handle(event("""{"type":"room_marked_unread_update"}"""))
            processor.handle(event("""{"type":"room_marked_unread_update","room_ids":[],"marked_unread":true}"""))
            assertEquals(3, cache.markedUnreadUpdates.size)
            assertEquals(null, processor.lastError)
        }

    @Test
    fun groupInvitationEvent_refreshesInvitationsAndUnknownTypesAreIgnored() =
        runTest {
            val cache = FakeChatCache()
            var invitationRefreshes = 0
            val contacts = FakeContactsRepository()
            val processor =
                RealtimeEventProcessor(cache, contacts, { "user-me" }, refreshGroupInvitations = { invitationRefreshes++ })

            processor.handle(
                event(
                    """{"type":"group_invitation","invitation_id":"i-1","room_id":"r-1","room_name":"G","inviter_id":"u","inviter_name":"Ann"}""",
                ),
            )
            assertEquals(1, invitationRefreshes)

            processor.handle(event("""{"type":"some_future_event","room_id":"r-1"}"""))
            assertEquals(1, invitationRefreshes)
            assertEquals(0, contacts.refreshFriendRequestsCount)
            assertEquals(0, cache.refreshCount)
            assertEquals(null, processor.lastError)
        }

    @Test
    fun messageReadByOther_passesWatermarkToCache_andToleratesMissingFields() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache)

            // 新契约：带水位时间 read_until_at（ISO8601，含微秒与时区）。
            processor.handle(
                event(
                    """{"type":"message_read","room_id":"room-1","message_id":"m-2","reader_id":"user-other","read_at":"2026-11-24T10:00:05Z","read_until_at":"2026-11-24T09:59:58.123456+00:00"}""",
                ),
            )
            // 旧服务端：没有 read_until_at，交给缓存按点名消息的本地时间推断。
            processor.handle(event("""{"type":"message_read","room_id":"room-1","message_id":"m-1","reader_id":"user-other","read_at":"2026-11-24T10:00:05Z"}"""))
            // 字段为 null（protobuf optional 缺失还原的形状）同样视为缺失。
            processor.handle(event("""{"type":"message_read","room_id":"room-1","message_id":"m-3","reader_id":"user-other","read_until_at":null,"unread_count":null}"""))

            assertEquals(
                listOf(
                    "room-1:m-2:2026-11-24T09:59:58.123456Z:user-me",
                    "room-1:m-1:null:user-me",
                    "room-1:m-3:null:user-me",
                ),
                cache.othersReads,
            )
            // 他人已读不清本人未读。
            assertEquals(emptyList<String>(), cache.markReadRooms)
        }

    @Test
    fun messageReadBySelf_usesUnreadCountWhenPresent() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache)

            processor.handle(event("""{"type":"message_read","room_id":"room-1","message_id":"m-1","reader_id":"user-me","unread_count":3}"""))
            processor.handle(event("""{"type":"message_read","room_id":"room-2","message_id":"m-9","reader_id":"user-me","unread_count":0}"""))
            processor.handle(event("""{"type":"message_read","room_id":"room-3","message_id":"m-8","reader_id":"user-me"}"""))

            // 015 FR-024：部分已读一次覆盖为剩余数（不先清零，通知只撤已读部分）；0 或缺失时清零。
            assertEquals(listOf("room-2", "room-3"), cache.markReadRooms)
            assertEquals(listOf("room-1:3"), cache.partialReads)
            assertEquals(emptyList<String>(), cache.unreadUpdates)
            assertEquals(emptyList<String>(), cache.othersReads)
        }

    @Test
    fun messageReadForOtherUserAndInvalidPayloads_areIgnored() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache)

            processor.handle(event("""{"type":"message_read","room_id":"room-1","reader_id":"user-other"}"""))
            processor.handle(event("""{"type":"message","room_id":"room-1"}"""))
            processor.handle(event("""{"type":"message_update","room_id":"room-1","message_id":"m-1","is_deleted":false}"""))

            assertEquals(emptyList<String>(), cache.markReadRooms)
            assertEquals(emptyList<ChatMessage>(), cache.messages)
            assertEquals(emptyList<String>(), cache.deletedMessages)
        }

    @Test
    fun messageUpdateDeletedWithRecalledByAdminMarksAdminRecall() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache = cache)

            processor.handle(event("""{"type":"message_update","room_id":"room-1","message_id":"m-1","update_type":"deleted","recalled_by_admin":true,"recalled_by":"user-admin"}"""))
            processor.handle(event("""{"type":"message_update","room_id":"room-1","message_id":"m-2","update_type":"deleted","recalled_by_admin":false}"""))
            // 旧服务端缺字段按 false。
            processor.handle(event("""{"type":"message_update","room_id":"room-1","message_id":"m-3","update_type":"deleted"}"""))

            assertEquals(listOf("room-1:m-1"), cache.adminRecalledMessages)
            assertEquals(listOf("room-1:m-2", "room-1:m-3"), cache.deletedMessages)
        }

    @Test
    fun groupMemberChangedRefreshesMembersAndReconcilesE2ee() =
        runTest {
            val rooms = mutableListOf<String>()
            val refreshed = mutableListOf<String>()
            val processor = processor(
                cache = FakeChatCache(),
                roomEvents = E2eeRoomEventHandling { roomId -> rooms += roomId },
                refreshRoomMembers = { roomId -> refreshed += roomId },
            )

            processor.handle(
                event(
                    """{"type":"group_member_changed","room_id":"room-1","member_id":"user-b","action":"removed"}""",
                ),
            )

            assertEquals(listOf("room-1"), refreshed)
            assertEquals(listOf("room-1"), rooms)
        }

    /** 011 T044：本人被踢出群——群立即出列表、通知打开中的会话，不再请求成员（服务端会拒绝），E2EE 照常 reconcile。 */
    @Test
    fun selfKicked_removesRoomSignalsAndResyncsWithoutFetchingMembers() =
        runTest {
            val cache = FakeChatCache()
            val reconciled = mutableListOf<String>()
            val refreshed = mutableListOf<String>()
            val signals = mutableListOf<GroupRealtimeSignal>()
            val processor =
                RealtimeEventProcessor(
                    chatCache = cache,
                    contactsRepository = FakeContactsRepository(),
                    currentUserIdProvider = { "user-me" },
                    roomEvents = E2eeRoomEventHandling { reconciled += it },
                    refreshRoomMembers = { refreshed += it; error("forbidden") },
                    groupSignals = { signals += it },
                )

            for (change in listOf("kicked", "left")) {
                processor.handle(event("""{"type":"group_member_changed","room_id":"room-$change","member_id":"user-me","change_type":"$change"}"""))
            }

            assertEquals(listOf("room-kicked", "room-left"), cache.removedRooms)
            assertEquals(
                listOf(
                    GroupRealtimeSignal("room-kicked", GroupRealtimeSignal.Kind.RemovedSelf),
                    GroupRealtimeSignal("room-left", GroupRealtimeSignal.Kind.RemovedSelf),
                ),
                signals,
            )
            assertTrue(refreshed.isEmpty())
            assertEquals(listOf("room-kicked", "room-left"), reconciled)
            assertEquals(2, cache.resyncRequests)
            assertNull(processor.lastError)
        }

    /** 其他成员变化：成员重读失败不再吞掉后面的 E2EE reconcile；本人禁言 / 解禁重读群设置；列表走合并重读。 */
    @Test
    fun otherMemberChange_refreshesMembersResyncsAndSelfMuteReloadsSettings() =
        runTest {
            val cache = FakeChatCache()
            val reconciled = mutableListOf<String>()
            val settings = mutableListOf<String>()
            val signals = mutableListOf<GroupRealtimeSignal>()
            val processor =
                RealtimeEventProcessor(
                    chatCache = cache,
                    contactsRepository = FakeContactsRepository(),
                    currentUserIdProvider = { "user-me" },
                    roomEvents = E2eeRoomEventHandling { reconciled += it },
                    refreshRoomMembers = { error("offline") },
                    refreshGroupSettings = { settings += it },
                    groupSignals = { signals += it },
                )

            processor.handle(event("""{"type":"group_member_changed","room_id":"room-1","member_id":"user-b","change_type":"role_changed","new_role":"admin"}"""))
            processor.handle(event("""{"type":"group_member_changed","room_id":"room-1","member_id":"user-me","change_type":"muted"}"""))
            processor.handle(event("""{"type":"group_member_changed","room_id":"room-1","member_id":"user-b","change_type":"kicked"}"""))

            assertTrue(cache.removedRooms.isEmpty())
            assertEquals(listOf("room-1", "room-1", "room-1"), reconciled)
            assertEquals(listOf("room-1"), settings)
            assertEquals(List(3) { GroupRealtimeSignal("room-1", GroupRealtimeSignal.Kind.Members) }, signals)
            assertEquals(3, cache.resyncRequests)
            assertNull(processor.lastError)
        }

    /** 011 T045：群主转让、群设置、群公告事件刷新仓储并通知打开中的页面。 */
    @Test
    fun ownerSettingsAndAnnouncementEvents_refreshRepositoryAndSignal() =
        runTest {
            val calls = mutableListOf<String>()
            val signals = mutableListOf<GroupRealtimeSignal>()
            val processor =
                RealtimeEventProcessor(
                    chatCache = FakeChatCache(),
                    contactsRepository = FakeContactsRepository(),
                    currentUserIdProvider = { "user-me" },
                    refreshRoomMembers = { calls += "members:$it" },
                    refreshGroupRoom = { calls += "room:$it" },
                    refreshGroupSettings = { calls += "settings:$it" },
                    groupSignals = { signals += it },
                )

            processor.handle(event("""{"type":"group_owner_transferred","room_id":"room-1","old_owner_id":"user-me","new_owner_id":"user-b"}"""))
            processor.handle(event("""{"type":"group_settings_updated","room_id":"room-1","global_mute_enabled":true}"""))
            processor.handle(event("""{"type":"group_announcement_updated","room_id":"room-1","content":"hola","updated_by":"user-b","updated_at":"2026-12-01T00:00:00Z"}"""))

            assertEquals(listOf("room:room-1", "members:room-1", "settings:room-1"), calls)
            assertEquals(
                listOf(GroupRealtimeSignal.Kind.OwnerTransferred, GroupRealtimeSignal.Kind.Settings, GroupRealtimeSignal.Kind.Announcement),
                signals.map { it.kind },
            )
            assertNull(processor.lastError)
        }

    /** 011 T044：`user_banned` 指向本人才结束会话。 */
    @Test
    fun userBanned_endsSessionOnlyForCurrentUser() =
        runTest {
            var banned = 0
            val processor =
                RealtimeEventProcessor(
                    chatCache = FakeChatCache(),
                    contactsRepository = FakeContactsRepository(),
                    currentUserIdProvider = { "user-me" },
                    onUserBanned = { banned++ },
                )

            processor.handle(event("""{"type":"user_banned","user_id":"someone-else","reason":"x"}"""))
            assertEquals(0, banned)
            processor.handle(event("""{"type":"user_banned","user_id":"user-me","reason":"管理员封禁"}"""))
            assertEquals(1, banned)
        }

    /** 011 T044：列表类事件走合并入口（不在事件循环里直接 refreshChats）。 */
    @Test
    fun listEvents_useCoalescedResync() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache)
            processor.handle(event("""{"type":"room_created","room_id":"room-1"}"""))
            processor.handle(event("""{"type":"room_updated","room_id":"room-1"}"""))
            processor.handle(event("""{"type":"friend_profile_updated","user_id":"user-b"}"""))
            processor.handle(event("""{"type":"user_settings_update","room_notifications_reset":true}"""))
            assertEquals(4, cache.resyncRequests)
            assertEquals(4, cache.refreshCount)
        }

    @Test
    fun unknownMessageAndPartTypesSurviveResolverRoundTripWithRawJson() =
        runTest {
            val cache = FakeChatCache()
            val resolver = RecordingIncomingResolver(passThrough = true)
            val processor = processor(cache, incomingResolver = resolver)

            processor.handle(
                event(
                    """{"type":"message","message_id":"m-1","room_id":"room-1","sender_id":"user-a","content":"",
                       "message_type":"hologram","future_field":true,
                       "parts":[{"position":0,"part_type":"orb","attachment":{"key":"k/1"}}]}""",
                ),
            )
            processor.handle(
                event(
                    """{"type":"message","message_id":"m-2","room_id":"room-1","sender_id":"user-a","content":"Actualiza",
                       "message_type":"hologram"}""",
                ),
            )

            // 解析器拿到的 Backend 消息保留原始 part_type 与原始 JSON。
            assertEquals("orb", resolver.messages.first().parts.single().partType)
            assertEquals("hologram", resolver.messages.first().messageType)
            val unsupported = cache.messages[0]
            assertEquals("hologram", unsupported.messageType)
            assertEquals("orb", unsupported.parts.single().rawType)
            assertTrue(unsupported.isUnsupported)
            assertEquals("当前版本不支持此消息", unsupported.visibleText())
            assertTrue(unsupported.rawJson!!.contains("future_field"))
            val withText = cache.messages[1]
            assertFalse(withText.isUnsupported)
            assertEquals("Actualiza", withText.visibleText())
            assertNull(processor.lastError)
        }

    @Test
    fun unknownEventsAndMessagesMissingRequiredFieldsAreSkippedWithoutError() =
        runTest {
            val cache = FakeChatCache()
            val processor = processor(cache)

            processor.handle(event("""{"type":"future_event_v9","room_id":"room-1","blob":{"a":[1,2]}}"""))
            processor.handle(event("""{"type":"message","room_id":"room-1","sender_id":"user-a","content":"no id"}"""))
            processor.handle(event("""{"type":"message","message_id":"m-x","sender_id":"user-a","content":"no room"}"""))
            processor.handle(event("""{"type":"message","message_id":"m-ok","room_id":"room-1","sender_id":"user-a","content":"ok"}"""))

            assertEquals(listOf("m-ok"), cache.messages.map { it.id })
            assertNull(processor.lastError)
        }

    @Test
    fun repositoryFailures_areCapturedWithoutThrowing() =
        runTest {
            val processor = processor(FakeChatCache(shouldFail = true))

            processor.handle(event("""{"type":"room_created","room_id":"room-1"}"""))

            assertNotNull(processor.lastError)
        }

    private fun processor(
        cache: FakeChatCache,
        contacts: FakeContactsRepository = FakeContactsRepository(),
        incomingResolver: IncomingChatMessageResolver? = null,
        roomEvents: E2eeRoomEventHandling? = null,
        refreshRoomMembers: suspend (String) -> Unit = {},
    ): RealtimeEventProcessor =
        RealtimeEventProcessor(
            chatCache = cache,
            contactsRepository = contacts,
            currentUserIdProvider = { "user-me" },
            incomingResolver = incomingResolver,
            roomEvents = roomEvents ?: E2eeRoomEventHandling {},
            refreshRoomMembers = refreshRoomMembers,
        )

    private fun event(raw: String): WebSocketServerEvent {
        val payload = json.parseToJsonElement(raw) as JsonObject
        return WebSocketServerEvent(type = payload["type"]!!.jsonPrimitive.content, payload = payload)
    }
}

private class RecordingIncomingResolver(private val passThrough: Boolean = false) : IncomingChatMessageResolver {
    val messages = mutableListOf<BackendChatMessage>()
    val sources = mutableListOf<E2eeMessageSource>()

    override suspend fun resolve(
        message: BackendChatMessage,
        source: E2eeMessageSource,
        cachedMessage: ChatMessage?,
    ): ChatMessage {
        messages += message
        sources += source
        return if (passThrough) message.toDomain() else message.toDomain().copy(text = "decrypted websocket")
    }
}

private class FakeChatCache(
    private val shouldFail: Boolean = false,
) : RealtimeChatCache {
    val messages = mutableListOf<ChatMessage>()
    val currentUserIds = mutableListOf<String?>()
    val markReadRooms = mutableListOf<String>()
    val deletedMessages = mutableListOf<String>()
    val adminRecalledMessages = mutableListOf<String>()
    val editedMessages = mutableListOf<String>()
    val pinUpdates = mutableListOf<String>()
    val reactionUpdates = mutableListOf<String>()
    val removedRooms = mutableListOf<String>()
    var refreshCount = 0
    var folderRefreshCount = 0
    val markedUnreadUpdates = mutableListOf<String>()
    var markAllReadCount = 0

    override suspend fun refreshChatFolders() {
        folderRefreshCount++
    }

    override suspend fun setMarkedUnread(roomId: String, marked: Boolean) {
        markedUnreadUpdates += "$roomId:$marked"
    }

    override suspend fun markAllRead() {
        markAllReadCount++
    }

    override suspend fun applyIncomingMessage(message: ChatMessage, currentUserId: String?) {
        messages += message
        currentUserIds += currentUserId
    }

    override suspend fun markRead(roomId: String) {
        markReadRooms += roomId
    }

    val othersReads = mutableListOf<String>()
    val unreadUpdates = mutableListOf<String>()

    override suspend fun applyOthersRead(roomId: String, messageId: String?, readUntilAt: java.time.Instant?, currentUserId: String) {
        othersReads += "$roomId:$messageId:$readUntilAt:$currentUserId"
    }

    override suspend fun updateUnreadCount(roomId: String, unreadCount: Int) {
        unreadUpdates += "$roomId:$unreadCount"
    }

    val partialReads = mutableListOf<String>()
    val mentionRecomputes = mutableListOf<String>()
    val unreadMentionRooms = mutableSetOf<String>()
    val rejectOwnReadRooms = mutableSetOf<String>()

    override suspend fun recomputeMentionsAfterRead(roomId: String, readUntilAt: java.time.Instant, currentUserId: String?) {
        mentionRecomputes += "$roomId:$readUntilAt:$currentUserId"
    }

    override suspend fun hasUnreadMentions(roomId: String): Boolean = roomId in unreadMentionRooms

    override suspend fun shouldApplyOwnRead(roomId: String, messageId: String?, readUntilAt: java.time.Instant?): Boolean =
        roomId !in rejectOwnReadRooms

    override suspend fun applyOwnPartialRead(roomId: String, unreadCount: Int) {
        partialReads += "$roomId:$unreadCount"
    }

    override suspend fun markMessageDeleted(roomId: String, messageId: String) {
        deletedMessages += "$roomId:$messageId"
    }

    override suspend fun markMessageRecalledByAdmin(roomId: String, messageId: String) {
        adminRecalledMessages += "$roomId:$messageId"
    }

    override suspend fun updateMessageEdit(roomId: String, messageId: String, text: String, editedAt: java.time.Instant?) {
        editedMessages += "$roomId:$messageId:$text:${editedAt?.toString() ?: ""}"
    }

    override suspend fun updateMessagePin(roomId: String, messageId: String, pinned: Boolean, pinnedAt: java.time.Instant?, pinnedBy: String?) {
        pinUpdates += "$roomId:$messageId:$pinned:$pinnedBy"
    }

    override suspend fun applyReactionUpdate(
        roomId: String,
        messageId: String,
        reactionKey: String,
        userId: String,
        added: Boolean,
        currentUserId: String?,
    ) {
        reactionUpdates += "$roomId:$messageId:$reactionKey:$userId:$added:$currentUserId"
    }

    override suspend fun removeRoom(roomId: String) {
        removedRooms += roomId
    }

    override suspend fun refreshChats() {
        if (shouldFail) error("refresh failed")
        refreshCount += 1
    }

    var resyncRequests = 0

    override suspend fun requestChatsResync() {
        resyncRequests += 1
        refreshChats()
    }
}

private class FakeContactsRepository : ContactsRepository {
    var refreshFriendRequestsCount = 0
    var refreshContactsCount = 0

    override val contacts: Flow<List<Contact>> = flowOf(emptyList())

    override suspend fun refreshContacts() {
        refreshContactsCount += 1
    }

    override suspend fun refreshFriendRequests() {
        refreshFriendRequestsCount += 1
    }

    override suspend fun search(query: String): List<Contact> = emptyList()

    override suspend fun addLocalContact(contact: Contact) = Unit
}
