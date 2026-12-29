package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.feature.discover.QrCodeDecoder
import com.redcode.im.androidapp.feature.discover.QrPayload
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class QrPayloadParserTest {
    @Test
    fun userPayloadRoundTripKeepsCanonicalUuid() {
        val userId = "11111111-1111-4111-8111-111111111111"

        val payload = QrCodeDecoder.userPayload(userId)

        assertEquals("redcode-im://user/$userId", payload)
        assertEquals(QrPayload.User(userId), QrCodeDecoder.parse(payload))
    }

    @Test
    fun legacyRawUuidRemainsDesktopLoginPayload() {
        val qrId = "11111111-1111-4111-8111-111111111111"

        assertEquals(QrPayload.LoginSession(qrId), QrCodeDecoder.parse(qrId))
    }

    @Test
    fun malformedUserPayloadDoesNotFallBackToLoginSession() {
        assertTrue(QrCodeDecoder.parse("redcode-im://user/not-a-uuid") is QrPayload.Invalid)
    }

    // region 019 FR-023：令牌二维码

    private val token = "AbCdEfGhIjKlMnOpQrSt_-"

    @Test
    fun tokenPayloadsParseFromSchemeAndWebUrl() {
        assertEquals(QrPayload.UserToken(token), QrCodeDecoder.parse("redcode-im://u/$token"))
        assertEquals(QrPayload.UserToken(token), QrCodeDecoder.parse("  REDCODE-IM://u/$token/ "))
        assertEquals(QrPayload.UserToken(token), QrCodeDecoder.parse("https://www.imchatly.com/u/$token"))
        assertEquals(QrPayload.UserToken(token), QrCodeDecoder.parse("HTTPS://WWW.IMCHATLY.COM/U/$token?from=qr#x"))
        assertEquals(QrPayload.UserToken(token), QrCodeDecoder.parse("www.imchatly.com/u/$token/"))
    }

    @Test
    fun tokenCaseIsPreserved() {
        val payload = QrCodeDecoder.parse("redcode-im://u/$token") as QrPayload.UserToken
        assertEquals("AbCdEfGhIjKlMnOpQrSt_-", payload.token)
    }

    @Test
    fun invalidTokenPayloadsAreRejected() {
        assertTrue(QrCodeDecoder.parse("redcode-im://u/") is QrPayload.Invalid)
        assertTrue(QrCodeDecoder.parse("redcode-im://u/bad token!") is QrPayload.Invalid)
        assertTrue(QrCodeDecoder.parse("redcode-im://u/short") is QrPayload.Invalid)
        assertTrue(QrCodeDecoder.parse("https://evil.example.com/u/$token") is QrPayload.Invalid)
        assertTrue(QrCodeDecoder.parse("https://www.imchatly.com/u/$token/extra") is QrPayload.Invalid)
        assertTrue(QrCodeDecoder.parse("ftp://www.imchatly.com/u/$token") is QrPayload.Invalid)
        assertTrue(QrCodeDecoder.parse("") is QrPayload.Invalid)
    }

    @Test
    fun legacyAndOtherFormatsUnaffected() {
        val userId = "11111111-1111-4111-8111-111111111111"
        assertEquals(QrPayload.User(userId), QrCodeDecoder.parse("redcode-im://USER/${userId.uppercase()}"))
        assertEquals(QrPayload.GroupInvite(token), QrCodeDecoder.parse("https://www.imchatly.com/g/$token"))
        assertEquals(QrPayload.LoginSession(userId), QrCodeDecoder.parse(userId))
    }

    // endregion
}
