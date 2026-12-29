package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.FavoriteMessage
import java.time.Instant
import java.time.ZoneOffset
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class V4FavoritesModelsTest {
    private val utc = ZoneOffset.UTC
    private val now = Instant.parse("2026-11-20T10:00:00Z")

    private fun favorite(id: String, type: String = "text", content: String = "hi", room: String = "r1", at: Instant = now) =
        FavoriteMessage(messageId = id, roomId = room, senderId = "u", content = content, messageType = type, messageCreatedAt = at, favoritedAt = at)

    @Test
    fun phaseKeepsV3Order() {
        assertEquals(V4FavoritesPhase.Loading, v4FavoritesPhase(FavoritesUiState(isLoading = true)))
        assertEquals(V4FavoritesPhase.Error, v4FavoritesPhase(FavoritesUiState(errorMessage = "x", favorites = listOf(favorite("a")))))
        assertEquals(V4FavoritesPhase.Empty, v4FavoritesPhase(FavoritesUiState()))
        assertEquals(V4FavoritesPhase.Content, v4FavoritesPhase(FavoritesUiState(isLoading = true, favorites = listOf(favorite("a")))))
    }

    @Test
    fun typeIconsAndLabelsCoverEveryV3Type() {
        val icons = mapOf(
            "file" to R.drawable.v4_ic_file,
            "link" to R.drawable.v4_ic_link,
            "image" to R.drawable.v4_ic_image,
            "audio" to R.drawable.v4_ic_mic,
            "video" to R.drawable.v4_ic_video,
            "contact_card" to R.drawable.v4_ic_user,
            "contact" to R.drawable.v4_ic_user,
            "text" to R.drawable.v4_ic_bookmark,
            "poll" to R.drawable.v4_ic_bookmark,
        )
        icons.forEach { (type, icon) -> assertEquals(type, icon, v4FavoriteTypeIcon(type)) }
        assertEquals(R.string.g1_type_text, v4FavoriteTypeLabel("text"))
        assertEquals(R.string.file, v4FavoriteTypeLabel("file"))
        assertEquals(R.string.g1_type_link, v4FavoriteTypeLabel("link"))
        assertEquals(R.string.image, v4FavoriteTypeLabel("image"))
        assertEquals(R.string.voice, v4FavoriteTypeLabel("audio"))
        assertEquals(R.string.g1_type_video, v4FavoriteTypeLabel("video"))
        assertEquals(R.string.g1_type_contact_card, v4FavoriteTypeLabel("contact"))
        assertEquals(R.string.g1_type_message, v4FavoriteTypeLabel("poll"))
    }

    @Test
    fun timeIsTodayYesterdayOrDate() {
        assertEquals(V4FavoriteTime.Today("09:30"), v4FavoriteTime(Instant.parse("2026-11-20T09:30:00Z"), now, utc))
        assertEquals(V4FavoriteTime.Yesterday("23:05"), v4FavoriteTime(Instant.parse("2026-11-19T23:05:00Z"), now, utc))
        assertEquals(V4FavoriteTime.Date("11-18 08:00"), v4FavoriteTime(Instant.parse("2026-11-18T08:00:00Z"), now, utc))
    }

    @Test
    fun rowsResolveChatTitleDeletedPreviewAndRemovingState() {
        val chats = listOf(
            ChatSummary(roomId = "r1", title = "Pedro", roomType = ChatRoomType.Direct, lastMessagePreview = "", updatedAt = now),
            ChatSummary(roomId = "r2", title = " ", roomType = ChatRoomType.Group, lastMessagePreview = "", updatedAt = now),
        )
        val state = FavoritesUiState(
            favorites = listOf(favorite("a", type = "image"), favorite("b", content = "", room = "r2"), favorite("c", room = "r9")),
            removingIds = setOf("b"),
        )
        val rows = v4FavoriteRows(state, chats, now, utc)
        assertEquals(listOf("a", "b", "c"), rows.map { it.favorite.messageId })
        assertEquals("Pedro", rows[0].title)
        assertEquals(R.drawable.v4_ic_image, rows[0].icon)
        assertEquals(R.string.image, rows[0].typeLabel)
        assertEquals("hi", rows[0].preview)
        assertFalse(rows[0].removing)
        assertNull(rows[1].title)
        assertNull(rows[1].preview)
        assertTrue(rows[1].removing)
        assertNull(rows[2].title)
        assertEquals(R.string.unfavorite, v4FavoriteRemoveLabel(false))
        assertEquals(R.string.processing, v4FavoriteRemoveLabel(true))
    }
}
