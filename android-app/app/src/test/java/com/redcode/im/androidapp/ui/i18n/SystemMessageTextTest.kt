package com.redcode.im.androidapp.ui.i18n

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.isSystemNotice
import com.redcode.im.androidapp.core.model.summaryPreview
import com.redcode.im.androidapp.core.model.visibleText
import com.redcode.im.androidapp.core.model.withoutAttachmentPlaceholders
import java.io.File
import java.time.Instant
import javax.xml.parsers.DocumentBuilderFactory
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 单测里 AppText 按简体中文资源解析，映射结果与服务端原文一致；其它语言见资源占位符一致性用例。 */
class SystemMessageTextTest {
    private fun message(text: String) =
        ChatMessage("m1", "r1", "u1", "A", text, MessageStatus.Sent, Instant.EPOCH)

    @Test
    fun friendAccepted_hit() {
        val raw = "你与 张三 已成为好友，开始聊天吧！"
        assertEquals("张三", friendAcceptedNoticeName(raw))
        assertEquals(raw, localizeSystemMessage(raw))
        assertTrue(message(raw).isSystemNotice)
        assertEquals(raw, message(raw).visibleText())
        assertEquals(raw, message(raw).summaryPreview())
        assertEquals(raw, raw.withoutAttachmentPlaceholders())
    }

    @Test
    fun quoteText_dropsAttachmentPlaceholdersButKeepsCaption() {
        assertEquals("I need to send a box like this", "I need to send a box like this [图片]".withoutAttachmentPlaceholders())
        assertEquals("caja", "caja [图片] [视频] [文件]".withoutAttachmentPlaceholders())
        assertEquals("", "[图片]".withoutAttachmentPlaceholders())
    }

    @Test
    fun friendAccepted_nameWithSpacesAndSpecialChars() {
        listOf("Ana María", "a b  c", "%1\$s \$1 {x}", "O'Brien <b>", "😀 test").forEach { name ->
            val raw = "你与 $name 已成为好友，开始聊天吧！"
            assertEquals(name, friendAcceptedNoticeName(raw))
            assertEquals(raw, localizeSystemMessage(raw))
        }
        assertEquals("张三", friendAcceptedNoticeName("  你与 张三 已成为好友，开始聊天吧！\n"))
    }

    @Test
    fun nonMatching_passThroughUnchanged() {
        listOf(
            "hello",
            "你与 已成为好友，开始聊天吧！",
            "你与 张三 已成为好友，开始聊天吧！ 谢谢",
            "前缀 你与 张三 已成为好友，开始聊天吧！",
            "你与张三已成为好友，开始聊天吧！",
            "",
        ).forEach { raw ->
            assertEquals(raw, localizeSystemMessage(raw))
            assertNull(friendAcceptedNoticeName(raw))
            assertFalse(isFriendAcceptedNotice(raw))
        }
        assertNull(localizeSystemMessage(null))
        assertFalse(message("你好").isSystemNotice)
    }

    @Test
    fun allLocales_haveSameSinglePlaceholder() {
        val root = listOf(File("src/main/res"), File("app/src/main/res")).first { it.isDirectory }
        val dirs = listOf("values", "values-zh-rCN", "values-es", "values-de", "values-fr", "values-hi", "values-ja", "values-ru")
        dirs.forEach { dir ->
            val nodes = DocumentBuilderFactory.newInstance().newDocumentBuilder()
                .parse(File(root, "$dir/strings.xml")).getElementsByTagName("string")
            val text = (0 until nodes.length).map { nodes.item(it) }
                .first { it.attributes.getNamedItem("name").nodeValue == "system_msg_friend_accepted" }.textContent
            assertEquals("$dir 占位符", 1, Regex("%1\\\$s").findAll(text).count())
            assertFalse("$dir 不应残留其它占位符", Regex("%(?!1\\\$s)\\S").containsMatchIn(text))
        }
    }
}
