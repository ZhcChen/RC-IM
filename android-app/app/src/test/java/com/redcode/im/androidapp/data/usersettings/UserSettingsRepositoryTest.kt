package com.redcode.im.androidapp.data.usersettings

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.chat.ChatFolderDraft
import com.redcode.im.androidapp.data.chat.HttpChatFolderManagementRepository
import com.redcode.im.androidapp.data.chat.UnavailableChatFolderManagementRepository
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.network.NetworkFailure
import java.time.Instant
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class UserSettingsRepositoryTest {
    private class RecordingTransport(private val responses: ArrayDeque<HttpResponse>) : HttpTransport {
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return responses.removeFirst()
        }
    }

    private fun client(transport: HttpTransport) = APIClient(RedCodeEnvironment("http://127.0.0.1:8010/", "ws://127.0.0.1:8010/ws"), transport = transport)

    private val session = MutableStateFlow<AuthSession?>(AuthSession(AuthUser("me", "me", "Yo"), TokenPair("tok-1", "r")))

    private val full =
        """{"last_seen_visibility":2,"phone_visibility":0,"friend_request_policy":1,"discoverable_by_phone":false,"read_receipts_enabled":false,""" +
            """"notify_private":false,"notify_group":true,"notify_show_preview":false,"link_preview_enabled":false,"updated_at":"2026-11-20T10:00:00.123456Z"}"""

    @Test
    fun json_decodesFullAndLenientPayloads() {
        val parsed = UserSettingsJson.settings(Json.parseToJsonElement(full))
        assertEquals(V4PrivacyAudience.Nobody, parsed.lastSeenVisibility)
        assertEquals(V4PrivacyAudience.Everyone, parsed.phoneVisibility)
        assertEquals(V4FriendRequestPolicy.FriendsOfFriends, parsed.friendRequestPolicy)
        assertEquals(false, parsed.discoverableByPhone)
        assertEquals(false, parsed.linkPreviewEnabled)
        assertEquals(Instant.parse("2026-11-20T10:00:00.123456Z"), parsed.updatedAt)
        // 缺字段、越界、类型不对、字符串数字 / 布尔：按字段回落默认值或宽松读取。
        val lenient = UserSettingsJson.settings(Json.parseToJsonElement("""{"last_seen_visibility":9,"phone_visibility":"2","notify_group":"false","read_receipts_enabled":[],"updated_at":"2026-11-20T18:00:00+08:00"}"""))
        assertEquals(V4PrivacyAudience.Everyone, lenient.lastSeenVisibility)
        assertEquals(V4PrivacyAudience.Nobody, lenient.phoneVisibility)
        assertEquals(false, lenient.notifyGroup)
        assertEquals(true, lenient.readReceiptsEnabled)
        assertEquals(Instant.parse("2026-11-20T10:00:00Z"), lenient.updatedAt)
        assertEquals(UserSettings(), UserSettingsJson.settings(JsonPrimitive("x")))
        assertNull(UserSettingsJson.settings(Json.parseToJsonElement("""{"updated_at":"garbage"}""")).updatedAt)
        // 默认值：手机号默认“联系人”。
        assertEquals(V4PrivacyAudience.Contacts, UserSettings().phoneVisibility)
    }

    @Test
    fun patch_encodesOnlyTouchedFields() {
        assertTrue(UserSettingsPatch().isEmpty)
        assertEquals("""{"phone_visibility":2,"notify_private":false}""", UserSettingsPatch(phoneVisibility = V4PrivacyAudience.Nobody, notifyPrivate = false).toJson().toString())
        val all =
            UserSettingsPatch(
                lastSeenVisibility = V4PrivacyAudience.Contacts,
                phoneVisibility = V4PrivacyAudience.Everyone,
                friendRequestPolicy = V4FriendRequestPolicy.Nobody,
                discoverableByPhone = true,
                readReceiptsEnabled = true,
                notifyPrivate = true,
                notifyGroup = false,
                notifyShowPreview = true,
                linkPreviewEnabled = false,
            )
        assertEquals(9, all.toJson().size)
        assertEquals(V4FriendRequestPolicy.Nobody, UserSettings().applying(all).friendRequestPolicy)
    }

    @Test
    fun httpRepository_followsContractAndUsesSessionToken() =
        runTest {
            val transport =
                RecordingTransport(
                    ArrayDeque(
                        listOf(
                            HttpResponse(200, full),
                            HttpResponse(200, full),
                            HttpResponse(200, full.dropLast(1) + ""","rooms_reset":4}"""),
                        ),
                    ),
                )
            val repo = HttpUserSettingsRepository(client(transport), session)
            assertEquals(V4PrivacyAudience.Nobody, repo.fetch().lastSeenVisibility)
            repo.update(UserSettingsPatch(notifyGroup = true))
            assertEquals(4, repo.resetNotifications().roomsReset)
            assertEquals(
                listOf(
                    HTTPMethod.GET to "/users/me/settings",
                    HTTPMethod.PATCH to "/users/me/settings",
                    HTTPMethod.POST to "/users/me/settings/notifications/reset",
                ),
                transport.requests.map { it.method to it.url.removePrefix("http://127.0.0.1:8010") },
            )
            assertEquals("""{"notify_group":true}""", transport.requests[1].body)
            assertTrue(transport.requests.all { it.headers["Authorization"] == "Bearer tok-1" })
            assertEquals(0, UserSettingsJson.reset(JsonObject(emptyMap())).roomsReset)
            session.value = null
            assertEquals(401, (runCatching { repo.fetch() }.exceptionOrNull() as NetworkFailure).statusCode)
            assertEquals(404, (runCatching { UnavailableUserSettingsRepository.fetch() }.exceptionOrNull() as NetworkFailure).statusCode)
            assertEquals(404, (runCatching { UnavailableUserSettingsRepository.update(UserSettingsPatch()) }.exceptionOrNull() as NetworkFailure).statusCode)
            assertEquals(404, (runCatching { UnavailableUserSettingsRepository.resetNotifications() }.exceptionOrNull() as NetworkFailure).statusCode)
        }

    @Test
    fun chatFolderHttpRepository_followsContract() =
        runTest {
            val folder = """{"id":"f1","name":"VIP","emoji":null,"include_types":2,"include_room_ids":["r1"],"exclude_flags":4,"exclude_room_ids":[],"position":0,"created_at":"2026-11-20T10:00:00Z","updated_at":"2026-11-20T10:00:00Z","deleted_at":null}"""
            val deleted = folder.replace(""""deleted_at":null""", """"deleted_at":"2026-11-20T10:01:00Z"""")
            val transport =
                RecordingTransport(
                    ArrayDeque(
                        listOf(
                            HttpResponse(200, folder),
                            HttpResponse(200, folder),
                            HttpResponse(200, deleted),
                            HttpResponse(200, """{"folders":[$folder,{"bad":1}]}"""),
                            HttpResponse(422, """{"code":50001,"message":"x"}"""),
                        ),
                    ),
                )
            val repo = HttpChatFolderManagementRepository(client(transport), session.apply { value = AuthSession(AuthUser("me", "me", "Yo"), TokenPair("tok-2", "r")) })
            val draft = ChatFolderDraft(name = " VIP ", emoji = " 💼 ", includeTypes = 2, includeRoomIds = listOf("r1", "r1"))
            assertEquals("f1", repo.create(draft).id)
            repo.update("f1", draft.copy(emoji = null), clearEmoji = true)
            assertTrue(repo.delete("f1").isDeleted)
            assertEquals(listOf("f1"), repo.reorder(listOf("f1")).map { it.id })
            assertEquals(50001, (runCatching { repo.create(draft) }.exceptionOrNull() as NetworkFailure).code)
            assertEquals(
                listOf(
                    HTTPMethod.POST to "/chat-folders",
                    HTTPMethod.PATCH to "/chat-folders/f1",
                    HTTPMethod.DELETE to "/chat-folders/f1",
                    HTTPMethod.PUT to "/chat-folders/order",
                    HTTPMethod.POST to "/chat-folders",
                ),
                transport.requests.map { it.method to it.url.removePrefix("http://127.0.0.1:8010") },
            )
            assertEquals(
                """{"name":"VIP","emoji":"💼","include_types":2,"include_room_ids":["r1"],"exclude_flags":4,"exclude_room_ids":[]}""",
                transport.requests[0].body,
            )
            assertTrue(transport.requests[1].body!!.contains(""""emoji":null"""))
            assertEquals("""{"folder_ids":["f1"]}""", transport.requests[3].body)
            // 新建时空图标省略。
            assertTrue(!ChatFolderDraft(name = "x").toJson().containsKey("emoji"))
            assertEquals(404, (runCatching { UnavailableChatFolderManagementRepository.create(draft) }.exceptionOrNull() as NetworkFailure).statusCode)
            assertEquals(404, (runCatching { UnavailableChatFolderManagementRepository.update("f", draft, false) }.exceptionOrNull() as NetworkFailure).statusCode)
            assertEquals(404, (runCatching { UnavailableChatFolderManagementRepository.delete("f") }.exceptionOrNull() as NetworkFailure).statusCode)
            assertEquals(404, (runCatching { UnavailableChatFolderManagementRepository.reorder(listOf("f")) }.exceptionOrNull() as NetworkFailure).statusCode)
        }
}
