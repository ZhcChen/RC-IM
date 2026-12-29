package com.redcode.im.androidapp.feature.chat

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class ChatBubbleFooterLayoutTest {
    @Test
    fun footerFitsWhenLastLineLeavesRoom() {
        assertTrue(footerFitsOnLastLine(lastLineRight = 100f, footerWidth = 60f, maxWidth = 200f, gap = 10f))
        assertTrue(footerFitsOnLastLine(lastLineRight = 130f, footerWidth = 60f, maxWidth = 200f, gap = 10f))
        assertFalse(footerFitsOnLastLine(lastLineRight = 131f, footerWidth = 60f, maxWidth = 200f, gap = 10f))
    }

    @Test
    fun shortMessageSharesTheLastLineWithFooter() {
        val placement =
            computeInlineFooterPlacement(
                textWidth = 80, textHeight = 20, footerWidth = 60, footerHeight = 24,
                lastLineRight = 80f, maxWidth = 240, gap = 10,
            )
        assertTrue(placement.sameLine)
        assertEquals(150, placement.width)
        assertEquals(24, placement.height)
        assertEquals(90, placement.footerX)
        assertEquals(0, placement.footerY)
    }

    @Test
    fun fullWidthLastLineWrapsFooterBelowAtRight() {
        val placement =
            computeInlineFooterPlacement(
                textWidth = 240, textHeight = 40, footerWidth = 60, footerHeight = 24,
                lastLineRight = 235f, maxWidth = 240, gap = 10,
            )
        assertFalse(placement.sameLine)
        assertEquals(240, placement.width)
        assertEquals(64, placement.height)
        assertEquals(180, placement.footerX)
        assertEquals(40, placement.footerY)
    }

    @Test
    fun inlineFooterOnlyForPlainTextWithFooter() {
        assertTrue(shouldInlineBubbleFooter(hasText = true, hasAttachments = false, hasTranslation = false, hasFooter = true))
        assertFalse(shouldInlineBubbleFooter(hasText = true, hasAttachments = true, hasTranslation = false, hasFooter = true))
        assertFalse(shouldInlineBubbleFooter(hasText = true, hasAttachments = false, hasTranslation = true, hasFooter = true))
        assertFalse(shouldInlineBubbleFooter(hasText = true, hasAttachments = false, hasTranslation = false, hasFooter = false))
        assertFalse(shouldInlineBubbleFooter(hasText = false, hasAttachments = false, hasTranslation = false, hasFooter = true))
    }
}
