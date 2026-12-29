package com.redcode.im.androidapp.feature.chat

import java.io.File
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 直接读取仓库唯一规则源 `config/client/text-entities.json`（不复制到测试资源，规则改动后本测试自动跟随），
 * 逐条比对全部 cases。
 */
class TextEntityDetectorTest {
    private val spec: JsonObject by lazy {
        val file =
            listOf(File("../../config/client/text-entities.json"), File("../config/client/text-entities.json"))
                .firstOrNull { it.isFile }
                ?: error("config/client/text-entities.json not found from ${File(".").absolutePath}")
        Json.parseToJsonElement(file.readText()).jsonObject
    }

    @Test
    fun allSharedCasesMatchReference() {
        val cases = spec.getValue("cases").jsonArray
        assertTrue("expected shared cases", cases.size >= 19)
        val failures =
            cases.mapNotNull { raw ->
                val case = raw.jsonObject
                val text = case.getValue("text").jsonPrimitive.content
                val expected =
                    case.getValue("expect").jsonArray.map { pair ->
                        val items = pair.jsonArray
                        items[0].jsonPrimitive.content to items[1].jsonPrimitive.content
                    }
                val actual = TextEntityDetector.detect(text).map { it.type.wireName to it.text }
                if (actual == expected) null else "\"$text\"\n  expected $expected\n  actual   $actual"
            }
        assertTrue("mismatched cases:\n" + failures.joinToString("\n"), failures.isEmpty())
    }

    @Test
    fun rangesPointIntoSourceText() {
        val text = "Web: https://a.com y correo b@c.mx, tel +52 1 55 1234 5678"
        TextEntityDetector.detect(text).forEach { entity ->
            assertEquals(entity.text, text.substring(entity.start, entity.end))
        }
    }

    @Test
    fun urisForEachType() {
        val samples = listOf("Entra a www.67mall.com.", "Escríbeme a soporte@67mall.com", "Llama al +52 55 1234 5678", "Tarjeta 4111 1111 1111 1111")
        assertEquals(
            listOf("https://www.67mall.com", "mailto:soporte@67mall.com", "tel:+525512345678", null),
            samples.map { TextEntityDetector.detect(it).single().uri },
        )
        assertEquals("https://example.com/x", TextEntityDetector.detect("https://example.com/x").single().uri)
    }

    @Test
    fun adjacentNumbersFollowReferenceScanOrder() {
        // 与 text-entities.reference.py 输出一致：卡号扫描先吞掉跨号码的 16 位（不过 Luhn），手机号按本地格式命中。
        val actual =
            TextEntityDetector.detect("www.67mall.com soporte@67mall.com +52 55 1234 5678 4111 1111 1111 1111")
                .map { it.type.wireName to it.text }
        assertEquals(
            listOf("url" to "www.67mall.com", "email" to "soporte@67mall.com", "phone" to "52 55 1234 5678"),
            actual,
        )
    }

    @Test
    fun luhnAndTrimHelpers() {
        assertTrue(TextEntityDetector.luhn("4111111111111111"))
        assertFalse(TextEntityDetector.luhn("4111111111111112"))
        assertEquals("https://example.com/a_(b)", TextEntityDetector.trimUrl("https://example.com/a_(b))"))
        assertEquals("www.67mall.com", TextEntityDetector.trimUrl("www.67mall.com."))
    }

    @Test
    fun emptyAndPlainText() {
        assertTrue(TextEntityDetector.detect("").isEmpty())
        assertTrue(TextEntityDetector.detect("hola, ¿cómo estás?").isEmpty())
        assertNull(TextEntityDetector.detect("abcwww.example.com").firstOrNull { it.type == TextEntityType.Url })
    }
}
