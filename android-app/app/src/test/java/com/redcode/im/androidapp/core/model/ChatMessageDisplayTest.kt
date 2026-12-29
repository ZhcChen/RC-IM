package com.redcode.im.androidapp.core.model

import java.time.Instant
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Test

class ChatMessageDisplayTest {
    private val attachment =
        MessageAttachment(
            key = "messages/room-a/images/a.png",
            name = "a.png",
            mime = "image/png",
        )

    private fun message(text: String, parts: List<MessagePart>): ChatMessage =
        ChatMessage(
            id = "m-1",
            roomId = "room-a",
            senderId = "user-a",
            senderName = "Alice",
            text = text,
            status = MessageStatus.Sent,
            createdAt = Instant.EPOCH,
            parts = parts,
        )

    @Test
    fun visibleTextHidesLegacyAttachmentPlaceholders() {
        val imagePart = MessagePart(position = 0, type = MessagePartType.Image, attachment = attachment)
        assertEquals("", message("[图片]", listOf(imagePart)).visibleText())
        assertEquals("caption", message("caption [图片]", listOf(imagePart)).visibleText())
        assertEquals("caption", message("caption", listOf(imagePart)).visibleText())
    }

    @Test
    fun visibleTextKeepsPlainTextMessages() {
        assertEquals("hello", message("hello", emptyList()).visibleText())
        assertEquals("[图片]", message("[图片]", emptyList()).visibleText())
    }

    @Test
    fun summaryPreviewFallsBackToAttachmentLabels() {
        val imagePart = MessagePart(position = 0, type = MessagePartType.Image, attachment = attachment)
        val filePart =
            MessagePart(
                position = 1,
                type = MessagePartType.File,
                attachment = attachment.copy(key = "messages/room-a/files/a.zip"),
            )
        assertEquals("[图片] [文件]", message("", listOf(imagePart, filePart)).summaryPreview())
        assertEquals("caption", message("caption", listOf(imagePart)).summaryPreview())
    }

    @Test
    fun visibleTextLocalizesPlaceholderWhenMediaTypeButNoAttachmentParts() {
        // 单测的 AppText 解析为简体中文，“[图片]”本地化后字面相同，无法区分；用 `[Sticker]` -> 本地化文案验证替换确实发生。
        val sticker = AppText.string(R.string.v4_preview_sticker)
        assertNotEquals("[Sticker]", sticker)
        assertEquals("hola $sticker", message("hola [Sticker]", emptyList()).copy(messageType = "mixed").visibleText())
        assertEquals("hola [Sticker]", message("hola [Sticker]", emptyList()).copy(messageType = "text").visibleText())
        val image = AppText.string(R.string.g3_preview_image)
        val mixed = message("你好 [图片]", emptyList()).copy(messageType = "mixed")
        assertEquals("你好 $image", mixed.visibleText())
        assertEquals(image, message("[图片]", emptyList()).copy(messageType = "image").visibleText())
        val noAttachmentPart = MessagePart(position = 0, type = MessagePartType.Image, attachment = null)
        assertEquals("你好 $image", message("你好 [图片]", listOf(noAttachmentPart)).visibleText())
        // 纯文本消息（用户自己输入的方括号）不受影响
        assertEquals("[图片]", message("[图片]", emptyList()).copy(messageType = "text").visibleText())
    }
}
