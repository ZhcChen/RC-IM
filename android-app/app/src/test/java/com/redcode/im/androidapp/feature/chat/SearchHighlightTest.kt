package com.redcode.im.androidapp.feature.chat

import androidx.compose.ui.graphics.Color
import org.junit.Assert.assertEquals
import org.junit.Test

class SearchHighlightTest {
    @Test
    fun highlightWrapsEveryKeywordOccurrenceCaseInsensitively() {
        val text = "RedCode 设计源 RedCode 对齐"
        val highlighted = buildHighlightedText(text, "redcode", Color.Red)

        assertEquals(
            "RedCode 设计源 RedCode 对齐",
            highlighted.text,
        )
        val spans = highlighted.spanStyles
        assertEquals(2, spans.size)
        assertEquals(0, spans[0].start)
        assertEquals(7, spans[0].end)
        assertEquals(12, spans[1].start)
        assertEquals(19, spans[1].end)
        assertEquals(Color.Red, spans[0].item.color)
    }

    @Test
    fun highlightReturnsPlainTextWhenQueryIsBlankOrMissing() {
        assertEquals("原文", buildHighlightedText("原文", "", Color.Red).text)
        assertEquals("原文", buildHighlightedText("原文", "不存在", Color.Red).text)
    }
}
