package com.redcode.im.androidapp.ui.v4.shell

import androidx.compose.ui.graphics.Color
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test

class V4FollowSwipeTest {
    private val lefts = listOf(0f, 100f, 260f)
    private val widths = listOf(100f, 160f, 60f)

    @Test
    fun owner_followsInsideAndHandsOffAtBoundary() {
        // 手指向左 = +1。中间页两个方向都跟手。
        assertEquals(V4SwipeOwner.Follow, v4SwipeOwner(1, 1, 3))
        assertEquals(V4SwipeOwner.Follow, v4SwipeOwner(1, -1, 3))
        // 第一页往右（-1）、最后一页往左（+1）交给上层。
        assertEquals(V4SwipeOwner.Parent, v4SwipeOwner(0, -1, 3))
        assertEquals(V4SwipeOwner.Parent, v4SwipeOwner(2, 1, 3))
        // 边界页往内滑仍跟手。
        assertEquals(V4SwipeOwner.Follow, v4SwipeOwner(0, 1, 3))
        assertEquals(V4SwipeOwner.Follow, v4SwipeOwner(2, -1, 3))
        // 只有一个分组：永远交给上层。
        assertEquals(V4SwipeOwner.Parent, v4SwipeOwner(0, 1, 1))
        assertEquals(V4SwipeOwner.Parent, v4SwipeOwner(0, 0, 3))
    }

    @Test
    fun position_followsFingerAndClamps() {
        assertEquals(1f, v4FollowPosition(1f, 0f, 400f, 3), 1e-6f)
        assertEquals(1.5f, v4FollowPosition(1f, -200f, 400f, 3), 1e-6f)
        assertEquals(0.75f, v4FollowPosition(1f, 100f, 400f, 3), 1e-6f)
        assertEquals(2f, v4FollowPosition(1f, -1000f, 400f, 3), 1e-6f)
        assertEquals(0f, v4FollowPosition(1f, 1000f, 400f, 3), 1e-6f)
        assertEquals(0f, v4FollowPosition(0f, 50f, 0f, 3), 1e-6f)
        // 动画进行到 1.3 时按下再拖：从 1.3 接续，不跳回整数页。
        assertEquals(1.3f, v4FollowPosition(1.3f, 0f, 400f, 3), 1e-6f)
        assertEquals(1.55f, v4FollowPosition(1.3f, -100f, 400f, 3), 1e-6f)
    }

    @Test
    fun pillBounds_interpolatesPositionAndWidth() {
        assertEquals(0f to 100f, v4PillBounds(0f, lefts, widths))
        assertEquals(100f to 160f, v4PillBounds(1f, lefts, widths))
        // 停在 0 与 1 正中：位置、宽度各取中点。
        assertEquals(50f to 130f, v4PillBounds(0.5f, lefts, widths))
        // 1 与 2 之间 25%。
        val b = v4PillBounds(1.25f, lefts, widths)!!
        assertEquals(140f, b.first, 1e-4f)
        assertEquals(135f, b.second, 1e-4f)
        // 越界夹住。
        assertEquals(260f to 60f, v4PillBounds(9f, lefts, widths))
        assertNull(v4PillBounds(0f, emptyList(), emptyList()))
        assertNotNull(v4PillBounds(0f, listOf(3f), listOf(4f)))
    }

    @Test
    fun activeWeightAndColor_crossfade() {
        assertEquals(1f, v4ActiveWeight(1f, 1), 0f)
        assertEquals(0.5f, v4ActiveWeight(1.5f, 1), 1e-6f)
        assertEquals(0.5f, v4ActiveWeight(1.5f, 2), 1e-6f)
        assertEquals(0f, v4ActiveWeight(1.5f, 0), 0f)
        assertEquals(0f, v4ActiveWeight(0f, 2), 0f)
        assertEquals(Color.White, v4MixColor(Color.White, Color.Black, 1f))
        val mid = v4MixColor(Color.White, Color.Black, 0.5f)
        assert(mid.red > 0f && mid.red < 1f)
        assertEquals(Color.Black, v4MixColor(Color.White, Color.Black, -1f))
    }

    @Test
    fun settle_halfwayRule() {
        // 一页宽 400dp，起始页 1。刚好过半吸附，差一点弹回。
        assertEquals(2, v4SettleTarget(1, 1.5f, 0f, 400f, 3))
        assertEquals(1, v4SettleTarget(1, 1.49f, 0f, 400f, 3))
        assertEquals(0, v4SettleTarget(1, 0.5f, 0f, 400f, 3))
        assertEquals(1, v4SettleTarget(1, 0.51f, 0f, 400f, 3))
        assertEquals(1, v4SettleTarget(1, 1f, 0f, 400f, 3))
    }

    @Test
    fun settle_flingRule() {
        // 位移 0.1 页 = 40dp >= 24dp，速度向左 800dp/s（负）与位移方向一致，吸附。
        assertEquals(2, v4SettleTarget(1, 1.1f, -800f, 400f, 3))
        // 速度不够。
        assertEquals(1, v4SettleTarget(1, 1.1f, -600f, 400f, 3))
        // 位移太小（0.05 页 = 20dp）。
        assertEquals(1, v4SettleTarget(1, 1.05f, -2000f, 400f, 3))
        // 反向甩：已越过半页又向回快甩，回到起始页。
        assertEquals(1, v4SettleTarget(1, 1.7f, 900f, 400f, 3))
        // 向右甩到上一页。
        assertEquals(0, v4SettleTarget(1, 0.9f, 900f, 400f, 3))
    }

