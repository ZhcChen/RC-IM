package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.chat.ChatAPIEndpoint
import com.redcode.im.androidapp.data.chat.HttpChatRemoteDataSource
import com.redcode.im.androidapp.data.chat.RemoteChatRepository
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.e2ee.E2eeMessageSource
import com.redcode.im.androidapp.e2ee.IncomingChatMessageResolver
import com.redcode.im.androidapp.e2ee.OutgoingTextMessageRouter
import com.redcode.im.androidapp.e2ee.AttachmentMessageRouter
import com.redcode.im.androidapp.e2ee.E2eeAttachmentPart
import com.redcode.im.androidapp.e2ee.E2eePreparedAttachment
import com.redcode.im.androidapp.data.media.FileResourceCache
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import java.io.File
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class RemoteChatRepositoryTest {
    @Test fun thumbnailSignatureUsesDedicatedPurposeAndAuthenticatedRoomContract() = runTest {
        val transport = QueueTransport(HttpResponse(200, """{"success":true,"key":"messages/room-1/thumbnails_20261027/preview.jpg"}"""))
        val source = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))
        source.requestAttachmentSignature("room-1", "image", "preview.jpg", "image/jpeg", 128L, "token", purpose = "thumbnail")
        val request = transport.requests.single()
        assertTrue(request.url.endsWith("/rooms/room-1/messages/attachments/signature"))
        assertEquals("Bearer token", request.headers["Authorization"])
        assertTrue(request.body.orEmpty().contains("\"purpose\":\"thumbnail\""))
        assertTrue(request.body.orEmpty().contains("\"part_type\":\"image\""))
        assertTrue(request.body.orEmpty().contains("\"file_size\":128"))
    }

    @Test fun encryptedModeCannotDownloadPlaintextThumbnail() = runTest {
        val transport = QueueTransport()
        val root = temporaryFolder.newFolder("encrypted-thumbnail-cache")
        val repo = RemoteChatRepository(
            remoteDataSource = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)),
            session = MutableStateFlow(session()), attachmentFileCache = FileResourceCache(root),
            attachmentRouter = RecordingAttachmentRouter("ciphertext".encodeToByteArray()), plaintextThumbnailMode = { true },
        )
        assertTrue(runCatching {
            repo.downloadAndCacheAttachment("room-1", MessageAttachment("messages/room-1/thumbnails_20261027/preview.jpg"))
        }.isFailure)
        assertTrue(transport.requests.isEmpty())
    }

    @Test fun reconnectMergePreservesExistingHistoryAndRequestsBoundedRecentWindow() = runTest {
        val old = """{"id":"old","room_id":"room-1","sender_id":"peer","content":"history","created_at":"2026-07-04T00:00:00Z"}"""
        val recent = """{"id":"recent","room_id":"room-1","sender_id":"peer","content":"recovered","created_at":"2026-07-05T00:00:00Z"}"""
        val transport = QueueTransport(HttpResponse(200, "[$old]"), HttpResponse(200, "[$recent]"), HttpResponse(200, "[$recent]"))
        val repo = repository(transport)
        repo.refreshMessages("room-1")
        repo.recoverRecentMessages("room-1")
        repo.recoverRecentMessages("room-1")
        assertEquals(listOf("old", "recent"), repo.messages("room-1").first().map { it.id })
        assertTrue(transport.requests.last().url.contains("limit=100"))
    }

    @Test
    fun markReadSkipsUnconfirmedMessagesAndDoesNotRequestWithoutServerCursor() = runTest {
        val serverId = "00000000-0000-4000-8000-000000000001"
        val statuses = listOf(MessageStatus.Pending, MessageStatus.Interrupted, MessageStatus.Failed, MessageStatus.Sent)
        val unconfirmedJson = statuses.indices.joinToString(",") { index ->
            """{"id":"local-$index","room_id":"room-1","sender_id":"user-me","content":"draft","created_at":"2026-07-05T00:00:0${index + 1}Z"}"""
        }
        val serverJson = """{"id":"$serverId","room_id":"room-1","sender_id":"peer","content":"received","created_at":"2026-07-05T00:00:00Z"}"""
        val pendingJson = """{"id":"server-pending","room_id":"room-1","sender_id":"user-me","content":"draft","status":"sending","created_at":"2026-07-05T00:00:05Z"}"""
        val transport = QueueTransport(
            HttpResponse(200, "[$serverJson,$unconfirmedJson,$pendingJson]"),
            HttpResponse(200, """{"success":true}"""),
            HttpResponse(200, "[$unconfirmedJson,$pendingJson]"),
        )
        val resolver = object : IncomingChatMessageResolver {
            override suspend fun resolve(message: BackendChatMessage, source: E2eeMessageSource, cachedMessage: ChatMessage?): ChatMessage =
                message.toDomain().let { resolved ->
                    if (resolved.id.startsWith("local-")) resolved.copy(status = statuses[resolved.id.removePrefix("local-").toInt()]) else resolved
                }
        }
        val repository = repository(transport, incomingResolver = resolver)
        repository.refreshMessages("room-1")
        repository.markRead("room-1")
        assertEquals("""{"message_id":"$serverId"}""", transport.requests.last().body)
        repository.refreshMessages("room-1")
        val callsBefore = transport.requests.size
        repository.markRead("room-1")
        assertEquals(callsBefore, transport.requests.size)
    }

    @get:Rule
    val temporaryFolder = TemporaryFolder()

    @Test
    fun chatEndpoint_buildsMessageQueryWithBoundsAndEncoding() {
        val endpoint = ChatAPIEndpoint.messages(roomId = "room-1", limit = 500, beforeId = "m 1")

        assertEquals(
            "http://10.0.2.2:8010/rooms/room-1/messages?limit=200&before_id=m+1",
            endpoint.url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/rooms/room-1/unread_count",
            ChatAPIEndpoint.unreadCount("room-1").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/unread_counts",
            ChatAPIEndpoint.unreadCounts.url(RedCodeEnvironment.localEmulator()),
        )
    }

    @Test
    fun chatEndpoint_buildsMessageActionPaths() {
        assertEquals(
            "http://10.0.2.2:8010/rooms/room-1/pin",
            ChatAPIEndpoint.pinRoom("room-1", pinned = true).url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(HTTPMethod.POST, ChatAPIEndpoint.pinRoom("room-1", pinned = true).method)
        assertEquals(HTTPMethod.DELETE, ChatAPIEndpoint.pinRoom("room-1", pinned = false).method)
        assertEquals(
            "http://10.0.2.2:8010/rooms/room-1/notification-settings",
            ChatAPIEndpoint.updateNotificationSettings("room-1").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/rooms/room-1/messages/m-1",
            ChatAPIEndpoint.deleteMessage("room-1", "m-1").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/rooms/room-1/messages/m-1",
            ChatAPIEndpoint.editMessage("room-1", "m-1").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(HTTPMethod.PATCH, ChatAPIEndpoint.editMessage("room-1", "m-1").method)
        assertEquals(
            "http://10.0.2.2:8010/rooms/room-1/messages/m-1/reactions?reaction_key=%F0%9F%91%8D",
            ChatAPIEndpoint.removeReaction("room-1", "m-1", "👍").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/rooms/room-1/messages/attachments/download?key=messages%2Froom-1%2Fimages_20260705%2Fa.png&expires_in_seconds=600",
            ChatAPIEndpoint.attachmentDownload("room-1", "messages/room-1/images_20260705/a.png").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/chats/room-1",
            ChatAPIEndpoint.archiveChat("room-1").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(HTTPMethod.DELETE, ChatAPIEndpoint.archiveChat("room-1").method)
        assertEquals(
            "http://10.0.2.2:8010/chats/room-1/restore",
            ChatAPIEndpoint.restoreChat("room-1").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(HTTPMethod.POST, ChatAPIEndpoint.restoreChat("room-1").method)
        assertEquals(
            "http://10.0.2.2:8010/rooms/room-1/messages",
            ChatAPIEndpoint.clearMessages("room-1").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(HTTPMethod.DELETE, ChatAPIEndpoint.clearMessages("room-1").method)
        assertEquals(
            "http://10.0.2.2:8010/rooms/room-1/messages/forward",
            ChatAPIEndpoint.forwardMessage("room-1").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/rooms/room-1/messages/m-1/reads?meta=1",
            ChatAPIEndpoint.messageReads("room-1", "m-1").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(HTTPMethod.POST, ChatAPIEndpoint.favoriteMessage("room-1", "m-1", favorite = true).method)
        assertEquals(HTTPMethod.DELETE, ChatAPIEndpoint.favoriteMessage("room-1", "m-1", favorite = false).method)
        assertEquals(
            "http://10.0.2.2:8010/messages/favorites?limit=50&offset=0",
            ChatAPIEndpoint.favorites().url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/messages/search?query=hello&limit=50&offset=0",
            ChatAPIEndpoint.searchMessagesGlobal("hello").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/messages/search/suggestions?prefix=he&limit=10",
            ChatAPIEndpoint.searchSuggestions("he").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/messages/search/trending",
            ChatAPIEndpoint.trendingKeywords.url(RedCodeEnvironment.localEmulator()),
        )
    }

    @Test
    fun refreshChats_loadsRemoteSummariesWithBearerToken() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        [
                          {
                            "room_id":"room-1",
                            "name":"群聊",
                            "room_type":"group",
                            "unread_count":2,
                            "is_pinned":true,
                            "is_muted":false,
                            "last_message":{
                              "id":"m-1",
                              "content":"hello",
                              "created_at":"2026-07-05T00:00:00Z"
                            }
                          }
                        ]
                        """.trimIndent(),
                    ),
                )
            val repository = repository(transport)

            repository.refreshChats()

            val summary = repository.chats.first().single()
            assertEquals("room-1", summary.roomId)
            assertEquals("群聊", summary.title)
            assertEquals(ChatRoomType.Group, summary.roomType)
            assertEquals("hello", summary.lastMessagePreview)
            assertEquals(2, summary.unreadCount)
            assertEquals("Bearer access-token", transport.requests.single().headers["Authorization"])
        }

    @Test
    fun refreshUnreadCounts_overridesSummariesFromDedicatedEndpoint() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        [
                          {"room_id":"room-1","name":"私聊","room_type":"private","unread_count":1},
                          {"room_id":"room-2","name":"群聊","room_type":"group","unread_count":0}
                        ]
                        """.trimIndent(),
                    ),
                    HttpResponse(
                        200,
                        """
                        [
                          {"room_id":"room-1","unread_count":4},
                          {"room_id":"room-2","unread_count":7}
                        ]
                        """.trimIndent(),
                    ),
                )
            val repository = repository(transport)

            repository.refreshChats()
            repository.refreshUnreadCounts()

            val unreadByRoom = repository.chats.first().associate { it.roomId to it.unreadCount }
            assertEquals(4, unreadByRoom["room-1"])
            assertEquals(7, unreadByRoom["room-2"])
            assertEquals("http://10.0.2.2:8010/unread_counts", transport.requests[1].url)
            assertEquals("Bearer access-token", transport.requests[1].headers["Authorization"])
        }

    @Test
    fun refreshUnreadCount_updatesSingleRoomFromDedicatedEndpoint() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(200, """[{"room_id":"room-1","name":"私聊","room_type":"private","unread_count":1}]"""),
                    HttpResponse(200, """{"room_id":"room-1","unread_count":0}"""),
                )
            val repository = repository(transport)

            repository.refreshChats()
            repository.refreshUnreadCount("room-1")

            assertEquals(0, repository.chats.first().single().unreadCount)
            assertEquals("http://10.0.2.2:8010/rooms/room-1/unread_count", transport.requests[1].url)
            assertEquals("Bearer access-token", transport.requests[1].headers["Authorization"])
        }

    @Test
    fun refreshMessagesAndSendText_updateRemoteMessageState() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        [
                          {
                            "id":"m-1",
                            "room_id":"room-1",
                            "sender_id":"user-a",
                            "sender_username":"alice",
                            "content":"old",
                            "status":"sent",
                            "created_at":"2026-07-05T00:00:00Z"
                          }
                        ]
                        """.trimIndent(),
                    ),
                    HttpResponse(
                        200,
                        """
                        {
                          "message":{
                            "id":"m-2",
                            "room_id":"room-1",
                            "sender_id":"user-me",
                            "sender_nickname":"Me",
                            "content":"new",
                            "status":"sent",
                            "created_at":"2026-07-05T00:00:01Z"
                          }
                        }
                        """.trimIndent(),
                    ),
                    HttpResponse(200, "[]"),
                )
            val repository = repository(transport)

            repository.refreshMessages("room-1", limit = 20)
            val sent = repository.sendText("room-1", "ignored", "ignored", "  new  ")

            assertEquals("new", sent.text)
            assertEquals(listOf("old", "new"), repository.messages("room-1").first().map { it.text })
            assertEquals(
                "http://10.0.2.2:8010/rooms/room-1/messages?limit=20",
                transport.requests[0].url,
            )
            assertEquals(HTTPMethod.POST, transport.requests[1].method)
            assertTrue(transport.requests[1].body.orEmpty().matches(Regex("""\{"content":"new","idempotency_key":"[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}"\}""")))
        }

    @Test
    fun sendTextRetriesGatewayFailureOverHttpWithSameIdempotencyKey() =
        runTest {
            val ok = """{"message":{"id":"m-9","room_id":"room-1","sender_id":"user-me","sender_username":"me","content":"hola","status":"sent","created_at":"2026-07-05T00:00:01Z"}}"""
            val transport = QueueTransport(HttpResponse(502, "bad gateway"), HttpResponse(504, "timeout"), HttpResponse(200, ok), HttpResponse(200, "[]"))
            val repository = repository(transport)

            val sent = repository.sendText("room-1", "user-me", "Me", "hola")

            assertEquals("m-9", sent.id)
            val sends = transport.requests.filter { it.method == HTTPMethod.POST && it.url.endsWith("/rooms/room-1/messages") }
            assertEquals(3, sends.size)
            assertEquals(1, sends.map { it.body }.toSet().size)
            assertTrue(sends.first().body.orEmpty().contains("\"idempotency_key\":"))
            assertEquals(listOf("m-9"), repository.messages("room-1").first().map { it.id })
        }

    @Test
    fun sendTextDoesNotRetryForbiddenOverHttp() =
        runTest {
            val transport = QueueTransport(HttpResponse(403, """{"code":40300,"message":"forbidden"}"""))
            val repository = repository(transport)

            assertTrue(runCatching { repository.sendText("room-1", "user-me", "Me", "hola") }.isFailure)

            assertEquals(1, transport.requests.size)
            assertEquals(MessageStatus.Failed, repository.messages("room-1").first().single().status)
        }

    @Test
    fun refreshMessagesUsesSharedHistoryResolverBeforePublishingState() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        [{
                          "id":"m-secret",
                          "room_id":"room-1",
                          "sender_id":"user-a",
                          "content":"",
                          "encrypted_content":"CQ==",
                          "encryption_metadata":{
                            "protocol":"mls",
                            "version":1,
                            "epoch":1,
                            "sender_device_id":"device-a",
                            "content_type":"application",
                            "control_message_id":"commit-1"
                          },
                          "created_at":"2026-08-05T00:00:00Z"
                        }]
                        """.trimIndent(),
                    ),
                )
            val resolver = RecordingIncomingResolver("decrypted history")
            val repository = repository(transport, incomingResolver = resolver)

            repository.refreshMessages("room-1")

            assertEquals("decrypted history", repository.messages("room-1").first().single().text)
            assertEquals(listOf(E2eeMessageSource.History), resolver.sources)
            assertEquals("CQ==", resolver.messages.single().encryptedContent)
        }

    @Test
    fun sendText_withQuotedMessagePassesQuotedMessageId() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        [
                          {
                            "id":"m-1",
                            "room_id":"room-1",
                            "sender_id":"user-a",
                            "sender_username":"alice",
                            "content":"old",
                            "created_at":"2026-07-05T00:00:00Z"
                          }
                        ]
                        """.trimIndent(),
                    ),
                    HttpResponse(
                        200,
                        """
                        {
                          "message":{
                            "id":"m-2",
                            "room_id":"room-1",
                            "sender_id":"user-me",
                            "content":"reply",
                            "created_at":"2026-07-05T00:00:01Z",
                            "quoted_message":{
                              "id":"m-1",
                              "room_id":"room-1",
                              "sender_id":"user-a",
                              "sender_username":"alice",
                              "content":"old",
                              "created_at":"2026-07-05T00:00:00Z"
                            }
                          }
                        }
                        """.trimIndent(),
                    ),
                    HttpResponse(200, "[]"),
                )
            val repository = repository(transport)

            repository.refreshMessages("room-1")
            val sent = repository.sendText("room-1", "user-me", "Me", " reply ", quotedMessageId = "m-1")

            assertEquals("m-1", sent.quotedMessage?.id)
            assertTrue(transport.requests[1].body.orEmpty().matches(Regex("""\{"content":"reply","quoted_message_id":"m-1","idempotency_key":"[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}"\}""")))
        }

    @Test
    fun editMessage_patchesTextAndMapsEditedMetadata() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        {
                          "id":"m-1",
                          "room_id":"room-1",
                          "sender_id":"user-me",
                          "sender_username":"me",
                          "content":"新内容",
                          "created_at":"2026-07-05T00:00:00Z",
                          "is_edited":true,
                          "edited_at":"2026-07-05T00:01:00Z"
                        }
                        """.trimIndent(),
                    ),
                    HttpResponse(200, "[]"),
                )
            val repository = repository(transport)

            val updated = repository.editMessage("room-1", "m-1", " 新内容 ")

            val request = transport.requests[0]
            assertEquals("http://10.0.2.2:8010/rooms/room-1/messages/m-1", request.url)
            assertEquals(HTTPMethod.PATCH, request.method)
            assertEquals("Bearer access-token", request.headers["Authorization"])
            assertEquals("""{"content":"新内容"}""", request.body)
            assertEquals("m-1", updated.id)
            assertEquals("新内容", updated.text)
            assertEquals(true, updated.isEdited)
            assertEquals(java.time.Instant.parse("2026-07-05T00:01:00Z"), updated.editedAt)
        }

    @Test
    fun e2eeSendUsesCoordinatorIdAndNeverCallsPlaintextMessageApi() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """[{"room_id":"room-1","room_type":"direct","friend_user_id":"user-b"}]""",
                    ),
                    HttpResponse(200, "[]"),
                )
            val outgoing = RecordingOutgoingRouter(messageId = "m-encrypted")
            val incoming = RecordingIncomingResolver("unused")
            val repository = repository(transport, incomingResolver = incoming, outgoingRouter = outgoing)
            repository.refreshChats()

            val sent = repository.sendText("room-1", "user-me", "Me", " secret ")

            assertEquals("m-encrypted", sent.id)
            assertEquals(MessageStatus.Sent, sent.status)
            assertEquals(listOf("room-1:user-b:secret:false"), outgoing.calls)
            assertEquals(listOf("m-encrypted"), incoming.remembered.map { it.id })
            assertEquals(2, transport.requests.size)
            assertTrue(transport.requests.none { it.url.endsWith("/rooms/room-1/messages") && it.method == HTTPMethod.POST })
        }

    @Test
    fun e2eeSendFailureKeepsFailedMessageAndRetryUsesPersistedPending() =
        runTest {
            val transport = QueueTransport(HttpResponse(200, "[]"))
            val outgoing = RecordingOutgoingRouter(messageId = "m-retried", failFirst = true)
            val repository = repository(transport, outgoingRouter = outgoing)

            val failure = runCatching { repository.sendText("room-1", "user-me", "Me", "secret") }.exceptionOrNull()
            val failed = repository.messages("room-1").first().single()
            val resent = repository.resendMessage(failed.id)

            assertEquals("encrypted send failed", failure?.message)
            assertEquals(MessageStatus.Failed, failed.status)
            assertEquals("m-retried", resent?.id)
            assertEquals(listOf("room-1:null:secret:false", "room-1:null:secret:true"), outgoing.calls)
            assertTrue(transport.requests.none { it.method == HTTPMethod.POST })
        }

    @Test
    fun sendAttachmentReference_postsRichMessageParts() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        {
                          "message":{
                            "id":"m-img",
                            "room_id":"room-1",
                            "sender_id":"user-me",
                            "sender_nickname":"Me",
                            "content":"caption [图片]",
                            "status":"sent",
                            "created_at":"2026-07-05T00:00:02Z",
                            "parts":[
                              {"position":0,"part_type":"text","text":"caption"},
                              {"position":1,"part_type":"image","attachment":{"key":"messages/room-1/images_20260705/a.png","name":"a.png","mime":"image/png","size":128,"width":10,"height":20}}
                            ]
                          }
                        }
                        """.trimIndent(),
                    ),
                    HttpResponse(200, "[]"),
                )
            val repository = repository(transport)

            val sent =
                repository.sendAttachmentReference(
                    roomId = "room-1",
                    senderId = "user-me",
                    senderName = "Me",
                    text = " caption ",
                    parts =
                        listOf(
                            MessagePart(
                                position = 0,
                                type = MessagePartType.Image,
                                attachment =
                                    MessageAttachment(
                                        key = "messages/room-1/images_20260705/a.png",
                                        name = "a.png",
                                        mime = "image/png",
                                        size = 128,
                                        width = 10,
                                        height = 20,
                                    ),
                            ),
                        ),
                )

            assertEquals("m-img", sent.id)
            assertEquals(MessagePartType.Image, sent.parts[1].type)
            assertEquals(
                """{"content":"caption","parts":[{"type":"image","key":"messages/room-1/images_20260705/a.png","name":"a.png","mime":"image/png","size":128,"width":10,"height":20}]}""",
                transport.requests[0].body?.withoutIdempotencyKey(),
            )
        }

    @Test
    fun sendAttachmentReference_withoutCaptionDoesNotSendPreviewAsContent() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        {
                          "message":{
                            "id":"m-file",
                            "room_id":"room-1",
                            "sender_id":"user-me",
                            "sender_nickname":"Me",
                            "content":"[文件]",
                            "status":"sent",
                            "created_at":"2026-07-05T00:00:02Z",
                            "parts":[
                              {"position":0,"part_type":"file","attachment":{"key":"messages/room-1/files_20260705/a.pdf","name":"a.pdf","mime":"application/pdf","size":128}}
                            ]
                          }
                        }
                        """.trimIndent(),
                    ),
                    HttpResponse(200, "[]"),
                )
            val repository = repository(transport)

            repository.sendAttachmentReference(
                roomId = "room-1",
                senderId = "user-me",
                senderName = "Me",
                text = null,
                parts =
                    listOf(
                        MessagePart(
                            position = 0,
                            type = MessagePartType.File,
                            attachment =
                                MessageAttachment(
                                    key = "messages/room-1/files_20260705/a.pdf",
                                    name = "a.pdf",
                                    mime = "application/pdf",
                                    size = 128,
                                ),
                        ),
                    ),
            )

            assertEquals(
                """{"parts":[{"type":"file","key":"messages/room-1/files_20260705/a.pdf","name":"a.pdf","mime":"application/pdf","size":128}]}""",
                transport.requests[0].body?.withoutIdempotencyKey(),
            )
        }

    @Test
    fun voiceSignatureFailureRetainsFileAndRetryUploadsOriginalBytesBeforeSending() = runTest {
        val bytes = "recorded voice bytes".encodeToByteArray()
        val voiceFile = temporaryFolder.newFile("voice.m4a").also { it.writeBytes(bytes) }
        val key = "messages/room-1/audio/voice.m4a"
        val transport = QueueTransport(
            HttpResponse(503, """{"message":"offline"}"""),
            HttpResponse(200, """{"success":true,"key":"$key","signature":{"url":"http://127.0.0.1:19080/$key","method":"PUT","headers":{}}}"""),
            HttpResponse(200, "uploaded"),
            HttpResponse(200, """{"success":true}"""),
            HttpResponse(200, """{"message":{"id":"voice-sent","room_id":"room-1","sender_id":"user-me","content":"[语音]","created_at":"2026-07-05T00:00:02Z","parts":[{"position":0,"part_type":"audio","attachment":{"key":"$key","name":"voice.m4a","mime":"audio/mp4","duration_ms":2113}}]}}"""),
            HttpResponse(200, "[]"),
        )
        val repository = repository(transport)
        val error = runCatching {
            repository.uploadAndSendAttachment(
                roomId = "room-1", senderId = "user-me", senderName = "Me",
                file = AttachmentUploadPayload(
                    bytes = bytes, fileName = voiceFile.name, mime = "audio/mp4",
                    durationMs = 2113, localPath = voiceFile.absolutePath,
                ),
                type = MessagePartType.Audio, text = "voice caption",
            )
        }.exceptionOrNull()

        assertTrue(error != null)
        val failed = repository.messages("room-1").first().single()
        assertEquals(MessageStatus.Failed, failed.status)
        assertEquals("voice caption", failed.text)
        assertEquals(listOf(0), failed.parts.map { it.position })
        assertEquals(voiceFile.absolutePath, failed.parts.single().attachment?.localPath)
        assertEquals(bytes.toList(), voiceFile.readBytes().toList())
        assertEquals(1, transport.requests.size)

        val resent = repository.resendMessage(failed.id)

        assertEquals("voice-sent", resent?.id)
        assertTrue(transport.requests[1].url.endsWith("/attachments/signature"))
        assertEquals(HTTPMethod.PUT, transport.requests[2].method)
        assertEquals(bytes.toList(), transport.requests[2].bodyBytes?.toList())
        assertTrue(transport.requests[3].url.endsWith("/attachments/commit"))
        assertTrue(transport.requests[4].body.orEmpty().contains("\"key\":\"$key\""))
        assertTrue(transport.requests[4].body.orEmpty().contains("\"duration_ms\":2113"))
        assertTrue(transport.requests[4].body.orEmpty().contains("\"content\":\"voice caption\""))
        assertEquals(listOf("voice-sent"), repository.messages("room-1").first().map { it.id })
        assertTrue(voiceFile.isFile)
        assertEquals(bytes.toList(), voiceFile.readBytes().toList())
    }

    @Test
    fun uploadAndSendAttachment_signsUploadsCommitsAndSendsRichMessage() =
        runTest {
            val bytes = "image-bytes".encodeToByteArray()
            val key = "messages/room-1/images_20260705/a.png"
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        {
                          "success":true,
                          "message":"ok",
                          "key":"$key",
                          "signature":{
                            "url":"http://127.0.0.1:19080/mock-bucket/$key",
                            "method":"PUT",
                            "headers":{"X-Mock":"1"}
                          }
                        }
                        """.trimIndent(),
                    ),
                    HttpResponse(200, "uploaded"),
                    HttpResponse(200, """{"success":true,"message":"committed"}"""),
                    HttpResponse(
                        200,
                        """
                        {
                          "message":{
                            "id":"m-img",
                            "room_id":"room-1",
                            "sender_id":"user-me",
                            "sender_nickname":"Me",
                            "content":"caption [图片]",
                            "status":"sent",
                            "created_at":"2026-07-05T00:00:02Z",
                            "parts":[
                              {"position":0,"part_type":"image","attachment":{"key":"$key","name":"a.png","mime":"image/png","size":11}}
                            ]
                          }
                        }
                        """.trimIndent(),
                    ),
                    HttpResponse(200, "[]"),
                )
            val repository = repository(transport)

            val sent =
                repository.uploadAndSendAttachment(
                    roomId = "room-1",
                    senderId = "user-me",
                    senderName = "Me",
                    file =
                        AttachmentUploadPayload(
                            bytes = bytes,
                            fileName = "a.png",
                            mime = "image/png",
                            // 某些 provider 的 metadata size 会与真实读取字节不一致。
                            size = 999L,
                        ),
                    type = MessagePartType.Image,
                    text = " caption ",
                )

            assertEquals("m-img", sent.id)
            assertEquals("""{"part_type":"image","filename":"a.png","content_type":"image/png","file_size":11}""", transport.requests[0].body)
            assertEquals(HTTPMethod.PUT, transport.requests[1].method)
            assertEquals("http://127.0.0.1:19080/mock-bucket/$key", transport.requests[1].url)
            assertEquals("1", transport.requests[1].headers["X-Mock"])
            assertEquals("image/png", transport.requests[1].headers["Content-Type"])
            assertEquals(bytes.toList(), transport.requests[1].bodyBytes?.toList())
            assertEquals("""{"key":"$key","file_size":11}""", transport.requests[2].body)
            assertEquals(
                """{"content":"caption","parts":[{"type":"image","key":"$key","name":"a.png","mime":"image/png","size":11}]}""",
                transport.requests[3].body?.withoutIdempotencyKey(),
            )
        }

    @Test
    fun uploadAndSendAttachment_resendKeepsCaptionAndAttachmentPosition() = runTest {
        val key = "messages/room-1/images_20261027/a.png"
        val transport =
            QueueTransport(
                HttpResponse(
                    200,
                    """{"success":true,"key":"$key","signature":{"url":"http://127.0.0.1:19080/$key","method":"PUT","headers":{}}}""",
                ),
                HttpResponse(200, "uploaded"),
                HttpResponse(200, """{"success":true}"""),
                // 500 不在自动重试范围内（502/503/504 会在单次发送内自动重试），这里验证手动重发。
                HttpResponse(500, """{"message":"send failed"}"""),
                HttpResponse(
                    200,
                    """{"message":{"id":"m-caption-retry","room_id":"room-1","sender_id":"user-me","content":"caption [图片]","created_at":"2026-07-05T00:00:02Z","parts":[{"position":0,"part_type":"image","attachment":{"key":"$key","name":"a.png","mime":"image/png","size":11}}]}}""",
                ),
                HttpResponse(200, "[]"),
            )
        val repository = repository(transport)

        val error = runCatching {
            repository.uploadAndSendAttachment(
                roomId = "room-1",
                senderId = "user-me",
                senderName = "Me",
                file = AttachmentUploadPayload("image-bytes".encodeToByteArray(), "a.png", "image/png"),
                type = MessagePartType.Image,
                text = "caption",
            )
        }.exceptionOrNull()
        val failed = repository.messages("room-1").first().single()
        val resent = repository.resendMessage(failed.id)

        assertEquals("send failed", error?.message)
        assertEquals("caption", failed.text)
        assertEquals(listOf(0), failed.parts.map { it.position })
        assertTrue(transport.requests[3].body.orEmpty().contains("\"content\":\"caption\""))
        assertTrue(transport.requests[4].body.orEmpty().contains("\"content\":\"caption\""))
        // 016 P4：手动重发复用首次发送的幂等键。
        assertEquals(transport.requests[3].body.idempotencyKey(), transport.requests[4].body.idempotencyKey())
        assertTrue(transport.requests[3].body.idempotencyKey() != null)
        assertEquals("m-caption-retry", resent?.id)
        assertEquals(listOf(0), resent?.parts?.map { it.position })
    }

    @Test
    fun uploadAndSendAttachment_publishesPendingBeforeNetworkAndReportsProgress() =
        runTest {
            val bytes = "image-bytes".encodeToByteArray()
            val key = "messages/room-1/images_20260705/a.png"
            var pendingSeen = false
            var pendingText: String? = null
            var pendingPartPositions: List<Int> = emptyList()
            var pendingAccepted = false
            var acceptedBeforeSignature = false
            var repo: RemoteChatRepository? = null
            val transport =
                PendingObservingQueueTransport(
                    ArrayDeque(
                        listOf(
                            HttpResponse(
                                200,
                                """
                                {
                                  "success":true,
                                  "message":"ok",
                                  "key":"$key",
                                  "signature":{
                                    "url":"http://127.0.0.1:19080/mock-bucket/$key",
                                    "method":"PUT",
                                    "headers":{}
                                  }
                                }
                                """.trimIndent(),
                            ),
                            HttpResponse(200, "uploaded"),
                            HttpResponse(200, """{"success":true,"message":"committed"}"""),
                            HttpResponse(
                                200,
                                """
                                {
                                  "message":{
                                    "id":"m-img",
                                    "room_id":"room-1",
                                    "sender_id":"user-me",
                                    "sender_nickname":"Me",
                                    "content":"[图片]",
                                    "status":"sent",
                                    "created_at":"2026-07-05T00:00:02Z",
                                    "parts":[
                                      {"position":0,"part_type":"image","attachment":{"key":"$key","name":"a.png","mime":"image/png","size":11}}
                                    ]
                                  }
                                }
                                """.trimIndent(),
                            ),
                            HttpResponse(200, "[]"),
                        ),
                    ),
                ) { request ->
                    if (request.url.endsWith("/attachments/signature")) {
                        val pending = repo?.messages("room-1")?.first()?.firstOrNull { it.status == MessageStatus.Pending }
                        pendingSeen = pending != null
                        acceptedBeforeSignature = pendingAccepted
                        pendingText = pending?.text
                        pendingPartPositions = pending?.parts?.map { it.position }.orEmpty()
                    }
                }
            repo = repository(transport)
            transport.repository = repo
            val progress = mutableListOf<Float>()

            repo!!.uploadAndSendAttachment(
                roomId = "room-1",
                senderId = "user-me",
                senderName = "Me",
                file =
                    AttachmentUploadPayload(
                        bytes = bytes,
                        fileName = "a.png",
                        mime = "image/png",
                        size = bytes.size.toLong(),
                    ),
                type = MessagePartType.Image,
                text = "caption",
                onProgress = { _, value -> progress += value },
                onPendingAccepted = { pendingAccepted = true },
            )

            assertTrue("本地 Pending 必须在请求签名前可见", pendingSeen)
            assertTrue("Pending 接管回调必须早于网络请求", acceptedBeforeSignature)
            assertEquals("caption", pendingText)
            assertEquals(listOf(0), pendingPartPositions)
            assertTrue(progress.any { it >= 1f })
            assertTrue(progress.any { it > 0f && it < 1f })
        }

    @Test
    fun uploadAndSendAttachment_cachesUploadedFileAndKeepsLocalPathOnSentMessage() =
        runTest {
            val bytes = "image-bytes".encodeToByteArray()
            val key = "messages/room-1/images_20260705/a.png"
            val cache = FileResourceCache(temporaryFolder.newFolder("attachment-cache"))
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        {
                          "success":true,
                          "message":"ok",
                          "key":"$key",
                          "signature":{
                            "url":"http://127.0.0.1:19080/mock-bucket/$key",
                            "method":"PUT",
                            "headers":{}
                          }
                        }
                        """.trimIndent(),
                    ),
                    HttpResponse(200, "uploaded"),
                    HttpResponse(200, """{"success":true,"message":"committed"}"""),
                    HttpResponse(
                        200,
                        """
                        {
                          "message":{
                            "id":"m-img",
                            "room_id":"room-1",
                            "sender_id":"user-me",
                            "sender_nickname":"Me",
                            "content":"[图片]",
                            "status":"sent",
                            "created_at":"2026-07-05T00:00:02Z",
                            "parts":[
                              {"position":0,"part_type":"image","attachment":{"key":"$key","name":"a.png","mime":"image/png","size":11}}
                            ]
                          }
                        }
                        """.trimIndent(),
                    ),
                    HttpResponse(200, "[]"),
                )
            val repository = repository(transport = transport, attachmentFileCache = cache)

            val sent =
                repository.uploadAndSendAttachment(
                    roomId = "room-1",
                    senderId = "user-me",
                    senderName = "Me",
                    file =
                        AttachmentUploadPayload(
                            bytes = bytes,
                            fileName = "a.png",
                            mime = "image/png",
                            size = bytes.size.toLong(),
                        ),
                    type = MessagePartType.Image,
                    text = null,
                )

            val localPath = sent.parts.single().attachment?.localPath
            assertTrue(!localPath.isNullOrBlank())
            assertEquals(bytes.toList(), File(localPath!!).readBytes().toList())
            assertEquals(localPath, repository.messages("room-1").first().single().parts.single().attachment?.localPath)
        }

    @Test
    fun e2eeAttachmentUploadsCiphertextAndNeverCallsRichMessageApi() =
        runTest {
            val plaintext = "image-bytes".encodeToByteArray()
            val ciphertext = "encrypted-image-bytes".encodeToByteArray()
            val key = "messages/room-1/images/a.png"
            val attachmentRouter = RecordingAttachmentRouter(ciphertext)
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """{"success":true,"key":"$key","signature":{"url":"http://127.0.0.1:19080/$key","method":"PUT","headers":{}}}""",
                    ),
                    HttpResponse(200, "uploaded"),
                    HttpResponse(200, """{"success":true,"message":"committed"}"""),
                    HttpResponse(200, "[]"),
                )
            val repository = repository(transport, attachmentRouter = attachmentRouter)

            val sent =
                repository.uploadAndSendAttachment(
                    "room-1",
                    "user-me",
                    "Me",
                    AttachmentUploadPayload(plaintext, "a.png", "image/png"),
                    MessagePartType.Image,
                    text = "encrypted caption",
                )

            assertEquals("m-encrypted-attachment", sent.id)
            assertEquals(ciphertext.toList(), transport.requests[1].bodyBytes?.toList())
            assertEquals("""{"key":"$key","file_size":${ciphertext.size}}""", transport.requests[2].body)
            assertEquals(listOf(key), attachmentRouter.preparedKeys)
            assertEquals(listOf(0), attachmentRouter.preparedPositions)
            assertEquals(listOf("room-1:null:1:false"), attachmentRouter.sendCalls)
            assertEquals(listOf("encrypted caption"), attachmentRouter.sentTexts)
            assertTrue(
                transport.requests.none {
                    it.url.endsWith("/rooms/room-1/messages") && it.method == HTTPMethod.POST
                },
            )
        }

    @Test
    fun e2eeAttachmentRetryUsesStoredObjectKey() = runTest {
        val key = "messages/room-1/images/a.png"
        val attachmentRouter = RecordingAttachmentRouter("ciphertext".encodeToByteArray(), failFirstSend = true)
        val transport = QueueTransport(
            HttpResponse(200, """{"success":true,"key":"$key","signature":{"url":"http://127.0.0.1:19080/$key","method":"PUT","headers":{}}}"""),
            HttpResponse(200, "uploaded"),
            HttpResponse(200, """{"success":true}"""),
            HttpResponse(200, "[]"),
        )
        val repository = repository(transport, attachmentRouter = attachmentRouter)

        val failure = runCatching {
            repository.uploadAndSendAttachment("room-1", "user-me", "Me", AttachmentUploadPayload("image".encodeToByteArray(), "a.png", "image/png"), MessagePartType.Image)
        }.exceptionOrNull()
        assertTrue(failure is IllegalStateException)
        val failed = repository.messages("room-1").first().single()
        val resent = repository.resendMessage(failed.id)

        assertEquals("m-encrypted-attachment", resent?.id)
        assertEquals(listOf(listOf(key), listOf(key)), attachmentRouter.sentObjectKeys)
        assertEquals(listOf("room-1:null:1:false", "room-1:null:0:true"), attachmentRouter.sendCalls)
    }

    @Test
    fun uploadedAttachmentKeepsOriginalRetrySourceWhenCacheExists() = runTest {
        val directory = temporaryFolder.newFolder("pending-source")
        val source = File(directory, "pasted.png").apply { writeBytes("image".encodeToByteArray()) }
        val key = "messages/room-1/images/a.png"
        val transport = QueueTransport(
            HttpResponse(200, """{"success":true,"key":"$key","signature":{"url":"http://127.0.0.1:19080/$key","method":"PUT","headers":{}}}"""),
            HttpResponse(200, "uploaded"),
            HttpResponse(200, """{"success":true}"""),
        )
        val repository = repository(
            transport,
            attachmentFileCache = FileResourceCache(File(directory, "cache")),
            attachmentRouter = RecordingAttachmentRouter("ciphertext".encodeToByteArray(), failFirstSend = true),
        )

        assertTrue(runCatching {
            repository.uploadAndSendAttachment("room-1", "user-me", "Me",
                AttachmentUploadPayload(source.readBytes(), source.name, "image/png", localPath = source.path), MessagePartType.Image)
        }.isFailure)
        val attachment = repository.messages("room-1").first().single().parts.single().attachment!!
        assertEquals(source.path, attachment.localPath)
        assertTrue(source.isFile)
    }

    @Test
    fun firstUploadAccountSwitchStopsNextStagesAndDoesNotRestoreClearedState() = runTest {
        val key = "messages/room-1/images/a.png"
        for (stage in 1..4) {
            val state = MutableStateFlow(session())
            lateinit var repository: RemoteChatRepository
            var requestCount = 0
            val transport = PendingObservingQueueTransport(
                ArrayDeque(listOf(
                    HttpResponse(200, """{"success":true,"key":"$key","signature":{"url":"http://127.0.0.1:19080/$key","method":"PUT","headers":{}}}"""),
                    HttpResponse(200, "uploaded"),
                    HttpResponse(200, """{"success":true}"""),
                    HttpResponse(200, """{"message":{"id":"m1","room_id":"room-1","sender_id":"user-me","content":"[图片]","created_at":"2026-07-05T00:00:02Z"}}"""),
                )),
            ) {
                requestCount += 1
                if (requestCount == stage) {
                    state.value = session().copy(user = AuthUser("other", "other", "Other"), tokens = TokenPair("other-token", "other-refresh"))
                    repository.clearLocalState()
                }
            }
            repository = RemoteChatRepository(
                HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)),
                state,
            )

            assertTrue(runCatching {
                repository.uploadAndSendAttachment("room-1", "user-me", "Me", AttachmentUploadPayload("image".encodeToByteArray(), "a.png", "image/png"), MessagePartType.Image)
            }.isFailure)
            assertTrue(repository.messages("room-1").first().isEmpty())
            assertEquals(stage, transport.requests.size)
            assertTrue(transport.requests.none { request -> request.headers.values.any { it.contains("other-token") } })
        }
    }

    @Test
    fun accountSwitchDuringEncryptedSendDoesNotRememberOrRestoreOldMessage() = runTest {
        val key = "messages/room-1/images/a.png"
        val state = MutableStateFlow(session())
        val resolver = RecordingIncomingResolver("unused")
        val router = RecordingAttachmentRouter("ciphertext".encodeToByteArray())
        val transport = QueueTransport(
            HttpResponse(200, """{"success":true,"key":"$key","signature":{"url":"http://127.0.0.1:19080/$key","method":"PUT","headers":{}}}"""),
            HttpResponse(200, "uploaded"),
            HttpResponse(200, """{"success":true}"""),
        )
        val repository = RemoteChatRepository(
            HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)),
            state,
            incomingResolver = resolver,
            attachmentRouter = router,
        )
        router.beforeSend = {
            state.value = session().copy(user = AuthUser("other", "other", "Other"))
            repository.clearLocalState()
        }

        assertTrue(runCatching {
            repository.uploadAndSendAttachment("room-1", "user-me", "Me", AttachmentUploadPayload("image".encodeToByteArray(), "a.png", "image/png"), MessagePartType.Image)
        }.isFailure)
        assertTrue(resolver.remembered.isEmpty())
        assertTrue(repository.messages("room-1").first().isEmpty())
        assertEquals(3, transport.requests.size)
    }

    @Test
    fun encryptedRemoteReferenceCannotFallBackToPlaintext() = runTest {
        val key = "messages/room-1/images/a.png"
        val attachmentRouter = RecordingAttachmentRouter("ciphertext".encodeToByteArray(), failFirstSend = true)
        val transport = QueueTransport(
            HttpResponse(200, """{"success":true,"key":"$key","signature":{"url":"http://127.0.0.1:19080/$key","method":"PUT","headers":{}}}"""),
            HttpResponse(200, "uploaded"),
            HttpResponse(200, """{"success":true}"""),
        )
        val repository = repository(transport, attachmentRouter = attachmentRouter)
        assertTrue(runCatching {
            repository.uploadAndSendAttachment("room-1", "user-me", "Me", AttachmentUploadPayload("image".encodeToByteArray(), "a.png", "image/png"), MessagePartType.Image)
        }.isFailure)
        val failed = repository.messages("room-1").first().single()
        attachmentRouter.returnPlaintext = true

        assertTrue(runCatching { repository.resendMessage(failed.id) }.isFailure)
        val retained = repository.messages("room-1").first().single()
        assertEquals(failed.id, retained.id)
        assertEquals(failed.status, retained.status)
        assertEquals(failed.parts, retained.parts)
        assertEquals(3, transport.requests.size)
    }

    @Test
    fun e2eeAttachmentRuntimeChangeFailsWithoutPlaintextFallback() =
        runTest {
            val key = "messages/room-1/files/a.bin"
            val attachmentRouter = RecordingAttachmentRouter("ciphertext".encodeToByteArray(), sendMessageId = null)
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """{"success":true,"key":"$key","signature":{"url":"http://127.0.0.1:19080/$key","method":"PUT","headers":{}}}""",
                    ),
                    HttpResponse(200, "uploaded"),
                    HttpResponse(200, """{"success":true,"message":"committed"}"""),
                )
            val repository = repository(transport, attachmentRouter = attachmentRouter)

            val failure = runCatching {
                repository.uploadAndSendAttachment(
                    "room-1",
                    "user-me",
                    "Me",
                    AttachmentUploadPayload("plain".encodeToByteArray(), "a.bin"),
                    MessagePartType.File,
                )
            }.exceptionOrNull()

            assertEquals("E2EE 附件发送期间 runtime 已变化", failure?.message)
            assertTrue(
                transport.requests.none {
                    it.url.endsWith("/rooms/room-1/messages") && it.method == HTTPMethod.POST
                },
            )
        }

    @Test
    fun downloadAndCacheAttachment_usesLocalCacheBeforeRequestingDownloadUrlAgain() =
        runTest {
            val bytes = "cached bytes".encodeToByteArray()
            val key = "messages/room-1/files_20260705/a.txt"
            val cache = FileResourceCache(temporaryFolder.newFolder("attachment-cache"))
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        [
                          {
                            "id":"m-file",
                            "room_id":"room-1",
                            "sender_id":"user-a",
                            "content":"[文件]",
                            "created_at":"2026-07-05T00:00:00Z",
                            "parts":[
                              {"position":0,"part_type":"file","attachment":{"key":"$key","name":"a.txt","mime":"text/plain","size":${bytes.size}}}
                            ]
                          }
                        ]
                        """.trimIndent(),
                    ),
                    HttpResponse(200, """{"success":true,"download_url":"http://127.0.0.1:19080/mock-bucket/$key"}"""),
                    HttpResponse(statusCode = 200, body = "", bodyBytes = bytes),
                )
            val repository = repository(transport = transport, attachmentFileCache = cache)

            repository.refreshMessages("room-1")
            val attachment = repository.messages("room-1").first().single().parts.single().attachment!!
            val first = repository.downloadAndCacheAttachment(roomId = "room-1", attachment = attachment)
            val second = repository.downloadAndCacheAttachment(roomId = "room-1", attachment = first)

            assertEquals(first.localPath, second.localPath)
            assertEquals(bytes.toList(), File(first.localPath!!).readBytes().toList())
            assertEquals(first.localPath, repository.messages("room-1").first().single().parts.single().attachment?.localPath)
            assertEquals(3, transport.requests.size)
            assertEquals("http://10.0.2.2:8010/rooms/room-1/messages/attachments/download?key=messages%2Froom-1%2Ffiles_20260705%2Fa.txt&expires_in_seconds=600", transport.requests[1].url)
            assertEquals("http://127.0.0.1:19080/mock-bucket/$key", transport.requests[2].url)
        }

    @Test
    fun downloadAndCacheAttachment_usesDownloadedBytesWhenMetadataSizeDiffers() =
        runTest {
            val bytes = "actual image bytes".encodeToByteArray()
            val key = "messages/room-1/images_20260705/a.png"
            val cache = FileResourceCache(temporaryFolder.newFolder("attachment-size-cache"))
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        [{
                          "id":"m-file",
                          "room_id":"room-1",
                          "sender_id":"user-a",
                          "content":"[图片]",
                          "created_at":"2026-07-05T00:00:00Z",
                          "parts":[{"position":0,"part_type":"image","attachment":{"key":"$key","name":"a.png","mime":"image/png","size":999}}]
                        }]
                        """.trimIndent(),
                    ),
                    HttpResponse(200, """{"success":true,"download_url":"http://127.0.0.1:19080/$key"}"""),
                    HttpResponse(statusCode = 200, body = "", bodyBytes = bytes),
                )
            val repository = repository(transport = transport, attachmentFileCache = cache)

            repository.refreshMessages("room-1")
            val attachment = repository.messages("room-1").first().single().parts.single().attachment!!
            val downloaded = repository.downloadAndCacheAttachment("room-1", attachment)
            val cached = repository.downloadAndCacheAttachment("room-1", downloaded)

            assertEquals(bytes.toList(), File(downloaded.localPath!!).readBytes().toList())
            assertEquals(downloaded.localPath, repository.messages("room-1").first().single().parts.single().attachment?.localPath)
            assertEquals(downloaded.localPath, cached.localPath)
            assertEquals(3, transport.requests.size)
        }

    @Test
    fun e2eeAttachmentDownloadDecryptsBeforeWritingTemporaryCache() =
        runTest {
            val ciphertext = "encrypted-download".encodeToByteArray()
            val plaintext = "decrypted-download".encodeToByteArray()
            val key = "messages/room-1/files/secret.txt"
            val cache = FileResourceCache(temporaryFolder.newFolder("e2ee-download-cache"))
            val attachmentRouter = RecordingAttachmentRouter(ciphertext, decryptedBytes = plaintext)
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """[{"id":"m-file","room_id":"room-1","sender_id":"user-a","content":"[加密附件]","created_at":"2026-08-05T00:00:00Z","parts":[{"position":0,"part_type":"file","attachment":{"key":"$key","name":"secret.txt","mime":"text/plain","size":${plaintext.size}}}]}]""",
                    ),
                    HttpResponse(200, """{"success":true,"download_url":"http://127.0.0.1:19080/$key"}"""),
                    HttpResponse(200, "", bodyBytes = ciphertext),
                )
            val repository = repository(transport, cache, attachmentRouter = attachmentRouter)
            repository.refreshMessages("room-1")
            val attachment = repository.messages("room-1").first().single().parts.single().attachment!!

            val downloaded = repository.downloadAndCacheAttachment("room-1", attachment)

            assertEquals(plaintext.toList(), File(downloaded.localPath!!).readBytes().toList())
            assertEquals(listOf("room-1:m-file:$key"), attachmentRouter.decryptCalls)
        }

    @Test
    fun loadOlderMessages_usesFirstMessageAsBeforeCursorAndMergesResults() =
        runTest {
            val newestId = "00000000-0000-4000-8000-000000000002"
            val olderId = "00000000-0000-4000-8000-000000000001"
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        [
                          {
                            "id":"$newestId",
                            "room_id":"room-1",
                            "sender_id":"user-a",
                            "content":"newer",
                            "created_at":"2026-07-05T00:00:02Z"
                          }
                        ]
                        """.trimIndent(),
                    ),
                    HttpResponse(
                        200,
                        """
                        [
                          {
                            "id":"$olderId",
                            "room_id":"room-1",
                            "sender_id":"user-a",
                            "content":"older",
                            "created_at":"2026-07-05T00:00:01Z"
                          }
                        ]
                        """.trimIndent(),
                    ),
                )
            val repository = repository(transport)

            repository.refreshMessages("room-1")
            val loaded = repository.loadOlderMessages("room-1")

            assertEquals(true, loaded)
            assertEquals(listOf(olderId, newestId), repository.messages("room-1").first().map { it.id })
            assertEquals(
                "http://10.0.2.2:8010/rooms/room-1/messages?limit=50&before_id=$newestId",
                transport.requests[1].url,
            )
        }

    @Test
    fun loadOlderMessages_skipsNonUuidMessagesWhenChoosingCursor() =
        runTest {
            val cursorId = "00000000-0000-4000-8000-000000000001"
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        [
                          {
                            "id":"local-failed-attachment",
                            "room_id":"room-1",
                            "sender_id":"user-a",
                            "content":"failed",
                            "created_at":"2026-07-05T00:00:00Z"
                          },
                          {
                            "id":"$cursorId",
                            "room_id":"room-1",
                            "sender_id":"user-a",
                            "content":"server message",
                            "created_at":"2026-07-05T00:00:01Z"
                          }
                        ]
                        """.trimIndent(),
                    ),
                    HttpResponse(200, "[]"),
                )
            val repository = repository(transport)

            repository.refreshMessages("room-1")
            val loaded = repository.loadOlderMessages("room-1")

            assertEquals(false, loaded)
            assertEquals(
                "http://10.0.2.2:8010/rooms/room-1/messages?limit=50&before_id=$cursorId",
                transport.requests[1].url,
            )
        }

    @Test
    fun loadOlderMessages_doesNotRequestWhenNoUuidCursorExists() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        [
                          {
                            "id":"local-failed-attachment",
                            "room_id":"room-1",
                            "sender_id":"user-a",
                            "content":"failed",
                            "created_at":"2026-07-05T00:00:00Z"
                          }
                        ]
                        """.trimIndent(),
                    ),
                )
            val repository = repository(transport)

            repository.refreshMessages("room-1")
            val requestsBeforePaging = transport.requests.size
            val loaded = repository.loadOlderMessages("room-1")

            assertEquals(false, loaded)
            assertEquals(requestsBeforePaging, transport.requests.size)
        }

    @Test
    fun loadOlderMessages_returnsFalseWhenOlderPageContainsOnlyCachedDuplicates() =
        runTest {
            val messageId = "00000000-0000-4000-8000-000000000002"
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        [
                          {
                            "id":"$messageId",
                            "room_id":"room-1",
                            "sender_id":"user-a",
                            "content":"newer",
                            "created_at":"2026-07-05T00:00:02Z"
                          }
                        ]
                        """.trimIndent(),
                    ),
                    HttpResponse(
                        200,
                        """
                        [
                          {
                            "id":"$messageId",
                            "room_id":"room-1",
                            "sender_id":"user-a",
                            "content":"newer",
                            "created_at":"2026-07-05T00:00:02Z"
                          }
                        ]
                        """.trimIndent(),
                    ),
                )
            val repository = repository(transport)

            repository.refreshMessages("room-1")
            val loaded = repository.loadOlderMessages("room-1")

            assertEquals(false, loaded)
            assertEquals(listOf(messageId), repository.messages("room-1").first().map { it.id })
        }

    @Test
    fun searchMessages_usesCachedMessagesWithoutNetworkRequest() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        [
                          {
                            "id":"m-1",
                            "room_id":"room-1",
                            "sender_id":"user-a",
                            "sender_username":"alice",
                            "content":"hello search",
                            "created_at":"2026-07-05T00:00:00Z"
                          }
                        ]
                        """.trimIndent(),
                    ),
                )
            val repository = repository(transport)

            repository.refreshMessages("room-1")
            val results = repository.searchMessages("room-1", "search")

            assertEquals(listOf("m-1"), results.map { it.id })
            assertEquals(1, transport.requests.size)
        }

    @Test
    fun markRead_callsBackendAndClearsUnreadCount() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(200, """[{"room_id":"room-1","name":"私聊","room_type":"private","unread_count":1}]"""),
                    HttpResponse(
                        200,
                        """[{"id":"m-1","room_id":"room-1","sender_id":"user-a","content":"old","created_at":"2026-07-05T00:00:00Z"}]""",
                    ),
                    HttpResponse(200, """{"success":true}"""),
                )
            val repository = repository(transport)

            repository.refreshChats()
            repository.refreshMessages("room-1")
            repository.markRead("room-1")

            assertEquals(0, repository.chats.first().single().unreadCount)
            assertEquals("http://10.0.2.2:8010/rooms/room-1/messages/read", transport.requests.last().url)
            assertEquals("""{"message_id":"m-1"}""", transport.requests.last().body)
        }

    @Test
    fun chatSummaryActions_callBackendAndUpdateLocalSummaryOrdering() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        [
                          {
                            "room_id":"room-a",
                            "name":"A",
                            "room_type":"group",
                            "unread_count":0,
                            "is_pinned":false,
                            "is_muted":false,
                            "last_message":{"id":"m-a","content":"a","created_at":"2026-07-05T00:00:01Z"}
                          },
                          {
                            "room_id":"room-b",
                            "name":"B",
                            "room_type":"group",
                            "unread_count":0,
                            "is_pinned":false,
                            "is_muted":false,
                            "last_message":{"id":"m-b","content":"b","created_at":"2026-07-05T00:00:02Z"}
                          }
                        ]
                        """.trimIndent(),
                    ),
                    HttpResponse(200, """{"success":true,"is_pinned":true}"""),
                    HttpResponse(200, """{"notification_settings":2}"""),
                )
            val repository = repository(transport)

            repository.refreshChats()
            repository.setChatPinned("room-a", pinned = true)
            repository.setChatMuted("room-a", muted = true)

            val summaries = repository.chats.first()
            assertEquals(listOf("room-a", "room-b"), summaries.map { it.roomId })
            assertEquals(true, summaries.first().isPinned)
            assertEquals(true, summaries.first().isMuted)
            assertEquals(HTTPMethod.POST, transport.requests[1].method)
            assertEquals("http://10.0.2.2:8010/rooms/room-a/pin", transport.requests[1].url)
            assertEquals(HTTPMethod.POST, transport.requests[2].method)
            assertEquals("http://10.0.2.2:8010/rooms/room-a/notification-settings", transport.requests[2].url)
            assertEquals("""{"notification_settings":2}""", transport.requests[2].body)
        }

    @Test
    fun messageActions_callBackendAndUpdateLocalMessages() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """[{"id":"m-1","room_id":"room-1","sender_id":"user-me","content":"seed","created_at":"2026-07-05T00:00:00Z"}]""",
                    ),
                    HttpResponse(
                        200,
                        """{"id":"m-1","room_id":"room-1","sender_id":"user-me","content":"","is_deleted":true,"created_at":"2026-07-05T00:00:00Z"}""",
                    ),
                    HttpResponse(200, "[]"),
                    HttpResponse(
                        200,
                        """
                        {
                          "room_id":"room-1",
                          "is_pinned":true,
                          "pinned_at":"2026-07-05T00:00:02Z",
                          "pinned_by":"user-me",
                          "message":{
                            "id":"m-1",
                            "room_id":"room-1",
                            "sender_id":"user-me",
                            "content":"seed",
                            "is_pinned":true,
                            "pinned_at":"2026-07-05T00:00:02Z",
                            "pinned_by":"user-me",
                            "created_at":"2026-07-05T00:00:00Z"
                          }
                        }
                        """.trimIndent(),
                    ),
                    HttpResponse(
                        200,
                        """{"success":true,"message":"反应已添加","summaries":[{"reaction_key":"👍","count":2,"has_self":true}]}""",
                    ),
                    HttpResponse(
                        200,
                        """{"success":true,"message":"反应已删除","summaries":[]}""",
                    ),
                )
            val repository = repository(transport)

            repository.refreshMessages("room-1")
            val deleted = repository.deleteMessage("room-1", "m-1")
            val pinned = repository.setMessagePinned("room-1", "m-1", pinned = true)
            val reactions = repository.setReaction("room-1", "m-1", "👍", selected = true)
            val emptyReactions = repository.setReaction("room-1", "m-1", "👍", selected = false)

            val message = repository.messages("room-1").first().single()
            assertEquals(true, deleted?.isDeleted)
            assertEquals(true, pinned?.isPinned)
            assertEquals("user-me", pinned?.pinnedBy)
            assertEquals(2L, reactions.single().count)
            assertEquals(0, emptyReactions.size)
            assertEquals(emptyList<Any>(), message.reactions)
            assertEquals(HTTPMethod.DELETE, transport.requests[1].method)
            assertEquals("http://10.0.2.2:8010/rooms/room-1/messages/m-1", transport.requests[1].url)
            assertEquals(HTTPMethod.POST, transport.requests[4].method)
            assertEquals("http://10.0.2.2:8010/rooms/room-1/messages/m-1/reactions", transport.requests[4].url)
            assertEquals("""{"reaction_key":"👍"}""", transport.requests[4].body)
            assertEquals(HTTPMethod.DELETE, transport.requests[5].method)
            assertEquals(
                "http://10.0.2.2:8010/rooms/room-1/messages/m-1/reactions?reaction_key=%F0%9F%91%8D",
                transport.requests[5].url,
            )
        }

    @Test
    fun archiveAndRestoreChat_callBackendAndUpdateLocalSummary() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(200, """{"success":true}"""),
                    HttpResponse(200, """{"success":true}"""),
                    HttpResponse(
                        200,
                        """
                        [
                          {
                            "room_id":"room-a",
                            "name":"A",
                            "room_type":"group",
                            "unread_count":0,
                            "is_pinned":false,
                            "is_muted":false,
                            "last_message":{"id":"m-a","content":"a","created_at":"2026-07-05T00:00:01Z"}
                          }
                        ]
                        """.trimIndent(),
                    ),
                )
            val repository = repository(transport)

            repository.setChatArchived("room-a", archived = true)
            assertEquals(emptyList<Any>(), repository.chats.first())
            repository.setChatArchived("room-a", archived = false)

            assertEquals(listOf("room-a"), repository.chats.first().map { it.roomId })
            assertEquals(HTTPMethod.DELETE, transport.requests[0].method)
            assertEquals("http://10.0.2.2:8010/chats/room-a", transport.requests[0].url)
            assertEquals(HTTPMethod.POST, transport.requests[1].method)
            assertEquals("http://10.0.2.2:8010/chats/room-a/restore", transport.requests[1].url)
        }

    @Test
    fun clearMessages_callBackendAndClearsRoomState() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """[{"id":"m-1","room_id":"room-1","sender_id":"user-a","content":"old","created_at":"2026-07-05T00:00:00Z"}]""",
                    ),
                    HttpResponse(200, """{"room_id":"room-1","deleted_count":1}"""),
                    HttpResponse(
                        200,
                        """[{"room_id":"room-1","name":"私聊","room_type":"private","unread_count":0,"last_message":{"id":"m-1","content":"暂无消息","created_at":"2026-07-05T00:00:00Z"}}]""",
                    ),
                )
            val repository = repository(transport)

            repository.refreshMessages("room-1")
            val deletedCount = repository.clearMessages("room-1")

            assertEquals(1L, deletedCount)
            assertEquals(emptyList<Any>(), repository.messages("room-1").first())
            assertEquals(HTTPMethod.DELETE, transport.requests[1].method)
            assertEquals("http://10.0.2.2:8010/rooms/room-1/messages", transport.requests[1].url)
        }

    @Test
    fun forwardMessage_postsOriginalIdAndUpsertsTargetMessage() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        {
                          "message":{
                            "id":"m-forwarded",
                            "room_id":"room-target",
                            "sender_id":"user-me",
                            "sender_nickname":"Me",
                            "content":"forwarded",
                            "status":"sent",
                            "created_at":"2026-07-05T00:00:03Z"
                          }
                        }
                        """.trimIndent(),
                    ),
                    HttpResponse(200, "[]"),
                )
            val repository = repository(transport)

            val forwarded = repository.forwardMessage("room-target", "m-1")

            assertEquals("m-forwarded", forwarded.id)
            assertEquals("room-target", forwarded.roomId)
            assertEquals(HTTPMethod.POST, transport.requests[0].method)
            assertEquals("http://10.0.2.2:8010/rooms/room-target/messages/forward", transport.requests[0].url)
            assertEquals("""{"original_message_id":"m-1"}""", transport.requests[0].body)
            assertEquals(listOf("m-forwarded"), repository.messages("room-target").first().map { it.id })
        }

    @Test
    fun messageReadsAndFavorites_useBearerAndMapRemotePayloads() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        [
                          {
                            "user_id":"user-b",
                            "username":"bob",
                            "nickname":"Bob",
                            "read_at":"2026-07-05T00:00:04Z"
                          }
                        ]
                        """.trimIndent(),
                    ),
                    HttpResponse(200, """{"success":true}"""),
                    HttpResponse(200, """{"success":true}"""),
                    HttpResponse(
                        200,
                        """
                        {
                          "items":[
                            {
                              "messageId":"m-1",
                              "roomId":"room-1",
                              "senderId":"user-a",
                              "content":"favorite me",
                              "messageType":"text",
                              "messageCreatedAt":"2026-07-05T00:00:00Z",
                              "favoritedAt":"2026-07-05T00:00:05Z"
                            }
                          ],
                          "total":1
                        }
                        """.trimIndent(),
                    ),
                )
            val repository = repository(transport)

            val reads = repository.fetchMessageReads("room-1", "m-1")
            repository.favoriteMessage("room-1", "m-1", favorite = true)
            repository.favoriteMessage("room-1", "m-1", favorite = false)
            val favorites = repository.fetchFavorites(limit = 50, offset = 0)

            assertEquals("user-b", reads.single().userId)
            assertEquals("Bob", reads.single().displayName)
            assertEquals("http://10.0.2.2:8010/rooms/room-1/messages/m-1/reads?meta=1", transport.requests[0].url)
            assertEquals(HTTPMethod.POST, transport.requests[1].method)
            assertEquals("http://10.0.2.2:8010/rooms/room-1/messages/m-1/favorite", transport.requests[1].url)
            assertEquals(HTTPMethod.DELETE, transport.requests[2].method)
            assertEquals("http://10.0.2.2:8010/rooms/room-1/messages/m-1/favorite", transport.requests[2].url)
            assertEquals("m-1", favorites.single().messageId)
            assertEquals("room-1", favorites.single().roomId)
            assertEquals("favorite me", favorites.single().content)
            assertTrue(transport.requests.all { it.headers["Authorization"] == "Bearer access-token" })
        }

    @Test
    fun globalSearchSuggestionAndTrending_callRemoteEndpoints() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        {
                          "results":[
                            {
                              "id":"m-1",
                              "room_id":"room-1",
                              "room_name":"群聊",
                              "sender_id":"user-a",
                              "sender_name":"Alice",
                              "content":"hello redcode",
                              "message_type":"text",
                              "timestamp":"2026-07-05T00:00:00Z"
                            }
                          ],
                          "stats":{"total_results":1,"search_time_ms":1,"query":"hello"},
                          "has_more":false
                        }
                        """.trimIndent(),
                    ),
                    HttpResponse(200, """["hello","hello redcode"]"""),
                    HttpResponse(200, """[{"keyword":"RedCode","frequency":12}]"""),
                )
            val repository = repository(transport)

            val results = repository.searchMessagesGlobal("hello")
            val suggestions = repository.searchSuggestions("he")
            val trending = repository.fetchTrendingKeywords()

            assertEquals("m-1", results.single().id)
            assertEquals("hello redcode", results.single().content)
            assertEquals(listOf("hello", "hello redcode"), suggestions)
            assertEquals("RedCode", trending.single().keyword)
            assertEquals(
                "http://10.0.2.2:8010/messages/search?query=hello&limit=50&offset=0",
                transport.requests[0].url,
            )
            assertEquals(
                "http://10.0.2.2:8010/messages/search/suggestions?prefix=he&limit=10",
                transport.requests[1].url,
            )
            assertEquals(
                "http://10.0.2.2:8010/messages/search/trending",
                transport.requests[2].url,
            )
        }

    @Test
    fun failedSend_isKeptForResendAndResendReplacesLocalMessage() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(500, """{"message":"network down"}"""),
                    HttpResponse(
                        200,
                        """
                        {
                          "message":{
                            "id":"m-retry",
                            "room_id":"room-1",
                            "sender_id":"user-me",
                            "sender_nickname":"Me",
                            "content":"retry me",
                            "status":"sent",
                            "created_at":"2026-07-05T00:00:02Z"
                          }
                        }
                        """.trimIndent(),
                    ),
                    HttpResponse(200, "[]"),
                )
            val repository = repository(transport)

            val error = runCatching { repository.sendText("room-1", "user-me", "Me", " retry me ") }.exceptionOrNull()
            val failed = repository.messages("room-1").first().single()
            val resent = repository.resendMessage(failed.id)

            assertEquals("network down", error?.message)
            assertEquals(failed.id, (error as com.redcode.im.androidapp.data.chat.MessageSendFailure).localMessageId)
            assertEquals("network down", error.cause?.message)
            assertEquals(MessageStatus.Failed, failed.status)
            assertEquals("m-retry", resent?.id)
            assertEquals(listOf("m-retry"), repository.messages("room-1").first().map { it.id })
            assertEquals(MessageStatus.Sent, repository.messages("room-1").first().single().status)
        }

    @Test
    fun missingToken_rejectsRemoteOperations() =
        runTest {
            val repository =
                RemoteChatRepository(
                    remoteDataSource = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), QueueTransport())),
                    session = MutableStateFlow(null),
                )

            assertTrue(runCatching { repository.refreshChats() }.exceptionOrNull() is IllegalStateException)
        }

    @Test
    fun sendTextWithLinkPreview_sendsTokenAndKeepsDraftPreviewUntilServerEcho() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """{"message":{"id":"m-lp","room_id":"room-1","sender_id":"user-me","sender_nickname":"Me","content":"mira https://a.mx","status":"sent","created_at":"2026-11-20T00:00:02Z"}}""",
                    ),
                    HttpResponse(200, "[]"),
                )
            val repository = repository(transport)
            val draft = com.redcode.im.androidapp.core.model.MessageLinkPreview(url = "https://a.mx", title = "A")
            val sent = repository.sendTextWithLinkPreview("room-1", "user-me", "Me", "  mira https://a.mx ", linkPreviewToken = "tok-1", draftPreview = draft)
            assertEquals("m-lp", sent.id)
            assertTrue(transport.requests.first().body.orEmpty().contains("tok-1"))
            assertTrue(runCatching { repository.sendTextWithLinkPreview("room-1", "user-me", "Me", "   ", linkPreviewToken = "t") }.isFailure)

            val failing = repository(QueueTransport(HttpResponse(500, """{"message":"boom"}""")))
            val failure = runCatching { failing.sendTextWithLinkPreview("room-1", "user-me", "Me", "hola https://a.mx", linkPreviewToken = "t") }.exceptionOrNull()
            assertTrue(failure is com.redcode.im.androidapp.data.chat.MessageSendFailure)
        }

    @Test
    fun uploadAndSendVideo_uploadsPlaintextCoverFirstAndDegradesWhenCoverFails() =
        runTest {
            val coverKey = "messages/room-1/thumbnails_20261120/cover.jpg"
            val videoKey = "messages/room-1/videos_20261120/v.mp4"
            fun sign(key: String) =
                HttpResponse(200, """{"success":true,"message":"ok","key":"$key","signature":{"url":"http://127.0.0.1:19080/mock-bucket/$key","method":"PUT","headers":{}}}""")
            val sentJson =
                """{"message":{"id":"m-v","room_id":"room-1","sender_id":"user-me","sender_nickname":"Me","content":"[视频]","status":"sent","created_at":"2026-11-20T00:00:02Z","parts":[{"position":0,"part_type":"video","attachment":{"key":"$videoKey","name":"v.mp4","mime":"video/mp4","size":5,"thumbnail_key":"$coverKey"}}]}}"""
            val transport =
                QueueTransport(
                    sign(coverKey),
                    HttpResponse(200, "uploaded"),
                    HttpResponse(200, """{"success":true,"message":"committed"}"""),
                    sign(videoKey),
                    HttpResponse(200, "uploaded"),
                    HttpResponse(200, """{"success":true,"message":"committed"}"""),
                    HttpResponse(200, sentJson),
                    HttpResponse(200, "[]"),
                )
            val repository =
                RemoteChatRepository(
                    remoteDataSource = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)),
                    session = MutableStateFlow(session()),
                    plaintextThumbnailMode = { true },
                    thumbnailValidator = { true },
                )
            val video =
                AttachmentUploadPayload(
                    "video".encodeToByteArray(),
                    "v.mp4",
                    "video/mp4",
                    videoThumbnail = com.redcode.im.androidapp.core.model.VideoThumbnailPayload("cover".encodeToByteArray()),
                )
            val progress = mutableListOf<Float>()
            val sent = repository.uploadAndSendAttachment("room-1", "user-me", "Me", video, MessagePartType.Video, onProgress = { _, p -> progress += p })
            assertEquals("m-v", sent.id)
            assertTrue(transport.requests[0].body.orEmpty().contains("thumbnail"))
            assertTrue(transport.requests.any { it.body.orEmpty().contains(coverKey) })

            // 封面签名失败（HTTP 500）：降级为无封面继续发视频。
            val degraded =
                QueueTransport(
                    HttpResponse(500, """{"message":"sign failed"}"""),
                    sign(videoKey),
                    HttpResponse(200, "uploaded"),
                    HttpResponse(200, """{"success":true,"message":"committed"}"""),
                    HttpResponse(200, sentJson),
                    HttpResponse(200, "[]"),
                )
            val repository2 =
                RemoteChatRepository(
                    remoteDataSource = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), degraded)),
                    session = MutableStateFlow(session()),
                    plaintextThumbnailMode = { true },
                    thumbnailValidator = { true },
                )
            assertEquals("m-v", repository2.uploadAndSendAttachment("room-1", "user-me", "Me", video, MessagePartType.Video).id)
            assertTrue(degraded.requests.drop(1).none { it.body.orEmpty().contains(coverKey) })
        }

    private fun repository(
        transport: HttpTransport,
        attachmentFileCache: FileResourceCache? = null,
        incomingResolver: IncomingChatMessageResolver? = null,
        outgoingRouter: OutgoingTextMessageRouter? = null,
        attachmentRouter: AttachmentMessageRouter? = null,
    ): RemoteChatRepository =
        RemoteChatRepository(
            remoteDataSource = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)),
            session = MutableStateFlow(session()),
            attachmentFileCache = attachmentFileCache,
            incomingResolver = incomingResolver,
            outgoingRouter = outgoingRouter,
            attachmentRouter = attachmentRouter,
        )

    private fun session(): AuthSession =
        AuthSession(
            user = AuthUser(id = "user-me", accountName = "me", displayName = "Me"),
            tokens = TokenPair(accessToken = "access-token", refreshToken = "refresh-token"),
        )

    private fun String.withoutIdempotencyKey(): String =
        replace(Regex(""","idempotency_key":"[0-9a-f-]{36}""""), "")

    private fun String?.idempotencyKey(): String? =
        this?.let { Regex(""""idempotency_key":"([0-9a-f-]{36})"""").find(it)?.groupValues?.get(1) }

    private class QueueTransport(
        vararg responses: HttpResponse,
    ) : HttpTransport {
        private val responses = ArrayDeque(responses.toList())
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return responses.removeFirst()
        }
    }

    private class PendingObservingQueueTransport(
        private val responses: ArrayDeque<HttpResponse>,
        private val beforeResponse: suspend (HttpRequest) -> Unit,
    ) : HttpTransport {
        var repository: RemoteChatRepository? = null
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            beforeResponse(request)
            return responses.removeFirst()
        }
    }

    private class RecordingIncomingResolver(private val resolvedText: String) : IncomingChatMessageResolver {
        val messages = mutableListOf<BackendChatMessage>()
        val sources = mutableListOf<E2eeMessageSource>()
        val remembered = mutableListOf<ChatMessage>()

        override suspend fun resolve(
            message: BackendChatMessage,
            source: E2eeMessageSource,
            cachedMessage: ChatMessage?,
        ): ChatMessage {
            messages += message
            sources += source
            return message.toDomain().copy(text = resolvedText)
        }

        override suspend fun rememberResolved(message: ChatMessage, expectedAccountId: String?) {
            remembered += message
        }
    }

    private class RecordingOutgoingRouter(
        private val messageId: String,
        private val failFirst: Boolean = false,
    ) : OutgoingTextMessageRouter {
        val calls = mutableListOf<String>()

        override suspend fun send(
            roomId: String,
            peerUserId: String?,
            text: String,
            retry: Boolean,
            quotedMessageId: String?,
        ): String? {
            calls += "$roomId:$peerUserId:$text:$retry"
            if (failFirst && !retry) error("encrypted send failed")
            return messageId
        }
    }

    private class RecordingAttachmentRouter(
        private val ciphertext: ByteArray,
        private val decryptedBytes: ByteArray? = null,
        private val sendMessageId: String? = "m-encrypted-attachment",
        private val failFirstSend: Boolean = false,
    ) : AttachmentMessageRouter {
        val preparedKeys = mutableListOf<String>()
        val preparedPositions = mutableListOf<Int>()
        val sendCalls = mutableListOf<String>()
        val sentTexts = mutableListOf<String?>()
        val sentObjectKeys = mutableListOf<List<String>>()
        var returnPlaintext = false
        var beforeSend: suspend () -> Unit = {}
        val decryptCalls = mutableListOf<String>()

        override suspend fun prepareUpload(
            roomId: String,
            objectKey: String,
            name: String,
            mimeType: String,
            size: Long,
            partPosition: Int,
            plaintext: ByteArray,
        ): E2eePreparedAttachment? {
            if (returnPlaintext) return null
            preparedKeys += objectKey
            preparedPositions += partPosition
            return E2eePreparedAttachment(
                ciphertext,
                E2eeAttachmentPart(
                    "00000000-0000-4000-8000-000000000001",
                    objectKey,
                    name,
                    mimeType,
                    size,
                    partPosition,
                    ByteArray(12),
                    ByteArray(32),
                ),
            )
        }

        override suspend fun send(
            roomId: String,
            peerUserId: String?,
            parts: List<E2eeAttachmentPart>,
            text: String?,
            retry: Boolean,
            quotedMessageId: String?,
            retryObjectKeys: List<String>,
        ): String? {
            sendCalls += "$roomId:$peerUserId:${parts.size}:$retry"
            sentTexts += text
            sentObjectKeys += retryObjectKeys
            if (failFirstSend && !retry) error("encrypted send failed")
            if (returnPlaintext) return null
            beforeSend()
            return sendMessageId
        }

        override suspend fun decryptDownload(
            roomId: String,
            messageId: String,
            objectKey: String,
            ciphertext: ByteArray,
        ): ByteArray? {
            decryptCalls += "$roomId:$messageId:$objectKey"
            return decryptedBytes
        }
    }
}
