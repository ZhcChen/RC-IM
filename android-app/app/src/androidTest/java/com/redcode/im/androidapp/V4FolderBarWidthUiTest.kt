package com.redcode.im.androidapp

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.feature.chat.v4.V4BuiltInFolder
import com.redcode.im.androidapp.feature.chat.v4.V4FolderBar
import com.redcode.im.androidapp.feature.chat.v4.V4FolderTab
import com.redcode.im.androidapp.feature.chat.v4.V4SearchEntry
import com.redcode.im.androidapp.ui.v4.shell.rememberV4FollowPosition
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.rememberV4GlassState
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/** 聊天列表分组栏与上方搜索框等宽（对照 iOS V4FolderBar fillsWidth）；分组很多时仍可横向滚动。 */
class V4FolderBarWidthUiTest {
    @get:Rule val composeRule = createComposeRule()

    private fun host(widthDp: Int, tabs: List<V4FolderTab>) {
        composeRule.setContent {
            TestAppTheme {
                V4Theme {
                    Column(Modifier.width(widthDp.dp)) {
                        V4SearchEntry(onClick = {}, modifier = Modifier.padding(horizontal = 16.dp).testTag("chat-search"))
                        V4FolderBar(
                            tabs = tabs,
                            selectedKey = tabs.first().key,
                            position = rememberV4FollowPosition(0f),
                            badgeCount = { 0 },
                            onSelect = {},
                            glassState = rememberV4GlassState(),
                            modifier = Modifier.padding(top = 4.dp, start = 16.dp, end = 16.dp).fillMaxWidth(),
                        )
                    }
                }
            }
        }
    }

    private fun width(tag: String) =
        composeRule.onNodeWithTag(tag, useUnmergedTree = true).fetchSemanticsNode().boundsInRoot.width

    @Test
    fun fourBuiltInFoldersFillSearchWidth() {
        host(360, V4BuiltInFolder.entries.map { V4FolderTab(it.key, builtIn = it) })
        composeRule.waitForIdle()
        assertEquals("分组栏须与搜索框同宽", width("chat-search"), width("chat-folders"), 2f)
        // 最后一项右端贴近分组栏右端（均分，不再居中留白）
        val bar = composeRule.onNodeWithTag("chat-folders", useUnmergedTree = true).fetchSemanticsNode().boundsInRoot
        val last = composeRule.onNodeWithTag("chat-folder-group", useUnmergedTree = true).fetchSemanticsNode().boundsInRoot
        assertTrue("最后一项应靠近右端：bar=${bar.right} last=${last.right}", bar.right - last.right < 30f * composeRule.density.density)
    }
}
