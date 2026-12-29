package com.redcode.im.androidapp

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asAndroidBitmap
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.test.captureToImage
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.ui.v4.V4BottomBar
import com.redcode.im.androidapp.ui.v4.V4BottomBarItem
import com.redcode.im.androidapp.ui.v4.V4Theme
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/** 底栏背后的渐变遮罩：底边与页面底色一致（无色带）；底栏左右各留 40dp 固定间距。 */
class V4BottomBarMaskUiTest {
    @get:Rule val composeRule = createComposeRule()

    private fun items() = listOf("a", "b", "c", "d").map { V4BottomBarItem(key = it, label = it, icon = R.drawable.v4_ic_chats) }

    private fun px(c: Int) = Triple((c shr 16) and 0xff, (c shr 8) and 0xff, c and 0xff)

    @Test
    fun maskBlendsIntoGroupedBackground() {
        var grouped = Color.Unspecified
        composeRule.setContent {
            TestAppTheme {
                V4Theme {
                    grouped = V4Theme.colors.groupedBackground
                    Box(Modifier.width(360.dp).height(400.dp).background(grouped).testTag("page")) {
                        Box(Modifier.fillMaxSize().padding(bottom = 90.dp).background(Color(0xFF123456)).testTag("content"))
                        V4BottomBar(items(), "a", {}, Modifier.align(Alignment.BottomCenter), groupedBackdrop = true, testTag = "bar")
                    }
                }
            }
        }
        composeRule.waitForIdle()
        val bmp = composeRule.onNodeWithTag("page").captureToImage().asAndroidBitmap()
        val want = px(android.graphics.Color.argb(255, Math.round(grouped.red * 255), Math.round(grouped.green * 255), Math.round(grouped.blue * 255)))
        val got = px(bmp.getPixel(4, bmp.height - 2))
        assertEquals("底边应与分组底色一致", want.first.toFloat(), got.first.toFloat(), 3f)
        assertEquals(want.second.toFloat(), got.second.toFloat(), 3f)
        assertEquals(want.third.toFloat(), got.third.toFloat(), 3f)
        // 底栏左右固定间距 40dp
        val bar = composeRule.onNodeWithTag("bar", useUnmergedTree = true).fetchSemanticsNode().boundsInRoot
        val d = composeRule.density.density
        assertEquals(40f * d, bar.left, 2f)
        assertTrue("右侧间距 40dp", kotlin.math.abs((bmp.width - bar.right) - 40f * d) < 2f)
    }
}
