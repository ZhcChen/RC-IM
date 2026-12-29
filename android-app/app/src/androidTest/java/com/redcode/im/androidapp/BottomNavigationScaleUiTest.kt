package com.redcode.im.androidapp

import android.content.res.Configuration
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.width
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsNotSelected
import androidx.compose.ui.test.assertIsSelected
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.shell.V4ShellBottomBar
import com.redcode.im.androidapp.ui.v4.shell.V4ShellTab
import com.redcode.im.androidapp.ui.v4.shell.v4ShellBottomBarItems
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/** v4 导航外壳底栏（011 T026）：悬浮玻璃胶囊，四个 Tab（聊天 / 联系人 / 设置 / 我的）。 */
class BottomNavigationScaleUiTest {
    @get:Rule val composeRule = createComposeRule()

    private val labels = mapOf(
        V4ShellTab.Chats to "聊天",
        V4ShellTab.Contacts to "联系人",
        V4ShellTab.Settings to "设置",
        V4ShellTab.Mine to "我的",
    )

    private fun items(badges: Map<V4ShellTab, Int>) =
        v4ShellBottomBarItems(label = { labels.getValue(it) }, badgeCounts = badges, meName = "Carlos Méndez")

    @Test
    fun selectedTabSemanticsFollowSelection() {
        composeRule.setContent {
            var selected by remember { mutableStateOf(MainTab.entries.first()) }
            TestAppTheme {
                V4Theme { V4ShellBottomBar(selected, items(emptyMap()), { selected = it }) }
            }
        }
        val first = MainTab.entries.first()
        val next = MainTab.entries[1]
        composeRule.onNodeWithTag("bottom-tab-${first.name}").assertIsSelected()
        composeRule.onNodeWithTag("bottom-tab-${next.name}").assertIsNotSelected().performClick().assertIsSelected()
        composeRule.onNodeWithTag("bottom-tab-${first.name}").assertIsNotSelected()
    }

    @Test
    fun fourTabsWithoutDiscover() {
        composeRule.setContent {
            TestAppTheme {
                V4Theme { V4ShellBottomBar(V4ShellTab.Chats, items(mapOf(V4ShellTab.Chats to 120)), {}) }
            }
        }
        assertEquals(listOf("Chats", "Contacts", "Settings", "Mine"), MainTab.entries.map { it.name })
        labels.values.forEach { composeRule.onNodeWithText(it, useUnmergedTree = true).assertIsDisplayed() }
        composeRule.onNodeWithText("99+", useUnmergedTree = true).assertIsDisplayed()
        composeRule.onNodeWithTag("bottom-tab-Discover").assertDoesNotExist()
    }

    @Test fun narrowWindow() = verify(347, 1f)
    @Test fun wideWindow() = verify(411, 1f)
    @Test fun narrowWindowLargeFont() = verify(347, 1.5f)
    @Test fun wideWindowLargeFont() = verify(411, 1.5f)

    private fun verify(width: Int, fontScale: Float) {
        var selected: MainTab? = null
        composeRule.setContent {
            val original = LocalConfiguration.current
            val configuration = remember(original) {
                Configuration(original).apply {
                    screenWidthDp = width
                    this.fontScale = fontScale
                }
            }
            CompositionLocalProvider(
                LocalConfiguration provides configuration,
                LocalDensity provides Density(2f, fontScale),
            ) {
                TestAppTheme {
                    V4Theme {
                        Box(Modifier.width(width.dp).fillMaxHeight(), contentAlignment = Alignment.BottomCenter) {
                            V4ShellBottomBar(MainTab.entries.first(), items(MainTab.entries.associateWith { 99 }), { selected = it })
                        }
                    }
                }
            }
        }
        // 胶囊高 56dp，距左右各 21dp（原型 `.dock` / `.tabbar`）。
        val navigation = composeRule.onNodeWithTag("bottom-navigation").fetchSemanticsNode().boundsInRoot
        assertEquals(56f, navigation.height / 2f, 0.6f)
        assertEquals(21f, navigation.left / 2f, 0.6f)
        assertEquals(width - 42f, navigation.width / 2f, 0.6f)
        var previousRight = 0f
        MainTab.entries.forEach { tab ->
            val target = composeRule.onNodeWithTag("bottom-tab-${tab.name}")
            val bounds = target.fetchSemanticsNode().boundsInRoot
            // 触控区不小于 48dp。
            assertTrue(bounds.width >= 96f)
            assertTrue(bounds.height >= 96f)
            assertTrue(bounds.left >= previousRight)
            assertTrue("Tab must stay inside the capsule", bounds.top >= navigation.top && bounds.bottom <= navigation.bottom)
            previousRight = bounds.right
            target.performClick()
            composeRule.runOnIdle { assertEquals(tab, selected) }
        }
    }
}
