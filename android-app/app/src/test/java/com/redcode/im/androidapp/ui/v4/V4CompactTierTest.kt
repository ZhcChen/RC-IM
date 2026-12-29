package com.redcode.im.androidapp.ui.v4

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 011 T050：v4 窄屏紧凑档（< 360dp）——离散档位、字号与可见尺寸收紧、触控槽不变。 */
class V4CompactTierTest {
    @Test
    fun compactOnlyBelow360dp() {
        assertTrue(v4IsCompactWidth(320))
        assertTrue(v4IsCompactWidth(347))
        assertTrue(v4IsCompactWidth(359))
        assertFalse(v4IsCompactWidth(360))
        assertFalse(v4IsCompactWidth(411))
        // 0 表示尚未得到窗口尺寸，不当作窄屏。
        assertFalse(v4IsCompactWidth(0))
    }

    @Test
    fun compactTypographyStepsDownButKeepsMetaReadable() {
        val regular = v4Typography(V4FontScale.Standard)
        val compact = v4Typography(V4FontScale.Standard, compact = true)
        assertEquals(regular.md.fontSize.value - 1f, compact.md.fontSize.value, 0f)
        assertEquals(regular.title.fontSize.value - 1f, compact.title.fontSize.value, 0f)
        assertEquals(regular.message.fontSize.value - 1f, compact.message.fontSize.value, 0f)
        assertEquals(regular.xxl.fontSize.value - 2f, compact.xxl.fontSize.value, 0f)
        // 气泡时间 / 底栏标签不随档位缩小。
        assertEquals(regular.messageMeta.fontSize, compact.messageMeta.fontSize)
        assertEquals(regular.tabLabel.fontSize, compact.tabLabel.fontSize)
        // 用户字号档位仍然生效。
        assertTrue(v4Typography(V4FontScale.ExtraLarge, compact = true).message.fontSize.value > compact.message.fontSize.value)
    }

    @Test
    fun compactDimensShrinkShapesNotTouchTargets() {
        val regular = V4Dimens()
        val compact = V4Dimens.Compact
        assertTrue(compact.cellPadding < regular.cellPadding)
        assertTrue(compact.iconBlock < regular.iconBlock)
        assertTrue(compact.topBarHeight < regular.topBarHeight)
        assertEquals(compact.cellPadding + compact.iconBlock + compact.cellGap, compact.separatorInsetWithIcon)
        assertEquals(regular.roundButtonTouch, compact.roundButtonTouch)
        assertEquals(regular.buttonHeight, compact.buttonHeight)
        assertEquals(regular.bottomBarItemHeight, compact.bottomBarItemHeight)
    }
}
