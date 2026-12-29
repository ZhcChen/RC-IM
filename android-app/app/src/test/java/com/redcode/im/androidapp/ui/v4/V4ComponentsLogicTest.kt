package com.redcode.im.androidapp.ui.v4

import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.graphics.vector.VectorGroup
import androidx.compose.ui.graphics.vector.VectorPath
import androidx.compose.ui.graphics.vector.addPathNodes
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.ui.theme.V4Tokens
import java.io.File
import javax.xml.parsers.DocumentBuilderFactory
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class V4ComponentsLogicTest {
    @Test
    fun iconStroke_formulaMatchesT019Note() {
        assertEquals(1.7f, v4IconStrokeWidth(24f), 1e-6f)
        assertEquals(2.04f, v4IconStrokeWidth(20f), 1e-6f)
        assertEquals(2.55f, v4IconStrokeWidth(16f), 1e-6f)
        assertEquals(1.7f * 24f / 22f, v4IconStrokeWidth(22f), 1e-6f)
        assertEquals(1f, v4IconStrokeFactor(24f), 1e-6f)
        assertEquals(1.2f, v4IconStrokeFactor(20f), 1e-6f)
    }

    @Test(expected = IllegalArgumentException::class)
    fun iconStroke_rejectsNonPositiveSize() {
        v4IconStrokeWidth(0f)
    }

    @Test
    fun withStrokeFactor_scalesEveryPathInsideGroupsOnly() {
        val source = ImageVector.Builder(defaultWidth = 24.dp, defaultHeight = 24.dp, viewportWidth = 24f, viewportHeight = 24f)
            .addPath(addPathNodes("M15 5 L8 12 l7 7"), stroke = SolidColor(Color.White), strokeLineWidth = 1.7f)
            .addGroup(name = "g", translationX = 1f)
            .addPath(addPathNodes("M1 1 L2 2"), fill = SolidColor(Color.White), strokeLineWidth = 0f)
            .addPath(addPathNodes("M3 3 L4 4"), stroke = SolidColor(Color.White), strokeLineWidth = 3.4f)
            .clearGroup()
            .build()
        val scaled = source.withStrokeFactor(v4IconStrokeFactor(20f))
        val top = scaled.root.toList()
        assertEquals(2.04f, (top[0] as VectorPath).strokeLineWidth, 1e-5f)
        val group = top[1] as VectorGroup
        assertEquals(1f, group.translationX, 0f)
        val inner = group.toList().map { it as VectorPath }
        assertEquals(0f, inner[0].strokeLineWidth, 0f)
        assertEquals(4.08f, inner[1].strokeLineWidth, 1e-5f)
        assertEquals((source.root.first() as VectorPath).pathData, (top[0] as VectorPath).pathData)
        assertTrue(source.withStrokeFactor(1f) === source)
    }

    @Test
    fun exportedIconAssets_useBaseStrokeOn24Viewport() {
        val dir = listOf(File("src/main/res/drawable"), File("app/src/main/res/drawable")).first { it.isDirectory }
        val icons = dir.listFiles { f -> f.name.startsWith("v4_ic_") && f.name.endsWith(".xml") }.orEmpty()
        assertEquals(144, icons.size)
        val factory = DocumentBuilderFactory.newInstance().apply { isNamespaceAware = true }
        icons.forEach { file ->
            val doc = factory.newDocumentBuilder().parse(file)
            val ns = "http://schemas.android.com/apk/res/android"
            assertEquals(file.name, "24", doc.documentElement.getAttributeNS(ns, "viewportWidth"))
            val paths = doc.getElementsByTagName("path")
            for (i in 0 until paths.length) {
                val stroke = (paths.item(i) as org.w3c.dom.Element).getAttributeNS(ns, "strokeWidth")
                if (stroke.isNotEmpty()) assertEquals(file.name, V4_ICON_BASE_STROKE, stroke.toFloat(), 1e-6f)
            }
        }
    }

    @Test
    fun segment_indexAndSwipeTargets() {
        assertEquals(-1, v4CoerceSegmentIndex(0, 0))
        assertEquals(0, v4CoerceSegmentIndex(-3, 3))
        assertEquals(2, v4CoerceSegmentIndex(9, 3))
        val t = 48f
        assertEquals(1, v4SegmentSwipeTarget(0, 3, dragX = -60f, thresholdPx = t))
        assertEquals(0, v4SegmentSwipeTarget(1, 3, dragX = 60f, thresholdPx = t))
        assertEquals(1, v4SegmentSwipeTarget(1, 3, dragX = 30f, thresholdPx = t))
        assertEquals(2, v4SegmentSwipeTarget(2, 3, dragX = -200f, thresholdPx = t))
        assertEquals(0, v4SegmentSwipeTarget(0, 3, dragX = 200f, thresholdPx = t))
        assertEquals(-1, v4SegmentSwipeTarget(0, 0, dragX = -200f, thresholdPx = t))
        assertEquals(1, v4SegmentSwipeTarget(1, 2, dragX = -48f, thresholdPx = t))
    }

    @Test
    fun segment_indicatorGeometry() {
        assertEquals(V4SegmentIndicator(10f, 100f), v4SegmentIndicator(10f, 100f, V4SegmentStyle.Pill, 6f))
        assertEquals(V4SegmentIndicator(16f, 88f), v4SegmentIndicator(10f, 100f, V4SegmentStyle.Underline, 6f))
        assertEquals(V4SegmentIndicator(14f, 0f), v4SegmentIndicator(10f, 8f, V4SegmentStyle.Underline, 6f))
    }

    @Test
    fun colors_followAccentAndThemeTokens() {
        V4Tokens.Accents.forEach { accent ->
            val light = v4Colors(dark = false, accentId = accent.id)
            val dark = v4Colors(dark = true, accentId = accent.id)
            assertEquals(accent.light.accent, light.accent)
            assertEquals(accent.light.accentSoft, light.accentSoft)
            assertEquals(accent.dark.accent, dark.accent)
            assertEquals(accent.dark.bubbleOut, dark.bubbleOut)
            assertEquals(V4Tokens.Light.bg, light.bg)
            assertEquals(V4Tokens.Dark.bg, dark.bg)
            assertEquals(accent.id, light.accentId)
        }
        val unknown = v4Colors(dark = false, accentId = "x")
        assertEquals(V4Tokens.Accents.first().light.accent, unknown.accent)
    }

    @Test
    fun colors_derivedPrototypeValues() {
        val light = v4Colors(false, "telegram")
        val dark = v4Colors(true, "telegram")
        assertEquals(V4Tokens.Light.bgSecondary, light.groupedBackground)
        assertEquals(Color.Black, dark.groupedBackground)
        assertEquals(Color(0xFF1C1C1E), dark.sectionBackground)
        assertEquals(Color(0xFF2C2C2E), dark.controlTrack)
        assertEquals(0.06f, light.roundButtonFill.alpha, 0.01f)
        assertEquals(0.10f, dark.roundButtonFill.alpha, 0.01f)
        assertEquals(0.80f, light.glassTint.alpha, 0.01f)
        assertEquals(0.78f, dark.glassTint.alpha, 0.01f)
        assertTrue(light.glassTintOpaque.alpha > light.glassTint.alpha)
    }

    @Test
    fun glass_fallsBackToOpaqueTintBelowApi31() {
        val c = v4Colors(false, "telegram")
        assertTrue(v4GlassSupportsBlur(31))
        assertFalse(v4GlassSupportsBlur(30))
        assertEquals(c.glassTint, v4GlassTint(c, hasSource = true, sdkInt = 34))
        assertEquals(c.glassTintOpaque, v4GlassTint(c, hasSource = true, sdkInt = 28))
        assertEquals(c.glassTint, v4GlassTint(c, hasSource = false, sdkInt = 28))
        assertEquals(c.glassTintOpaque, v4GlassTint(c, hasSource = false, sdkInt = 34, opaqueWithoutSource = true))
        assertEquals(c.glassTint, v4GlassTint(c, hasSource = true, sdkInt = 34, opaqueWithoutSource = true))
    }

    @Test
    fun typography_onlyMessageScales() {
        val std = v4Typography(V4FontScale.Standard)
        val xl = v4Typography(V4FontScale.ExtraLarge)
        val sm = v4Typography(V4FontScale.Small)
        assertEquals(15f, std.message.fontSize.value, 0f)
        assertEquals(19f, xl.message.fontSize.value, 0f)
        assertEquals(13f, sm.message.fontSize.value, 0f)
        assertTrue(xl.message.lineHeight.value > std.message.lineHeight.value)
        assertEquals(std.title, xl.title)
        assertEquals(std.messageMeta, xl.messageMeta)
        assertEquals(V4Tokens.FontSize.Md, std.md.fontSize)
        assertEquals(V4Tokens.FontSize.Lg, std.title.fontSize)
        assertEquals(10f, std.tabLabel.fontSize.value, 0f)
        assertEquals(20f, v4LineHeightSp(15f), 0f)
    }

    @Test
    fun avatar_initialsColorAndSizes() {
        assertEquals("AL", v4AvatarInitials("Ana López"))
        assertEquals("M", v4AvatarInitials("miguel"))
        assertEquals("ÉV", v4AvatarInitials("  équipo   ventas extra "))
        assertEquals("", v4AvatarInitials("   "))
        assertEquals("😀", v4AvatarInitials("😀 "))
        assertEquals("张", v4AvatarInitials("张伟"))
        val idx = v4AvatarColorIndex("u-ana")
        assertEquals(idx, v4AvatarColorIndex("u-ana"))
        assertTrue(idx in 0 until 7)
        val spread = (0 until 50).map { v4AvatarColorIndex("user-$it") }.toSet()
        assertEquals(7, spread.size)
        assertEquals(21f, v4AvatarFontSize(54f), 0f)
        assertEquals(9f, v4AvatarFontSize(24f), 0f)
        assertEquals(10f, v4AvatarOnlineDot(24f), 0f)
        assertEquals(11.88f, v4AvatarOnlineDot(54f), 1e-4f)
    }

    @Test
    fun badgeAndButtons() {
        assertEquals("12", v4BadgeText(12))
        assertEquals("999+", v4BadgeText(1000))
        val c = v4Colors(false, "violet")
        assertEquals(c.accent to c.accentText, v4ButtonColors(V4ButtonKind.Primary, c))
        assertEquals(c.accentSoft to c.accent, v4ButtonColors(V4ButtonKind.Secondary, c))
        assertEquals(c.danger to Color.White, v4ButtonColors(V4ButtonKind.Danger, c))
        assertEquals(Color.Transparent, v4ButtonColors(V4ButtonKind.Text, c).first)
        assertNotEquals(v4Colors(false, "telegram").accent, c.accent)
    }

    @Test
    fun roundButtonPadding_matchesPrototype() {
        assertEquals(0.dp, v4RoundButtonPadding(hasIcon = true, hasText = false, hasCount = false).calculateTopPadding())
        val count = v4RoundButtonPadding(hasIcon = true, hasText = false, hasCount = true)
        assertEquals(6.dp, count.calculateLeftPadding(androidx.compose.ui.unit.LayoutDirection.Ltr))
        assertEquals(12.dp, count.calculateRightPadding(androidx.compose.ui.unit.LayoutDirection.Ltr))
        val text = v4RoundButtonPadding(hasIcon = false, hasText = true, hasCount = false)
        assertEquals(14.dp, text.calculateLeftPadding(androidx.compose.ui.unit.LayoutDirection.Ltr))
    }
}
