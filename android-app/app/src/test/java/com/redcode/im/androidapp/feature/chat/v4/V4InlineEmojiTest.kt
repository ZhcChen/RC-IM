package com.redcode.im.androidapp.feature.chat.v4

import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.LinkAnnotation
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.withLink
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.em
import androidx.compose.ui.text.PlaceholderVerticalAlign
import org.junit.Assert.assertEquals
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test

class V4InlineEmojiTest {
    private fun chars(text: String) = v4InlineEmojiRuns(text).map { text.substring(it.start, it.end) }

    private fun clusters(text: String) = v4GraphemeClusters(text).map { text.substring(it.first, it.last + 1) }

    @Test
    fun plainTextHasNoRuns() {
        assertTrue(v4InlineEmojiRuns("").isEmpty())
        assertTrue(v4InlineEmojiRuns("Hola, ¿cómo estás? 你好 123").isEmpty())
    }

    @Test
    fun mixedTextFindsCatalogEmojiWithUtf16Offsets() {
        val text = "Hola 😂 amigo👍!"
        val runs = v4InlineEmojiRuns(text)
        assertEquals(listOf("😂", "👍"), runs.map { text.substring(it.start, it.end) })
        assertEquals(5, runs[0].start)
        assertEquals(7, runs[0].end)
        assertEquals("1f602", runs[0].asset.codepoint)
        assertEquals("1f44d", runs[1].asset.codepoint)
    }

    @Test
    fun adjacentEmojiAreSeparateRuns() {
        assertEquals(listOf("🔥", "🔥", "🎉"), chars("🔥🔥🎉"))
    }

    @Test
    fun variationSelectorIsOptionalAndKeptInsideTheRun() {
        // 面板里存的是 ❤️（带 FE0F），键盘可能输入不带 FE0F 的 ❤；两种都替换，FE0F 归入同一段。
        assertEquals(listOf("❤️"), chars("te quiero ❤️"))
        assertEquals(listOf("❤"), chars("te quiero ❤"))
        assertEquals(listOf("✌️", "☕"), chars("✌️☕"))
        // FE0E（文本样式）同样附着在前一字符上，整簇不等于集合项时不替换。
        assertTrue(chars("❤︎").isEmpty())
    }

    @Test
    fun skinToneModifiersStayAsSystemGlyphs() {
        assertEquals(listOf("👍🏽"), clusters("👍🏽"))
        assertTrue(chars("👍🏽 ok").isEmpty())
        assertEquals(listOf("👍"), chars("👍🏽👍"))
    }

    @Test
    fun zwjSequencesStayAsSystemGlyphs() {
        // 🤦 与 🔥 在集合内，但 ZWJ 组合后是另一个表情，不能拆开替换。
        assertEquals(listOf("🤦‍♂️"), clusters("🤦‍♂️"))
        assertTrue(chars("🤦‍♂️").isEmpty())
        assertTrue(chars("❤️‍🔥").isEmpty())
        assertTrue(chars("👨‍👩‍👧‍👦").isEmpty())
        assertEquals(listOf("🤦"), chars("🤦\u200D♀️ y 🤦"))
    }

    @Test
    fun flagsKeycapsAndTagsAreSingleClusters() {
        assertEquals(listOf("🇲🇽", "🇨🇳"), clusters("🇲🇽🇨🇳"))
        assertEquals(listOf("1️⃣"), clusters("1️⃣"))
        val england = "🏴󠁧󠁢󠁥󠁮󠁧󠁿"
        assertEquals(listOf(england), clusters(england))
        assertTrue(chars("🇲🇽 1️⃣ $england").isEmpty())
    }

    @Test
    fun emojiOutsideTheCatalogIsNotReplaced() {
        assertTrue(chars("🦄🍕🚀").isEmpty())
        // 😮 不在面板但在集合里（快捷回应），正文里同样替换。
        assertEquals(listOf("😮"), chars("😮"))
    }

    @Test
    fun clustersCoverTheWholeString() {
        val text = "a👍🏽b🤦\u200D♂️c🇲🇽d❤️e"
        val joined = clusters(text).joinToString("")
        assertEquals(text, joined)
        assertEquals(listOf("a", "👍🏽", "b", "🤦\u200D♂️", "c", "🇲🇽", "d", "❤️", "e"), clusters(text))
    }

    @Test
    fun withInlineEmojiOnlyAddsAnnotationsAndKeepsTextStylesAndLinks() {
        val source =
            buildAnnotatedString {
                withStyle(SpanStyle(color = androidx.compose.ui.graphics.Color.Red)) { append("Mira ") }
                withLink(LinkAnnotation.Url("https://a.mx")) { append("https://a.mx") }
                append(" 😂🔥")
            }
        val result = v4WithInlineEmoji(source)
        assertEquals(source.text, result.text)
        assertEquals(source.spanStyles, result.spanStyles)
        assertEquals(1, result.getLinkAnnotations(0, result.length).size)
        val inline = result.getStringAnnotations(V4_INLINE_CONTENT_TAG, 0, result.length)
        assertEquals(listOf("v4emoji:1f602", "v4emoji:1f525"), inline.map { it.item })
        assertEquals(source.text.indexOf("😂"), inline[0].start)
        assertEquals(source.text.indexOf("😂") + 2, inline[0].end)
    }

    @Test
    fun withInlineEmojiReturnsSameInstanceWhenNothingToReplace() {
        val source = AnnotatedString("sin emojis 🦄")
        assertSame(source, v4WithInlineEmoji(source))
    }

    @Test
    fun placeholderScalesWithFontSize() {
        val placeholder = v4InlineEmojiPlaceholder()
        assertEquals(1.2.em, placeholder.width)
        assertEquals(1.2.em, placeholder.height)
        assertEquals(PlaceholderVerticalAlign.TextCenter, placeholder.placeholderVerticalAlign)
    }

    @Test
    fun everyCatalogEmojiIsRecognisedInline() {
        V4EmojiCatalog.all.forEach { asset ->
            val runs = v4InlineEmojiRuns("x${asset.char}y")
            assertEquals(asset.char, 1, runs.size)
            assertEquals(asset.codepoint, runs[0].asset.codepoint)
        }
    }
}
