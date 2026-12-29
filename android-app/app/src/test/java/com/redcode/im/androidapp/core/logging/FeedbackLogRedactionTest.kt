package com.redcode.im.androidapp.core.logging

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 019 FR-032：反馈诊断日志上传前脱敏（令牌、消息正文、手机号）与 5 MB 截断。 */
class FeedbackLogRedactionTest {
    private val jwt = "eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0NTY3ODkwIn0.c2lnbmF0dXJl"

    @Test
    fun tokens_areRemoved() {
        val text =
            LogRedactor.redactForUpload(
                "Authorization: Bearer abcDEF123.xyz\n" +
                    "refresh access_token=sekret-1 refresh_token=\"rt-secret-2\"\n" +
                    "{\"access_token\":\"aaa111\",\"refresh_token\":\"bbb222\"}\n" +
                    "raw $jwt\n" +
                    "opaque rt_0123456789abcdefABCDEF",
            )
        listOf("abcDEF123", "sekret-1", "rt-secret-2", "aaa111", "bbb222", "eyJ", "rt_0123456789abcdef").forEach {
            assertFalse("$it in $text", text.contains(it))
        }
        assertTrue(text.contains("<jwt>"))
    }

    @Test
    fun messageContent_isRemoved() {
        val text =
            LogRedactor.redactForUpload(
                "send failed content=\"hola, ¿cómo estás?\" room=1\n" +
                    "{\"text\":\"secreto \\\"citado\\\" aquí\",\"type\":\"text\"}\n" +
                    "draft: guardado body=privado caption='foto de mi casa'",
            )
        listOf("hola", "cómo", "secreto", "citado", "guardado", "privado", "foto de mi casa").forEach {
            assertFalse("$it in $text", text.contains(it))
        }
        assertTrue(text, text.contains("content=<content>"))
        // 非正文字段保留，便于排查。
        assertTrue(text, text.contains("room=1"))
        assertTrue(text, text.contains("\"type\":\"text\""))
    }

    /** 019 T045：不带引号的正文值整段替换（复核样例 `content=hello world`）。 */
    @Test
    fun unquotedContent_isRemovedUntilNextKey() {
        val text =
            LogRedactor.redactForUpload(
                "send content=hello world from mexico room=1 status=ok\n" +
                    "preview: hola mundo entero\n" +
                    "text=secreto, type=text",
            )
        listOf("hello", "world", "mexico", "hola", "entero", "secreto").forEach { assertFalse("$it in $text", text.contains(it)) }
        assertTrue(text, text.contains("content=<content> room=1 status=ok"))
        assertTrue(text, text.contains("type=text"))
    }

    @Test
    fun phoneNumbers_areRemoved() {
        val text =
            LogRedactor.redactForUpload(
                "login account=13812345678 user phone=5512345678 mobile: \"+52 55 1234 5678\"\n" +
                    "search 13912345678 / +5215512345678 username=5215512345678",
            )
        listOf("13812345678", "5512345678", "1234 5678", "13912345678", "5215512345678").forEach {
            assertFalse("$it in $text", text.contains(it))
        }
        assertTrue(text.contains("<phone>"))
    }

    @Test
    fun ordinaryDiagnostics_areKept() {
        val line = "ws closed closeCode=1006 elapsed_ms=15342 bytes=10485760 build=402 room=0f8fad5b-d9cb-469f-a165-70867728950e"
        assertEquals(line, LogRedactor.redactForUpload(line))
        assertEquals("account=chen_dev", LogRedactor.redactForUpload("account=chen_dev"))
    }

    @Test
    fun pack_keepsHeaderAndNewestTailWhenOverLimit() {
        val header = "Chatly android diagnostic logs\napp_version: 4.2.0"
        val old = (1..200).joinToString("\n") { "old line $it" } + "\n"
        val new = (1..50).joinToString("\n") { "new line $it" } + "\n"
        val full = String(FeedbackLogPackager.pack(header, listOf(old, new), maxBytes = 100_000), Charsets.UTF_8)
        assertTrue(full.startsWith(header))
        assertTrue(full.contains("old line 1\n"))
        assertFalse(full.contains(FeedbackLogPackager.TRUNCATED_MARKER))

        val limit = 900
        val bytes = FeedbackLogPackager.pack(header, listOf(old, new), maxBytes = limit)
        val text = String(bytes, Charsets.UTF_8)
        assertTrue(bytes.size <= limit)
        assertTrue(text.startsWith(header))
        assertTrue(text.contains(FeedbackLogPackager.TRUNCATED_MARKER))
        assertTrue(text.contains("new line 50"))
        assertFalse(text.contains("old line 1\n"))
        // 截断按行对齐：标记之后的第一行是完整的一行。
        val afterMarker = text.substringAfter(FeedbackLogPackager.TRUNCATED_MARKER + "\n")
        assertTrue(afterMarker.lineSequence().first(), afterMarker.lineSequence().first().matches(Regex("(old|new) line \\d+")))
    }

    @Test
    fun pack_redactsChunksAndHeader() {
        val bytes = FeedbackLogPackager.pack("account=13812345678", listOf("token=abc content=hola\n"))
        val text = String(bytes, Charsets.UTF_8)
        assertFalse(text.contains("13812345678"))
        assertFalse(text.contains("abc"))
        assertFalse(text.contains("hola"))
    }

    @Test
    fun tailAlignedToLine_doesNotSplitUtf8() {
        val bytes = "línea uno\nlínea dos ñ\n".toByteArray(Charsets.UTF_8)
        val tail = FeedbackLogPackager.tailAlignedToLine(bytes, 15)
        assertEquals("línea dos ñ\n", String(tail, Charsets.UTF_8))
    }
}
