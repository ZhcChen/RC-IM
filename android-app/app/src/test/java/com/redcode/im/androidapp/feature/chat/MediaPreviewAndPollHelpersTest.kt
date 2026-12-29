package com.redcode.im.androidapp.feature.chat

import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.unit.IntSize
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.data.polls.PollInfo
import com.redcode.im.androidapp.data.polls.PollOption
import com.redcode.im.androidapp.data.polls.PollSnapshot
import com.redcode.im.androidapp.network.NetworkFailure
import java.io.IOException
import java.time.Instant
import java.time.ZoneId
import kotlinx.serialization.SerializationException
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class MediaPreviewAndPollHelpersTest {
    @Test
    fun playbackTime_formatsMinutesAndHours() {
        assertEquals("00:00", formatPlaybackTime(-5))
        assertEquals("00:10", formatPlaybackTime(10_400))
        assertEquals("00:28", formatPlaybackTime(28_000))
        assertEquals("1:01:05", formatPlaybackTime(3_665_000))
    }

    @Test
    fun previewDate_usesFixedNumericFormat() {
        val instant = Instant.parse("2026-11-05T02:03:00Z")
        assertEquals("2026/11/05 10:03", formatPreviewDate(instant, ZoneId.of("Asia/Shanghai")))
    }

    @Test
    fun findPreviewMessage_matchesAttachmentKeyOrReturnsNull() {
        val withMedia = message("m1", attachmentKey = "k1")
        val other = message("m2", attachmentKey = "k2")
        assertEquals("m2", findPreviewMessage(listOf(withMedia, other), "k2")?.id)
        assertNull(findPreviewMessage(listOf(withMedia, other), "missing"))
    }

    @Test
    fun clampPan_limitsTravelToScaledOverflow() {
        val viewport = IntSize(1000, 2000)
        assertEquals(0f, maxPanOffset(1000f, 1f), 0f)
        assertEquals(500f, maxPanOffset(1000f, 2f), 0f)
        assertEquals(Offset(500f, -1000f), clampPan(Offset(900f, -5000f), viewport, 2f))
        assertEquals(Offset.Zero, clampPan(Offset(30f, 30f), viewport, 1f))
    }

    @Test
    fun pollPercent_roundsAndGuardsZeroTotal() {
        assertEquals(0, pollPercent(3, 0))
        assertEquals(67, pollPercent(2, 3))
        assertEquals(33, pollPercent(1, 3))
        assertEquals(100, pollPercent(5, 5))
    }

    @Test
    fun pollTotalVotes_sumsOptions() {
        val snapshot =
            PollSnapshot(
                PollInfo("p", "r", "u", "Q", multiple = false),
                listOf(PollOption("a", "A", 0, 2), PollOption("b", "B", 1, 1)),
            )
        assertEquals(3L, pollTotalVotes(snapshot))
    }

    @Test
    fun pollCreationUncertain_onlyForAmbiguousFailures() {
        assertTrue(isPollCreationUncertain(IOException("reset")))
        assertTrue(isPollCreationUncertain(SerializationException("bad body")))
        assertTrue(isPollCreationUncertain(NetworkFailure(statusCode = null, message = "offline")))
        assertTrue(isPollCreationUncertain(NetworkFailure(statusCode = 408, message = "timeout")))
        assertTrue(isPollCreationUncertain(NetworkFailure(statusCode = 503, message = "down")))
        assertFalse(isPollCreationUncertain(NetworkFailure(statusCode = 400, message = "bad")))
        assertFalse(isPollCreationUncertain(IllegalStateException("当前消息模式不支持投票")))
    }

    private fun message(id: String, attachmentKey: String) =
        ChatMessage(
            id = id,
            roomId = "r",
            senderId = "u",
            senderName = "李琳",
            text = "",
            status = MessageStatus.Sent,
            createdAt = Instant.parse("2026-11-05T02:03:00Z"),
            parts = listOf(MessagePart(0, MessagePartType.Image, attachment = MessageAttachment(key = attachmentKey))),
        )
}
