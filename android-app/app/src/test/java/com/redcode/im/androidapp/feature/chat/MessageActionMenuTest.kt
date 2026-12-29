package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.feature.chat.MessageMenuAction.Copy
import com.redcode.im.androidapp.feature.chat.MessageMenuAction.Delete
import com.redcode.im.androidapp.feature.chat.MessageMenuAction.Edit
import com.redcode.im.androidapp.feature.chat.MessageMenuAction.Favorite
import com.redcode.im.androidapp.feature.chat.MessageMenuAction.Forward
import com.redcode.im.androidapp.feature.chat.MessageMenuAction.Pin
import com.redcode.im.androidapp.feature.chat.MessageMenuAction.Quote
import com.redcode.im.androidapp.feature.chat.MessageMenuAction.ReadDetails
import com.redcode.im.androidapp.feature.chat.MessageMenuAction.Recall
import com.redcode.im.androidapp.feature.chat.MessageMenuAction.Translate
import java.time.Instant
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class MessageActionMenuTest {
    private val me = "user-me"

    private fun message(
        senderId: String = me,
        text: String = "hola",
        status: MessageStatus = MessageStatus.Sent,
        isDeleted: Boolean = false,
        parts: List<MessagePart> = emptyList(),
    ) = ChatMessage(
        id = "m1",
        roomId = "r1",
        senderId = senderId,
        senderName = "S",
        text = text,
        status = status,
        createdAt = Instant.EPOCH,
        isDeleted = isDeleted,
        parts = parts,
    )

    private fun actions(
        message: ChatMessage,
        roomType: ChatRoomType = ChatRoomType.Group,
        canTranslate: Boolean = false,
        canPin: Boolean = false,
        canRecall: Boolean = false,
    ) = messageMenuActions(message, roomType, me, canTranslate, canPin, canRecall)

    @Test
    fun fullMenuFollowsUnifiedOrder() {
        assertEquals(
            listOf(Quote, Copy, Forward, Favorite, Translate, ReadDetails, Pin, Edit, Recall, Delete),
            actions(message(), canTranslate = true, canPin = true, canRecall = true),
        )
    }

    @Test
    fun copyShownForVisibleTextIncludingCaptions() {
        assertTrue(Copy in actions(message(text = "hola")))
        val image = MessagePart(0, MessagePartType.Image, attachment = MessageAttachment(key = "k/img.jpg"))
        // 附件占位摘要不算可复制文本；带说明文字时复制说明文字。
        assertNull(messageCopyText(message(text = "[图片]", parts = listOf(image))))
        assertFalse(Copy in actions(message(text = "[图片]", parts = listOf(image))))
        assertEquals("mira esto", messageCopyText(message(text = "[图片] mira esto", parts = listOf(image))))
        assertTrue(Copy in actions(message(text = "[图片] mira esto", parts = listOf(image))))
    }

    @Test
    fun copyHiddenForRecalledPollAndBlankMessages() {
        assertFalse(Copy in actions(message(isDeleted = true)))
        assertFalse(Copy in actions(message(text = "   ")))
        val poll = MessagePart(0, MessagePartType.Text, text = "Q", pollId = "poll-1")
        assertFalse(Copy in actions(message(text = "Q", parts = listOf(poll))))
    }

    @Test
    fun readDetailsOnlyForOwnSentGroupMessages() {
        assertTrue(ReadDetails in actions(message()))
        // 他人消息不显示
        assertFalse(ReadDetails in actions(message(senderId = "other")))
        // 私聊不显示
        assertFalse(ReadDetails in actions(message(), roomType = ChatRoomType.Direct))
        // 发送中 / 失败 / 中断 / 已撤回不显示
        listOf(MessageStatus.Pending, MessageStatus.Failed, MessageStatus.Interrupted).forEach { status ->
            assertFalse("status=$status", ReadDetails in actions(message(status = status)))
        }
        assertFalse(ReadDetails in actions(message(isDeleted = true)))
    }

    @Test
    fun othersMessageMenuKeepsCopyButNoOwnerActions() {
        assertEquals(
            listOf(Quote, Copy, Forward, Favorite),
            actions(message(senderId = "other")),
        )
    }
}
