package com.redcode.im.androidapp.feature.chat.v4

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatMessageQuote
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessageLinkPreview
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.MessageSticker
import com.redcode.im.androidapp.core.model.StickerItem
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.core.model.redCodeBuiltInEmoji
import java.time.Instant
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class V4ComposerModelsTest {
    private val packId = "0b8a3c1e-7d2f-4c55-9a61-3f0e2d1c4b5a"
    private val itemId = "9f1e2d3c-4b5a-4c69-8d7e-6f5a4b3c2d1e"

    private fun message(
        text: String = "",
        parts: List<MessagePart> = emptyList(),
        quote: ChatMessageQuote? = null,
        deleted: Boolean = false,
    ) = ChatMessage(
        id = "m1",
        roomId = "room-1",
        senderId = "u1",
        senderName = "Ana",
        text = text,
        status = MessageStatus.Sent,
        createdAt = Instant.parse("2026-11-20T10:00:00Z"),
        isDeleted = deleted,
        quotedMessage = quote,
        parts = parts,
        messageType = if (parts.any { it.type == MessagePartType.Image }) "image" else "text",
    )

    private fun stickerPart(sticker: MessageSticker? = MessageSticker(packId, itemId)) =
        MessagePart(
            position = 0,
            type = MessagePartType.Image,
            attachment = MessageAttachment(key = "messages/room-1/s.webp", mime = "image/webp"),
            rawType = "image",
            sticker = sticker,
        )

    // region 表情目录与大表情

    @Test
    fun catalogPanelMatchesV3EmojiOrderAndAddsReactionOnlyEmoji() {
        assertEquals(redCodeBuiltInEmoji, V4EmojiCatalog.panel.map { it.char })
        assertEquals(73, V4EmojiCatalog.all.size)
        assertFalse(V4EmojiCatalog.asset("😮")!!.panel)
        // 键盘输入的 ❤（无 FE0F）与面板的 ❤️ 命中同一个资产。
        assertEquals(V4EmojiCatalog.asset("❤️"), V4EmojiCatalog.asset("❤"))
        assertNull(V4EmojiCatalog.asset("🦄"))
        assertEquals(V4EmojiCatalog.panel.size, V4EmojiCatalog.sections.sumOf { it.second.size })
    }

    @Test
    fun bigEmojiAcceptsOneToThreePanelEmojiIgnoringWhitespaceAndVariationSelector() {
        assertEquals(listOf("😂"), V4EmojiCatalog.bigEmoji("😂")!!.map { it.char })
        assertEquals(listOf("👍", "👍", "👍"), V4EmojiCatalog.bigEmoji("👍👍👍")!!.map { it.char })
        assertEquals(listOf("👍", "🎉"), V4EmojiCatalog.bigEmoji(" 👍 \n🎉 ")!!.map { it.char })
        assertEquals(listOf("❤️"), V4EmojiCatalog.bigEmoji("❤")!!.map { it.char })
        assertEquals(listOf("✌️", "⚠️"), V4EmojiCatalog.bigEmoji("✌⚠️")!!.map { it.char })
    }

    @Test
    fun bigEmojiRejectsTextTooManyAndNonPanelEmoji() {
        assertNull(V4EmojiCatalog.bigEmoji(""))
        assertNull(V4EmojiCatalog.bigEmoji("   "))
        assertNull(V4EmojiCatalog.bigEmoji("👍👍👍👍"))
        assertNull(V4EmojiCatalog.bigEmoji("hola 😂"))
        assertNull(V4EmojiCatalog.bigEmoji("😂!"))
        assertNull(V4EmojiCatalog.bigEmoji("😮"))
        assertNull(V4EmojiCatalog.bigEmoji("🦄"))
    }

    @Test
    fun bigEmojiSizesFollowPrototype() {
        assertEquals(120, V4EmojiCatalog.bigEmojiSizeDp(1))
        assertEquals(88, V4EmojiCatalog.bigEmojiSizeDp(2))
        assertEquals(72, V4EmojiCatalog.bigEmojiSizeDp(3))
    }

    @Test
    fun bigEmojiMessageRequiresPlainTextWithoutQuoteOrAttachment() {
        assertEquals(1, v4BigEmojiOf(message("🔥"))?.size)
        assertEquals(1, v4BigEmojiOf(message("🔥", parts = listOf(MessagePart(0, MessagePartType.Text, text = "🔥"))))?.size)
        assertNull(v4BigEmojiOf(message("🔥", quote = ChatMessageQuote("q", "room-1", "u2", "Bob", "hola"))))
        assertNull(v4BigEmojiOf(message("🔥", deleted = true)))
        assertNull(v4BigEmojiOf(message("🔥", parts = listOf(stickerPart(sticker = null)))))
        assertEquals(V4BubbleKind.BigEmoji, v4BubbleKind(message("😂😂"), pollsAvailable = false))
        assertEquals(V4BubbleKind.Text, v4BubbleKind(message("😂 ok"), pollsAvailable = false))
    }

    @Test
    fun recentsMoveUsedToFrontDedupeAndCap() {
        assertEquals(listOf("👍"), v4UpdateRecents(emptyList(), "👍"))
        assertEquals(listOf("🔥", "👍", "😂"), v4UpdateRecents(listOf("👍", "🔥", "😂"), "🔥"))
        assertEquals(8, v4UpdateRecents((1..8).map { "e$it" }, "new").size)
        assertEquals("new", v4UpdateRecents((1..8).map { "e$it" }, "new").first())
    }

    @Test
    fun displayedRecentsFallBackToDefaultsAndDropUnknown() {
        assertEquals(V4EmojiCatalog.defaultRecents, v4DisplayedRecentEmoji(emptyList()).map { it.char })
        assertEquals(listOf("🔥"), v4DisplayedRecentEmoji(listOf("🦄", "🔥", "🔥")).map { it.char })
    }

    @Test
    fun recentStickersResolveAgainstCurrentPacksAndSkipRemoved() {
        val item = StickerItem(id = itemId, label = "ok")
        val pack = StickerPack(id = packId, name = "Pack", items = listOf(item))
        val keys = listOf(v4StickerKey(packId, itemId), v4StickerKey("gone", itemId), "broken")
        assertEquals(listOf(pack to item), v4RecentStickers(keys, listOf(pack)))
    }

    // endregion

    // region 贴纸

    @Test
    fun stickerMessageIsBubblelessOnlyForSingleStickerImageWithoutCaption() {
        assertTrue(v4IsStickerMessage(message("[Sticker]", parts = listOf(stickerPart()))))
        assertTrue(v4IsStickerMessage(message("", parts = listOf(stickerPart()))))
        assertEquals(V4BubbleKind.Sticker, v4BubbleKind(message("[Sticker]", parts = listOf(stickerPart())), pollsAvailable = false))
        // 没有贴纸标识（v3 发的贴纸 / 普通图片）：按图片气泡。
        assertFalse(v4IsStickerMessage(message("[图片]", parts = listOf(stickerPart(sticker = null)))))
        assertEquals(V4BubbleKind.Media, v4BubbleKind(message("[图片]", parts = listOf(stickerPart(sticker = null))), pollsAvailable = false))
        // 带说明文字或多个附件：不是贴纸消息。
        assertFalse(v4IsStickerMessage(message("mira", parts = listOf(stickerPart()))))
        assertFalse(v4IsStickerMessage(message("", parts = listOf(stickerPart(), stickerPart(sticker = null).copy(position = 1)))))
        assertFalse(v4IsStickerMessage(message("[Sticker]", parts = listOf(stickerPart()), deleted = true)))
    }

    // endregion

    // region 链接预览

    @Test
    fun firstLinkDetectsHttpAndWwwAndIgnoresPlainText() {
        assertEquals("https://example.com/a?b=1", v4FirstLink("mira https://example.com/a?b=1 y www.otro.mx"))
        assertEquals("https://www.otro.mx", v4FirstLink("ve a www.otro.mx."))
        assertNull(v4FirstLink("sin enlaces, solo correo ana@example.com"))
        assertNull(v4FirstLink(""))
    }

    @Test
    fun draftTransitionsRequestOnlyWhenLinkChangesAndRespectSwitches() {
        val (loading, request) = v4NextLinkPreviewDraft(V4LinkPreviewDraft.None, "hola https://a.mx", enabled = true, serverSupported = true)
        assertEquals(V4LinkPreviewDraft.Loading("https://a.mx"), loading)
        assertTrue(request)
        // 同一网址继续输入：不重复请求，保持原状态（含已关闭）。
        val dismissed = V4LinkPreviewDraft.Dismissed("https://a.mx")
        assertEquals(dismissed to false, v4NextLinkPreviewDraft(dismissed, "hola https://a.mx que tal", enabled = true, serverSupported = true))
        val empty = V4LinkPreviewDraft.Empty("https://a.mx")
        assertEquals(empty to false, v4NextLinkPreviewDraft(empty, "https://a.mx", enabled = true, serverSupported = true))
        // 换网址：重新请求。
        assertEquals(V4LinkPreviewDraft.Loading("https://b.mx") to true, v4NextLinkPreviewDraft(dismissed, "https://b.mx", enabled = true, serverSupported = true))
        // 删掉链接、偏好关闭、服务端不支持（v3 404）：不显示也不请求。
        assertEquals(V4LinkPreviewDraft.None to false, v4NextLinkPreviewDraft(loading, "hola", enabled = true, serverSupported = true))
        assertEquals(V4LinkPreviewDraft.None to false, v4NextLinkPreviewDraft(V4LinkPreviewDraft.None, "https://a.mx", enabled = false, serverSupported = true))
        assertEquals(V4LinkPreviewDraft.None to false, v4NextLinkPreviewDraft(V4LinkPreviewDraft.None, "https://a.mx", enabled = true, serverSupported = false))
    }

    @Test
    fun tokenIsSentOnlyForReadyDraftWhoseUrlIsStillInText() {
        val ready = V4LinkPreviewDraft.Ready("https://a.mx", MessageLinkPreview(url = "https://a.mx", title = "A"), "tok")
        assertEquals(ready, v4LinkPreviewTokenForSend(ready, "mira https://a.mx"))
        assertNull(v4LinkPreviewTokenForSend(ready, "mira https://b.mx"))
        assertNull(v4LinkPreviewTokenForSend(ready, "ya no hay enlace"))
        assertNull(v4LinkPreviewTokenForSend(V4LinkPreviewDraft.Dismissed("https://a.mx"), "https://a.mx"))
        assertNull(v4LinkPreviewTokenForSend(V4LinkPreviewDraft.Loading("https://a.mx"), "https://a.mx"))
    }

    @Test
    fun cardShowsOnlyWithContentAndWhenDisplayEnabled() {
        val full = MessageLinkPreview(url = "https://a.mx", title = "Título")
        assertTrue(v4ShowLinkPreviewCard(full, displayEnabled = true))
        assertFalse(v4ShowLinkPreviewCard(full, displayEnabled = false))
        assertFalse(v4ShowLinkPreviewCard(null, displayEnabled = true))
        assertFalse(v4ShowLinkPreviewCard(MessageLinkPreview(url = "https://a.mx", siteName = "A"), displayEnabled = true))
        assertTrue(v4ShowLinkPreviewCard(MessageLinkPreview(url = "https://a.mx", description = "solo descripción"), displayEnabled = true))
    }

    @Test
    fun cardFieldDefaultsAndImageLayout() {
        val bare = MessageLinkPreview(url = "https://www.example.com/x", title = "T")
        assertEquals("example.com", bare.displaySiteName)
        assertEquals("Sitio", bare.copy(siteName = "Sitio").displaySiteName)
        assertNull(MessageLinkPreview(url = "not a url", title = "T").displaySiteName)
        assertEquals(V4LinkPreviewImageLayout.None, v4LinkPreviewImageLayout(bare))
        val key = "link_previews/ab/" + "a".repeat(64) + ".jpg"
        assertEquals(V4LinkPreviewImageLayout.Large, v4LinkPreviewImageLayout(bare.copy(imageKey = key)))
        assertEquals(V4LinkPreviewImageLayout.Large, v4LinkPreviewImageLayout(bare.copy(imageKey = key, imageWidth = 800, imageHeight = 420)))
        assertEquals(V4LinkPreviewImageLayout.Thumbnail, v4LinkPreviewImageLayout(bare.copy(imageKey = key, imageWidth = 400, imageHeight = 400)))
        assertEquals(V4LinkPreviewImageLayout.Thumbnail, v4LinkPreviewImageLayout(bare.copy(draftImageUrl = "https://cdn/x.jpg", imageWidth = 200, imageHeight = 100)))
    }

    // endregion

    @Test
    fun recordingClockAndTooShortThreshold() {
        assertEquals("0:00,0", v4RecordingClock(0))
        assertEquals("0:03,4", v4RecordingClock(3_450))
        assertEquals("1:05,0", v4RecordingClock(65_000))
        assertTrue(v4VoiceTooShort(399))
        assertFalse(v4VoiceTooShort(400))
    }
}
