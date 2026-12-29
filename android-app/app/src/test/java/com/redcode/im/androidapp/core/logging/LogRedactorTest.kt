package com.redcode.im.androidapp.core.logging

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class LogRedactorTest {
    @Test
    fun url_dropsQueryAndTemplatesIdSegments() {
        assertEquals(
            "download https://cos.example.com/chat/:id/:id?…",
            LogRedactor.redact(
                "download https://cos.example.com/chat/0f8fad5b-d9cb-469f-a165-70867728950e/a1b2c3d4e5f6a7b8c9d0e1f2?q-signature=abc&q-ak=1",
            ),
        )
        assertEquals("wss://api.example.com:8443/ws?…", LogRedactor.urlForLog("wss://api.example.com:8443/ws?format=proto2"))
        assertEquals("/api/rooms/:id/messages", LogRedactor.pathTemplate("/api/rooms/42/messages?before=x"))
        assertEquals("/api/users/me/profile", LogRedactor.pathTemplate("/api/users/me/profile"))
    }

    @Test
    fun secrets_areRedacted() {
        val jwt = "eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0NTY3ODkwIn0.c2lnbmF0dXJl"
        val text =
            LogRedactor.redact(
                "Authorization: Bearer abc.def-123 token=$jwt password=secret1 code=123456 " +
                    "{\"access_token\":\"xyz\",\"sms_code\":\"9988\"} raw $jwt",
            )
        assertFalse(text, text.contains("abc.def-123"))
        assertFalse(text, text.contains("secret1"))
        assertFalse(text, text.contains("123456"))
        assertFalse(text, text.contains("xyz"))
        assertFalse(text, text.contains("9988"))
        assertFalse(text, text.contains("eyJ"))
        assertTrue(text, text.contains("<jwt>"))
        assertTrue(text, text.contains("password=<redacted>"))
    }

    @Test
    fun emailAndPhone_areReplaced() {
        assertEquals("user <email> phone <phone> / <phone>", LogRedactor.redact("user a.b+c@example.co phone 13812345678 / +5215512345678"))
    }

    @Test
    fun ordinaryNumbersAndIds_areKept() {
        val text = "closed by peer closeCode=1006 elapsed_ms=15342 bytes=10485760 build=402 room=0f8fad5b-d9cb-469f-a165-70867728950e"
        assertEquals(text, LogRedactor.redact(text))
    }

    /** 019 T045：T040 复核列出的漏网样例。 */
    @Test
    fun reviewSamples_prefixedTokenKeys_areRedacted() {
        val text =
            LogRedactor.redact(
                "qr_token=abcDEF123456 fcm_token=xyz987 pushToken=ptk-555 deviceToken: \"dvc111\" " +
                    "accessToken=acc222 {\"push_token\":\"pt333\"} x-cos-security-token=cos444 client_secret=cs555 api_key=ak666",
            )
        listOf("abcDEF123456", "xyz987", "ptk-555", "dvc111", "acc222", "pt333", "cos444", "cs555", "ak666").forEach {
            assertFalse("$it in $text", text.contains(it))
        }
        assertTrue(text, text.contains("qr_token=<redacted>"))
        assertTrue(text, text.contains("pushToken=<redacted>"))
    }

    @Test
    fun reviewSamples_qrLinks_areRedacted() {
        val text = LogRedactor.redact("scan qr=redcode-im://u/AbCdEfGhIjKlMnOpQrStUv legacy redcode-im://user/42 web https://www.imchatly.com/u/Short1")
        listOf("AbCdEfGhIjKlMnOpQrStUv", "/42", "Short1").forEach { assertFalse("$it in $text", text.contains(it)) }
        assertTrue(text, text.contains("redcode-im://u/<redacted>"))
        assertTrue(text, text.contains("https://www.imchatly.com/u/:id"))
    }

    @Test
    fun reviewSamples_latamAndGroupedPhones_areRedacted() {
        val text = LogRedactor.redact("tel 5512345678 mx +52 55 1234 5678 cn 138 0013 8000 dash 55-1234-5678 us 555 123 4567 cn2 +86 138-0013-8000")
        listOf("5512345678", "1234 5678", "0013 8000", "55-1234-5678", "123 4567", "138-0013").forEach {
            assertFalse("$it in $text", text.contains(it))
        }
        assertEquals(6, Regex("<phone>").findAll(text).count())
    }

    @Test
    fun diagnosticsFields_survivePhoneAndTokenRules() {
        val text = "status_code=500 error_code=40306 bytes=2147483648 elapsed_ms=15342 at 2026-11-27 10:30:00 token_count=3 build 4020001"
        val redacted = LogRedactor.redact(text)
        assertTrue(redacted, redacted.contains("status_code=500"))
        assertTrue(redacted, redacted.contains("error_code=40306"))
        assertTrue(redacted, redacted.contains("bytes=2147483648"))
        assertTrue(redacted, redacted.contains("2026-11-27 10:30:00"))
        assertTrue(redacted, redacted.contains("token_count=3"))
    }

    @Test
    fun longMessage_isTruncated() {
        val text = LogRedactor.redact("x".repeat(5000))
        assertEquals(LogRedactor.MAX_MESSAGE_LENGTH + "…(truncated)".length, text.length)
    }
}
