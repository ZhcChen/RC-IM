package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.chat.ChatMuteDuration
import com.redcode.im.androidapp.data.chat.HttpChatRemoteDataSource
import com.redcode.im.androidapp.data.chat.activeMutedUntil
import com.redcode.im.androidapp.data.chat.chatMuteRequest
import com.redcode.im.androidapp.data.chat.isEffectivelyMuted
import com.redcode.im.androidapp.data.profile.HttpProfileSignatureRepository
import com.redcode.im.androidapp.data.profile.ProfileSignatureRules
import com.redcode.im.androidapp.data.qr.HttpUserQrRepository
import com.redcode.im.androidapp.data.qr.isUserQrCodeInvalid
import com.redcode.im.androidapp.data.qr.userQrTokenFromEvent
import com.redcode.im.androidapp.data.roomprefs.HttpRoomTranslationPreferenceRepository
import com.redcode.im.androidapp.data.roomprefs.RoomTranslateMode
import com.redcode.im.androidapp.data.roomprefs.normalizeRoomPeerLang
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
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 019 资料页数据层：静音时长、个人简介、按会话翻译、二维码令牌。 */
class Profile019DataTest {
    private val json = Json { ignoreUnknownKeys = true }

    // region 静音

    @Test
    fun muteDurationsMatchContract() {
        assertEquals(listOf(3_600L, 28_800L, 86_400L, 604_800L, null), ChatMuteDuration.entries.map { it.seconds })
        assertEquals("""{"notification_settings":2,"mute_duration_seconds":3600}""", json.encodeToString(chatMuteRequest(ChatMuteDuration.OneHour)))
        assertEquals("""{"notification_settings":2}""", json.encodeToString(chatMuteRequest(ChatMuteDuration.Forever)))
        assertEquals("""{"notification_settings":0}""", json.encodeToString(chatMuteRequest(null)))
    }

    @Test
    fun muteRoomPostsDurationAndParsesMutedUntil() =
        runTest {
            val transport = QueueTransport(HttpResponse(200, """{"notification_settings":2,"muted_until":"2026-11-26T09:00:00+00:00"}"""), HttpResponse(200, "{}"))
            val source = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val until = source.muteRoom("room-1", 28_800L, "t")
            val forever = source.muteRoom("room-1", null, "t")

            assertEquals(Instant.parse("2026-11-26T09:00:00Z"), until)
            assertNull(forever)
            assertTrue(transport.requests[0].url.endsWith("/rooms/room-1/notification-settings"))
            assertEquals("""{"notification_settings":2,"mute_duration_seconds":28800}""", transport.requests[0].body)
            assertEquals("""{"notification_settings":2}""", transport.requests[1].body)
        }

    @Test
    fun timedMuteExpiresLocally() {
        val now = Instant.parse("2026-11-26T08:00:00Z")
        val timed = ChatSummary(roomId = "r", title = "t", roomType = com.redcode.im.androidapp.core.model.ChatRoomType.Direct, lastMessagePreview = "", isMuted = true, mutedUntil = now.plusSeconds(60))
        assertTrue(timed.isEffectivelyMuted(now))
        assertEquals(now.plusSeconds(60), timed.activeMutedUntil(now))
        assertFalse(timed.isEffectivelyMuted(now.plusSeconds(61)))
        assertNull(timed.activeMutedUntil(now.plusSeconds(61)))
        val forever = timed.copy(mutedUntil = null)
        assertTrue(forever.isEffectivelyMuted(now.plusSeconds(1_000_000)))
        assertNull(forever.activeMutedUntil(now))
        assertFalse(timed.copy(isMuted = false).isEffectivelyMuted(now))
    }

    // endregion

    // region 个人简介

    @Test
    fun signatureCountsCodePointsAndTrims() {
        val emoji = "😀".repeat(70)
        assertEquals(70, ProfileSignatureRules.length(emoji))
        assertTrue(ProfileSignatureRules.isValid(emoji))
        assertFalse(ProfileSignatureRules.isValid(emoji + "😀"))
        assertTrue(ProfileSignatureRules.isValid("  " + "字".repeat(70) + "  "))
        assertEquals(0, ProfileSignatureRules.remaining("中".repeat(70)))
        assertEquals(68, ProfileSignatureRules.remaining("  hi  "))
        // 截断不拆代理对，保留前导空白
        val clamped = ProfileSignatureRules.clampInput(" " + "😀".repeat(75))
        assertEquals(" " + "😀".repeat(70), clamped)
        assertEquals("短", ProfileSignatureRules.clampInput("短"))
    }

