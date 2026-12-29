package com.redcode.im.androidapp.feature.share

import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

/** 011 T050 接收“分享到 Chatly”：文字合并、附件限量、会话过滤。 */
class SharePayloadTest {
    @Test
    fun mergeText_putsSubjectFirstUnlessAlreadyInBody() {
        assertEquals("Título\nhttps://a.b/c", SharePayload.mergeText(" https://a.b/c ", "Título"))
        assertEquals("Mira https://a.b/c", SharePayload.mergeText("Mira https://a.b/c", "https://a.b/c"))
        assertEquals("Solo asunto", SharePayload.mergeText(null, "Solo asunto"))
        assertNull(SharePayload.mergeText("  ", " "))
    }

    @Test
    fun limitStreams_deduplicatesAndCaps() {
        val streams = (1..15).map { "u$it" } + listOf("u1", "u2")
        val limited = SharePayload.limitStreams(streams)
        assertEquals(SharePayload.MAX_ITEMS, limited.size)
        assertEquals((1..10).map { "u$it" }, limited)
    }

    @Test
    fun targetFilter_matchesTitleAndSkipsDeletedPeers() {
        fun chat(id: String, title: String, deleted: Boolean = false) =
            ChatSummary(roomId = id, title = title, roomType = ChatRoomType.Direct, lastMessagePreview = "", peerDeleted = deleted)
        val chats = listOf(chat("1", "Grupo QA"), chat("2", "Bob"), chat("3", "Gone", deleted = true))
        assertEquals(listOf("1", "2"), ShareTargetFilter.filter(chats, "").map { it.roomId })
        assertEquals(listOf("1"), ShareTargetFilter.filter(chats, " qa ").map { it.roomId })
        assertEquals(emptyList<String>(), ShareTargetFilter.filter(chats, "gone").map { it.roomId })
    }
}