    @Test
    fun settle_clampsAtEnds() {
        assertEquals(2, v4SettleTarget(2, 2f, -2000f, 400f, 3))
        assertEquals(2, v4SettleTarget(2, 2f, 0f, 400f, 3))
        assertEquals(0, v4SettleTarget(0, 0f, 0f, 400f, 0))
    }

    @Test
    fun visiblePages_oneWhenAtRestTwoWhileBetween() {
        assertEquals(1..1, v4VisiblePages(1f, 3))
        assertEquals(1..1, v4VisiblePages(1.0004f, 3))
        assertEquals(1..2, v4VisiblePages(1.5f, 3))
        assertEquals(0..0, v4VisiblePages(0f, 3))
        assertEquals(2..2, v4VisiblePages(2f, 3))
        assertEquals(2..2, v4VisiblePages(5f, 3))
    }

    @Test
    fun tabFollowOwner_chatsHandsOverOnlyAtFolderBoundary() {
        // 聊天 Tab、3 个分组：位置在中间分组，两个方向都归分组，主 Tab 不接手。
        assertEquals(V4SwipeOwner.Parent, v4TabFollowOwner(0f, 1, 1f, 3, 4))
        assertEquals(V4SwipeOwner.Parent, v4TabFollowOwner(0f, -1, 1f, 3, 4))
        // 最后一个分组往左滑：分组没路了，整次交给主 Tab 跟手。
        assertEquals(V4SwipeOwner.Follow, v4TabFollowOwner(0f, 1, 2f, 3, 4))
        // 最后一个分组往右滑回上一分组仍归分组。
        assertEquals(V4SwipeOwner.Parent, v4TabFollowOwner(0f, -1, 2f, 3, 4))
        // 第一个分组往右滑：分组没路，主 Tab 也是第一个，外侧无目标：接手并消费但不动（Block）。
        assertEquals(V4SwipeOwner.Block, v4TabFollowOwner(0f, -1, 0f, 3, 4))
        // 只有一个分组 / 没有分组：直接归主 Tab。
        assertEquals(V4SwipeOwner.Follow, v4TabFollowOwner(0f, 1, 0f, 1, 4))
        assertEquals(V4SwipeOwner.Follow, v4TabFollowOwner(0f, 1, 0f, 0, 4))
        // 分组位置在吸附动画途中（1.6 视为第 2 个）按四舍五入判定，与分组自己的接手一致。
        assertEquals(V4SwipeOwner.Follow, v4TabFollowOwner(0f, 1, 1.6f, 3, 4))
    }

    @Test
    fun tabFollowOwner_otherTabsFollowAndClampAtEnds() {
        assertEquals(V4SwipeOwner.Follow, v4TabFollowOwner(1f, 1, 0f, 3, 4))
        assertEquals(V4SwipeOwner.Follow, v4TabFollowOwner(1f, -1, 2f, 3, 4))
        assertEquals(V4SwipeOwner.Follow, v4TabFollowOwner(2f, 1, 0f, 3, 4))
        // 末主 Tab 往左：无目标也接手（Block），往右仍正常跟手。
        assertEquals(V4SwipeOwner.Block, v4TabFollowOwner(3f, 1, 0f, 3, 4))
        assertEquals(V4SwipeOwner.Follow, v4TabFollowOwner(3f, -1, 0f, 3, 4))
        // 聊天 Tab 只有一个分组或无分组时往右同样 Block。
        assertEquals(V4SwipeOwner.Block, v4TabFollowOwner(0f, -1, 0f, 1, 4))
        assertEquals(V4SwipeOwner.Block, v4TabFollowOwner(0f, -1, 0f, 0, 4))
        // 在其他主 Tab 页，分组状态不起作用。
        assertEquals(V4SwipeOwner.Follow, v4TabFollowOwner(1f, -1, 0f, 3, 4))
        // 主 Tab 位置在动画途中（0.6 视为第 1 个）不再按聊天页处理。
        assertEquals(V4SwipeOwner.Follow, v4TabFollowOwner(0.6f, 1, 2f, 3, 4))
        assertEquals(V4SwipeOwner.Parent, v4TabFollowOwner(0f, 0, 0f, 3, 4))
    }

    @Test
    fun bottomBarPill_midwayBetweenTabsIsBetweenTwoTabs() {
        val lefts = listOf(0f, 100f, 200f, 300f)
        val widths = listOf(100f, 100f, 100f, 100f)
        assertEquals(150f, v4PillBounds(1.5f, lefts, widths)!!.first, 1e-3f)
        // 宽度不等时宽度同样线性插值。
        assertEquals(120f, v4PillBounds(0.5f, listOf(0f, 100f), listOf(100f, 140f))!!.second, 1e-3f)
        // 中间态两侧图标颜色各渐变一半。
        assertEquals(0.5f, v4ActiveWeight(1.5f, 1), 1e-3f)
        assertEquals(0.5f, v4ActiveWeight(1.5f, 2), 1e-3f)
        assertEquals(0f, v4ActiveWeight(1.5f, 3), 1e-3f)
    }
}
