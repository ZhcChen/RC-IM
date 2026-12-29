package com.redcode.im.androidapp.ui.theme

import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.luminance
import androidx.compose.ui.unit.dp
import org.junit.Assert.assertEquals
import org.junit.Test

class RedCodeThemeTest {
    private fun contrast(a: Color, b: Color): Float {
        val hi = maxOf(a.luminance(), b.luminance())
        val lo = minOf(a.luminance(), b.luminance())
        return (hi + 0.05f) / (lo + 0.05f)
    }

    /**
     * 有意例外：品牌色 #00C2B3 与白字对比度约 2.2:1，低于 WCAG 4.5:1。
     * 这是对原稿 / Flutter 桌面端 ui-v3（redcode_v3_palette.dart）的有意遵循，不是疏漏；
     * 所以这里断言“值确为原稿青色”以及“对比度落在已知的约 2.2:1”，防止被悄悄改回其他色或误判为合规。
     */
    @Test
    fun brandFillIsTheOriginalTealWithIntentionallyLowWhiteContrast() {
        val brand = Color(0xFF00C2B3)
        assertEquals(brand, RedCodePrimary)
        listOf(
            RedCodeV3AuthAction,
            RedCodeV3NavigationSelected,
            RedCodeV3OutgoingBubble,
            RedCodeV3ComposerAction,
            RedCodeBadge,
        ).forEach { assertEquals(brand, it) }
        assertEquals(Color.White, RedCodeOnBadge)
        val ratio = contrast(Color.White, brand)
        org.junit.Assert.assertTrue("白字压品牌色应约 2.2:1，实际 $ratio", ratio in 2.1f..2.4f)
        assertEquals(Color(0xFFF2F5F5), RedCodeV3AuthField)
        assertEquals(Color(0xFFE5F3EF), RedCodeV3AuthFieldFocused)
    }

    /** 文字用的深青 #00554E 对白底 / 浅青底必须 >= 4.5:1（对应 Flutter textAction）。 */
    @Test
    fun textActionColorKeepsContrastOnWhiteAndSoftSurfaces() {
        assertEquals(Color(0xFF00554E), RedCodePrimaryStrong)
        listOf(Color.White, RedCodePrimarySoft, RedCodeV3ComposerSelected, RedCodeV3ComposerField, RedCodeBackground).forEach { surface ->
            org.junit.Assert.assertTrue(contrast(surface, RedCodePrimaryStrong) >= 4.5f)
        }
    }

    /** 己方气泡内引用块的深青底：白字仍需 >= 4.5:1，且比气泡底更深。 */
    @Test
    fun outgoingQuoteIsDarkerThanBubbleAndKeepsWhiteTextReadable() {
        org.junit.Assert.assertTrue(contrast(Color.White, RedCodeV3OutgoingQuote) >= 4.5f)
        org.junit.Assert.assertTrue(RedCodeV3OutgoingQuote.luminance() < RedCodeV3OutgoingBubble.luminance())
    }

    @Test
    fun countBadgeDefaultsToBrandTealWithWhiteText() {
        assertEquals(Color(0xFF00C2B3), RedCodeBadge)
        assertEquals(Color.White, RedCodeOnBadge)
    }

    @Test
    fun composerSelectedStateStaysDistinguishableFromComposerAction() {
        org.junit.Assert.assertTrue(contrast(RedCodeV3ComposerSelected, RedCodeV3ComposerAction) >= 1.5f)
    }

    @Test
    fun v3SearchContentMaintainsContrastOnItsSurface() {
        val contrast = (RedCodeV3SearchSurface.luminance() + 0.05f) / (RedCodeV3SearchContent.luminance() + 0.05f)
        org.junit.Assert.assertTrue(contrast >= 4.5f)
    }

    @Test
    fun v3ComposerFieldKeepsTextAndPlaceholderReadable() {
        listOf(RedCodeV3ComposerField, RedCodeV3ComposerFieldFocused).forEach { background ->
            listOf(RedCodeTextPrimary, RedCodeV3ComposerPlaceholder).forEach { foreground ->
                val contrast = (background.luminance() + 0.05f) / (foreground.luminance() + 0.05f)
                org.junit.Assert.assertTrue(contrast >= 4.5f)
            }
        }
        assertEquals(Color(0xFFE9EAED), RedCodeFieldSurface)
        assertEquals(Color(0xFFE2E7EF), RedCodeFieldSurfaceFocused)
    }

    @Test
    fun frozenColorTokensMatchDesignSource() {
        assertEquals(Color(0xFF00C2B3), RedCodePrimary)
        assertEquals(Color(0xFFF3F3F5), RedCodeBackground)
        assertEquals(Color(0xFFE9EAED), RedCodeSearchSurface)
        assertEquals(Color(0xFFE9EAED), RedCodeFieldSurface)
        assertEquals(Color(0xFFE2E7EF), RedCodeFieldSurfaceFocused)
        assertEquals(Color(0xFF011627), RedCodeTextPrimary)
        assertEquals(Color(0xFFF6695E), RedCodeDanger)
    }

    @Test
    fun spacingAndSizingFollowSharedScale() {
        assertEquals(listOf(4.dp, 8.dp, 12.dp, 16.dp, 20.dp, 24.dp), RedCodeSpacing().run { listOf(xxs, xs, sm, md, lg, xl) })
        assertEquals(48.dp, RedCodeSizing().iconTouchTarget)
        assertEquals(48.dp, RedCodeSizing().composerTouchTarget)
        assertEquals(48.dp, RedCodeSizing().fieldHeight)
        assertEquals(26.dp, RedCodeSizing().navigationIcon)
    }

    @Test
    fun composerVisualAndTouchSizesRemainIndependent() {
        assertEquals(40.dp, RedCodeSizing().composerHeight)
        assertEquals(48.dp, RedCodeSizing().composerTouchTarget)
    }

    @Test
    fun motionDurationsStayWithinFrozenContract() {
        assertEquals(RedCodeMotion(feedbackMillis = 140, pageMillis = 220, messageMillis = 280), RedCodeMotion())
    }

}
