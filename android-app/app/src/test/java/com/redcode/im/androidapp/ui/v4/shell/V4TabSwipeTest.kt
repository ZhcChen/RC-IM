package com.redcode.im.androidapp.ui.v4.shell

import org.junit.Assert.assertEquals
import org.junit.Test

class V4TabSwipeTest {
    private val none = V4TabSwipeAction.None

    private fun decide(
        dx: Float,
        dy: Float = 0f,
        vx: Float = 0f,
        tab: V4ShellTab = V4ShellTab.Chats,
        index: Int = 1,
        count: Int = 3,
        selection: Boolean = false,
        enabled: Boolean = true,
    ) = v4TabSwipeDecision(dx, dy, vx, tab, index, count, selection, enabled)

    @Test
    fun distanceThreshold_exactlyAtAndBelow() {
        assertEquals(V4TabSwipeAction.SwitchFolder(1), decide(dx = -60f))
        assertEquals(none, decide(dx = -59f))
        assertEquals(V4TabSwipeAction.SwitchFolder(-1), decide(dx = 60f))
        assertEquals(none, decide(dx = 59.9f))
    }

    @Test
    fun diagonalIgnored_ratioBoundary() {
        // |dx| = 1.5 * |dy| 刚好成立；略小则忽略。
        assertEquals(V4TabSwipeAction.SwitchFolder(1), decide(dx = -90f, dy = 60f))
        assertEquals(none, decide(dx = -89f, dy = 60f))
        assertEquals(none, decide(dx = -100f, dy = 100f))
        // 竖滚为主，哪怕速度很大也不切。
        assertEquals(none, decide(dx = -40f, dy = 80f, vx = -3000f))
    }

    @Test
    fun fastFling_triggersBelowDistance_butNeedsMinDistanceAndSameDirection() {
        assertEquals(V4TabSwipeAction.SwitchFolder(1), decide(dx = -30f, vx = -800f))
        assertEquals(none, decide(dx = -30f, vx = -500f))
        assertEquals(none, decide(dx = -10f, vx = -3000f))
        // 速度与位移方向相反（手指回拉）不算。
        assertEquals(none, decide(dx = -30f, vx = 900f))
    }

    @Test
    fun chats_middleFolder_switchesFolderBothDirections() {
        assertEquals(V4TabSwipeAction.SwitchFolder(1), decide(dx = -80f, index = 1, count = 3))
        assertEquals(V4TabSwipeAction.SwitchFolder(-1), decide(dx = 80f, index = 1, count = 3))
    }

    @Test
    fun chats_lastFolder_swipeLeftGoesToNextTab_rightStillSwitchesFolder() {
        assertEquals(V4TabSwipeAction.SwitchTab(V4ShellTab.Contacts), decide(dx = -80f, index = 2, count = 3))
        assertEquals(V4TabSwipeAction.SwitchFolder(-1), decide(dx = 80f, index = 2, count = 3))
    }

    @Test
    fun chats_firstFolder_swipeRightDoesNothing_leftSwitchesFolder() {
        assertEquals(none, decide(dx = 80f, index = 0, count = 3))
        assertEquals(V4TabSwipeAction.SwitchFolder(1), decide(dx = -80f, index = 0, count = 3))
    }

    @Test
    fun chats_singleFolder_leftGoesToTab() {
        assertEquals(V4TabSwipeAction.SwitchTab(V4ShellTab.Contacts), decide(dx = -80f, index = 0, count = 1))
        assertEquals(none, decide(dx = 80f, index = 0, count = 1))
    }

    @Test
    fun otherTabs_adjacentAndEdges() {
        assertEquals(V4TabSwipeAction.SwitchTab(V4ShellTab.Chats), decide(dx = 80f, tab = V4ShellTab.Contacts))
        assertEquals(V4TabSwipeAction.SwitchTab(V4ShellTab.Settings), decide(dx = -80f, tab = V4ShellTab.Contacts))
        assertEquals(V4TabSwipeAction.SwitchTab(V4ShellTab.Contacts), decide(dx = 80f, tab = V4ShellTab.Settings))
        assertEquals(V4TabSwipeAction.SwitchTab(V4ShellTab.Mine), decide(dx = -80f, tab = V4ShellTab.Settings))
        assertEquals(V4TabSwipeAction.SwitchTab(V4ShellTab.Settings), decide(dx = 80f, tab = V4ShellTab.Mine))
        // 最右 Tab 再向左不动。
        assertEquals(none, decide(dx = -80f, tab = V4ShellTab.Mine))
    }

    @Test
    fun otherTabs_ignoreFolderArguments() {
        assertEquals(V4TabSwipeAction.SwitchTab(V4ShellTab.Settings), decide(dx = -80f, tab = V4ShellTab.Contacts, index = 0, count = 5))
    }

    @Test
    fun selectionModeOrDisabled_neverTriggers() {
        assertEquals(none, decide(dx = -200f, selection = true))
        assertEquals(none, decide(dx = 200f, tab = V4ShellTab.Contacts, selection = true))
        assertEquals(none, decide(dx = -200f, enabled = false))
        assertEquals(none, decide(dx = -200f, tab = V4ShellTab.Settings, enabled = false))
    }

    @Test
    fun adjacentTab_followsBottomBarOrder() {
        val keys = v4ShellBottomBarItems({ it.name }, emptyMap(), "x").map { it.key }
        assertEquals(V4ShellTab.entries.map { it.key }, keys)
        assertEquals(null, v4AdjacentTab(V4ShellTab.Chats, -1))
        assertEquals(null, v4AdjacentTab(V4ShellTab.Mine, 1))
    }
}
