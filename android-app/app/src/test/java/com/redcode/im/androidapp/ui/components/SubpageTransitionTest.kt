package com.redcode.im.androidapp.ui.components

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 011 FR-012 补充：Telegram 式子页进出与右滑返回的判定。 */
class SubpageTransitionTest {
    @Test
    fun topLayer_slidesFromRightWithFadingEdgeShadow() {
        val shown = SubpageTransition.top(0f, reduceMotion = false)
        assertEquals(0f, shown.offsetFraction, 0f)
        assertEquals(1f, shown.alpha, 0f)
        assertEquals(SubpageTransition.SHADOW_ALPHA, shown.shadowAlpha, 1e-6f)
        val half = SubpageTransition.top(0.5f, reduceMotion = false)
        assertEquals(0.5f, half.offsetFraction, 1e-6f)
        assertEquals(SubpageTransition.SHADOW_ALPHA / 2, half.shadowAlpha, 1e-6f)
        val gone = SubpageTransition.top(1.4f, reduceMotion = false)
        assertEquals(1f, gone.offsetFraction, 0f)
        assertEquals(0f, gone.shadowAlpha, 0f)
    }

    @Test
    fun underlay_shiftsLeftAThirdWithTwentyPercentDim_andRecovers() {
        val covered = SubpageTransition.underlay(0f, reduceMotion = false)
        assertEquals(-1f / 3f, covered.offsetFraction, 1e-6f)
        assertEquals(0.2f, covered.dimAlpha, 1e-6f)
        val mid = SubpageTransition.underlay(0.5f, reduceMotion = false)
        assertEquals(-1f / 6f, mid.offsetFraction, 1e-6f)
        assertEquals(0.1f, mid.dimAlpha, 1e-6f)
        val revealed = SubpageTransition.underlay(1f, reduceMotion = false)
        assertEquals(0f, revealed.offsetFraction, 0f)
        assertEquals(0f, revealed.dimAlpha, 0f)
    }

    @Test
    fun reduceMotion_fadesWithoutTranslationOrDim() {
        val top = SubpageTransition.top(0.25f, reduceMotion = true)
        assertEquals(0f, top.offsetFraction, 0f)
        assertEquals(0.75f, top.alpha, 1e-6f)
        assertEquals(0f, top.shadowAlpha, 0f)
        val under = SubpageTransition.underlay(0f, reduceMotion = true)
        assertEquals(0f, under.offsetFraction, 0f)
        assertEquals(0f, under.dimAlpha, 0f)
    }

    @Test
    fun acceptsOnlyRightwardMostlyHorizontalDrags() {
        assertTrue(SubpageTransition.acceptsDrag(24f, 5f))
        // 向左（聊天消息左滑回复）不接管。
        assertFalse(SubpageTransition.acceptsDrag(-24f, 2f))
        // 纵向为主（列表滚动）不接管。
        assertFalse(SubpageTransition.acceptsDrag(10f, 30f))
        assertFalse(SubpageTransition.acceptsDrag(0f, 0f))
    }

    @Test
    fun dragProgress_followsFingerAndClamps() {
        assertEquals(0.25f, SubpageTransition.dragProgress(0f, 270f, 1080f), 1e-6f)
        assertEquals(0.2f, SubpageTransition.dragProgress(0.25f, -54f, 1080f), 1e-6f)
        assertEquals(0f, SubpageTransition.dragProgress(0.1f, -500f, 1080f), 0f)
        assertEquals(1f, SubpageTransition.dragProgress(0.9f, 500f, 1080f), 0f)
        assertEquals(0.3f, SubpageTransition.dragProgress(0.3f, 50f, 0f), 0f)
    }

    @Test
    fun release_completesPastAThirdOrOnFling_otherwiseSpringsBack() {
        assertFalse(SubpageTransition.shouldComplete(0.2f, 0f))
        assertTrue(SubpageTransition.shouldComplete(0.34f, 0f))
        // 快速右甩：拖得很短也完成。
        assertTrue(SubpageTransition.shouldComplete(0.05f, 900f))
        // 拖过 1/3 但快速往回甩：取消。
        assertFalse(SubpageTransition.shouldComplete(0.6f, -900f))
        assertTrue(SubpageTransition.shouldComplete(0.6f, -100f))
    }

    @Test
    fun remainingDuration_scalesWithDistance() {
        assertEquals(300, SubpageTransition.remainingDuration(0f, 1f))
        assertEquals(150, SubpageTransition.remainingDuration(0.5f, 1f))
        assertEquals(120, SubpageTransition.remainingDuration(0.95f, 1f))
    }
}