    @Test
    fun signatureSavePatchesTrimmedValueAndEmptyClears() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(200, """{"id":"me","signature":"Hola"}"""),
                    HttpResponse(200, """{"id":"me","signature":null}"""),
                    HttpResponse(200, """{"id":"me","signature":" Hola "}"""),
                )
            val repository = HttpProfileSignatureRepository(APIClient(RedCodeEnvironment.localEmulator(), transport), MutableStateFlow(session()))

            assertEquals("Hola", repository.save("  Hola  "))
            assertNull(repository.save("   "))
            assertEquals("Hola", repository.load())

            assertEquals(HTTPMethod.PATCH, transport.requests[0].method)
            assertEquals("""{"signature":"Hola"}""", transport.requests[0].body)
            assertEquals("""{"signature":""}""", transport.requests[1].body)
            assertEquals(HTTPMethod.GET, transport.requests[2].method)
            // 本机 API 实测 `/users/me` 没有 GET（405），当前简介从 `/auth/me` 读。
            assertTrue(transport.requests[2].url.endsWith("/auth/me"))
            val tooLong = runCatching { repository.save("a".repeat(71)) }.exceptionOrNull()
            assertTrue(tooLong is IllegalArgumentException)
            assertEquals(3, transport.requests.size)
        }

    // endregion

    // region 按会话翻译

    @Test
    fun translationPreferencePutsModeAndNormalizedLang() =
        runTest {
            val transport = QueueTransport(HttpResponse(200, """{"room_id":"r","translate_mode":1,"translate_peer_lang":"es"}"""), HttpResponse(200, "{}"))
            val repository = HttpRoomTranslationPreferenceRepository(APIClient(RedCodeEnvironment.localEmulator(), transport), MutableStateFlow(session()))

            repository.update("room-1", RoomTranslateMode.On, "es-MX")
            repository.update("room-1", RoomTranslateMode.FollowAccount, null)

            assertEquals(HTTPMethod.PUT, transport.requests[0].method)
            assertTrue(transport.requests[0].url.endsWith("/rooms/room-1/translation-preference"))
            assertEquals("""{"mode":1,"peer_lang":"es"}""", transport.requests[0].body)
            assertEquals("""{"mode":0}""", transport.requests[1].body)
            assertEquals("zh", normalizeRoomPeerLang("ZH_cn"))
            assertNull(normalizeRoomPeerLang("fr"))
            assertEquals(RoomTranslateMode.FollowAccount, RoomTranslateMode.fromWire(9))
        }

    // endregion

    // region 二维码令牌

    @Test
    fun qrTokenEndpointsAndCards() =
        runTest {
            val token = "AbCdEfGhIjKlMnOpQrSt_-"
            val tokenBody = """{"token":"$token","created_at":"2026-11-26T08:00:00Z","url":"https://www.imchatly.com/u/$token","qr_content":"redcode-im://u/$token"}"""
            val card = """{"id":"u2","nickname":"Ana","username":"ana","is_friend":true,"signature":" Hola "}"""
            val transport =
                QueueTransport(HttpResponse(200, tokenBody), HttpResponse(200, tokenBody), HttpResponse(200, card), HttpResponse(200, card))
            val repository = HttpUserQrRepository(APIClient(RedCodeEnvironment.localEmulator(), transport), MutableStateFlow(session()))

            assertEquals("redcode-im://u/$token", repository.current().qrContent)
            assertEquals(token, repository.reset().token)
            val byToken = repository.cardByToken(token)
            val legacy = repository.cardByLegacyUserId("11111111-1111-4111-8111-111111111111")

            assertTrue(transport.requests[0].url.endsWith("/users/me/qr-token"))
            assertEquals(HTTPMethod.POST, transport.requests[1].method)
            assertTrue(transport.requests[1].url.endsWith("/users/me/qr-token/reset"))
            assertTrue(transport.requests[2].url.endsWith("/users/qr/$token/card"))
            assertTrue(transport.requests[3].url.endsWith("/users/11111111-1111-4111-8111-111111111111/card?source=qr"))
            assertEquals("Hola", byToken.contact.signature)
            assertTrue(legacy.isFriend)
        }

    @Test
    fun qrTokenEventAndInvalidErrorClassification() {
        val event =
            buildJsonObject {
                put("type", "user_qr_token_update")
                put("token", "tok123456789012345678")
                put("created_at", "2026-11-26T08:00:00Z")
            }
        val parsed = userQrTokenFromEvent(event)
        assertEquals("redcode-im://u/tok123456789012345678", parsed?.qrContent)
        assertNull(userQrTokenFromEvent(buildJsonObject { put("type", JsonPrimitive("user_qr_token_update")) }))

        assertTrue(NetworkFailure(statusCode = 404, message = "二维码已失效", code = 40411).isUserQrCodeInvalid())
        assertFalse(NetworkFailure(statusCode = 404, message = "用户不存在", code = 40401).isUserQrCodeInvalid())
        assertFalse(IllegalStateException("x").isUserQrCodeInvalid())
    }

    // endregion

    private fun session() =
        AuthSession(AuthUser(id = "me", accountName = "me", displayName = "Me"), TokenPair("token-1", "refresh"))

    private class QueueTransport(vararg responses: HttpResponse) : HttpTransport {
        private val responses = ArrayDeque(responses.toList())
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return responses.removeFirst()
        }
    }
}
