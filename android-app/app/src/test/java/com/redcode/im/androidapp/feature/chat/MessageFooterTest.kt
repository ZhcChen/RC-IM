package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.model.MessageStatus
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class MessageFooterTest {
    @Test
    fun selfMessagesMapStatusToIcon() {
        assertEquals(MessageDeliveryIcon.Sending, messageDeliveryIcon(true, false, MessageStatus.Pending))
        assertEquals(MessageDeliveryIcon.Delivered, messageDeliveryIcon(true, false, MessageStatus.Sent))
        assertEquals(MessageDeliveryIcon.Failed, messageDeliveryIcon(true, false, MessageStatus.Failed))
        assertEquals(MessageDeliveryIcon.Interrupted, messageDeliveryIcon(true, false, MessageStatus.Interrupted))
    }

    @Test
    fun readByOthersShowsDoubleTickOnlyForOwnSentMessages() {
        assertEquals(MessageDeliveryIcon.Read, messageDeliveryIcon(true, false, MessageStatus.Sent, readByOthers = true))
        assertEquals(MessageDeliveryIcon.Delivered, messageDeliveryIcon(true, false, MessageStatus.Sent, readByOthers = false))
        // 本地发送态优先，他人消息与已删除消息不显示。
        assertEquals(MessageDeliveryIcon.Sending, messageDeliveryIcon(true, false, MessageStatus.Pending, readByOthers = true))
        assertEquals(MessageDeliveryIcon.Failed, messageDeliveryIcon(true, false, MessageStatus.Failed, readByOthers = true))
        assertEquals(MessageDeliveryIcon.None, messageDeliveryIcon(false, false, MessageStatus.Sent, readByOthers = true))
        assertEquals(MessageDeliveryIcon.None, messageDeliveryIcon(true, true, MessageStatus.Sent, readByOthers = true))
        assertEquals(com.redcode.im.androidapp.R.drawable.v4_ic_checks, messageDeliveryIconRes(MessageDeliveryIcon.Read))
        assertEquals(com.redcode.im.androidapp.R.drawable.v4_ic_check, messageDeliveryIconRes(MessageDeliveryIcon.Delivered))
        assertTrue(showsDeliveryIconInFooter(MessageDeliveryIcon.Read))
    }

    @Test
    fun incomingMessagesNeverShowSendingOrDelivered() {
        assertEquals(MessageDeliveryIcon.None, messageDeliveryIcon(false, false, MessageStatus.Sent))
        assertEquals(MessageDeliveryIcon.None, messageDeliveryIcon(false, false, MessageStatus.Pending))
    }

    @Test
    fun failureStatesStayVisibleEvenWhenSenderUnknown() {
        assertEquals(MessageDeliveryIcon.Failed, messageDeliveryIcon(false, false, MessageStatus.Failed))
        assertEquals(MessageDeliveryIcon.Interrupted, messageDeliveryIcon(false, false, MessageStatus.Interrupted))
    }

    @Test
    fun deletedMessagesShowNoStatus() {
        MessageStatus.entries.forEach { status ->
            assertEquals(MessageDeliveryIcon.None, messageDeliveryIcon(true, true, status))
        }
    }

    @Test
    fun everyStatusIconExceptNoneHasV4Drawable() {
        assertNull(messageDeliveryIconRes(MessageDeliveryIcon.None))
        MessageDeliveryIcon.entries.filter { it != MessageDeliveryIcon.None }.forEach {
            assertTrue("$it should map to a drawable", messageDeliveryIconRes(it) != null)
        }
    }

    @Test
    fun footerShowsOnlySendingAndDeliveredIcons_failuresUseTheRetryButtonOutsideTheBubble() {
        assertTrue(showsDeliveryIconInFooter(MessageDeliveryIcon.Sending))
        assertTrue(showsDeliveryIconInFooter(MessageDeliveryIcon.Delivered))
        assertFalse(showsDeliveryIconInFooter(MessageDeliveryIcon.Failed))
        assertFalse(showsDeliveryIconInFooter(MessageDeliveryIcon.Interrupted))
        assertFalse(showsDeliveryIconInFooter(MessageDeliveryIcon.None))
    }

    @Test
    fun footerStaysOutsideBubbleForDeletedAndPollCards() {
        assertTrue(isMessageFooterInsideBubble(isDeleted = false, rendersPollCard = false))
        assertFalse(isMessageFooterInsideBubble(isDeleted = true, rendersPollCard = false))
        assertFalse(isMessageFooterInsideBubble(isDeleted = false, rendersPollCard = true))
        assertFalse(isMessageFooterInsideBubble(isDeleted = true, rendersPollCard = true))
    }
}
