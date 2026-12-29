package com.redcode.im.androidapp

import android.Manifest
import android.content.res.Configuration
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.width
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.toPixelMap
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsFocused
import androidx.compose.ui.test.captureToImage
import androidx.compose.ui.test.click
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onAllNodesWithTag
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.performSemanticsAction
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.text.TextLayoutResult
import androidx.test.platform.app.InstrumentationRegistry
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.feature.chat.ChatDetailScreen
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.ui.theme.RedCodeThemeTokens
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test

class ChatComposerTouchTargetUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Before
    fun grantMicrophonePermission() {
        InstrumentationRegistry.getInstrumentation().uiAutomation.grantRuntimePermission(
            InstrumentationRegistry.getInstrumentation().targetContext.packageName,
            Manifest.permission.RECORD_AUDIO,
        )
    }

    @Test fun composer360DpFont1TargetsStay48Dp() = verifyComposer(360, 1f)
    @Test fun composer360DpFont15TargetsStay48Dp() = verifyComposer(360, 1.5f)
    @Test fun composer393DpFont1TargetsStay48Dp() = verifyComposer(393, 1f)
    @Test fun composer393DpFont15TargetsStay48Dp() = verifyComposer(393, 1.5f)
    @Test fun composer448DpFont1TargetsStay48Dp() = verifyComposer(448, 1f)
    @Test fun composer448DpFont15TargetsStay48Dp() = verifyComposer(448, 1.5f)
    @Test fun composer347DpFont1TargetsStay48Dp() = verifyComposer(347, 1f)
    @Test fun composer347DpFont15TargetsStay48Dp() = verifyComposer(347, 1.5f)
    @Test fun composer411DpFont1TargetsStay48Dp() = verifyComposer(411, 1f)
    @Test fun composer411DpFont15TargetsStay48Dp() = verifyComposer(411, 1.5f)

    private fun verifyComposer(width: Int, fontScale: Float) {
        val viewModel =
            ChatDetailViewModel(
                chatRepository = InMemoryChatRepository(),
                roomId = "room-composer-$width-$fontScale",
                currentUserId = "user-me",
                currentUserName = "Me",
            )
        val suppliedDensity = Density(2f, fontScale)
        var observedScale = 0f
        var visualHeightDp = 0f
        var touchHeightDp = 0f

        composeRule.setContent {
            val currentConfiguration = LocalConfiguration.current
            val configuration = remember(currentConfiguration, width, fontScale) {
                Configuration(currentConfiguration).apply {
                    screenWidthDp = width
                    this.fontScale = fontScale
                }
            }
            CompositionLocalProvider(
                LocalDensity provides suppliedDensity,
                LocalConfiguration provides configuration,
            ) {
                TestAppTheme {
                    val scale = RedCodeThemeTokens.visualScale
                    val visualHeight = RedCodeThemeTokens.sizing.composerHeight.value
                    val touchHeight = RedCodeThemeTokens.sizing.composerTouchTarget.value
                    SideEffect {
                        observedScale = scale
                        visualHeightDp = visualHeight
                        touchHeightDp = touchHeight
                    }
                    Box(Modifier.width(width.dp).fillMaxHeight()) {
                        ChatDetailScreen(
                            summary =
                                ChatSummary(
                                    roomId = "room-composer-$width-$fontScale",
                                    title = "Composer touch test",
                                    roomType = ChatRoomType.Direct,
                                    lastMessagePreview = "",
                                ),
                            viewModel = viewModel,
                            onBack = {},
                        )
                    }
                }
            }
        }
        composeRule.waitForIdle()
        composeRule.runOnIdle {
            assertEquals(1f, observedScale, 0f)
            assertEquals(40f, visualHeightDp, 0f)
            assertEquals(48f, touchHeightDp, 0f)
        }

        val density = suppliedDensity.density
        val voice = bounds("composer-voice")
        val input = bounds("message-input-touch-target")
        val emoji = bounds("emoji-toggle")
        val more = bounds("composer-more")
        assertAtLeast48Dp("voice width=$width font=$fontScale", voice.height, density)
        assertAtLeast48Dp("input width=$width font=$fontScale", input.height, density)
        assertAtLeast48Dp("emoji width=$width font=$fontScale", emoji.width, density)
        assertAtLeast48Dp("more width=$width font=$fontScale", more.width, density)
        // ui-v3 顺序：左侧“＋”、中间输入框、右侧麦克风与表情。
        assertTrue("More target must not overlap input", more.right <= input.left)
        assertTrue("Input target must not overlap voice", input.right <= voice.left)
        assertTrue("Voice and emoji targets must remain separate", voice.right <= emoji.left)
        assertEquals(0f, (input.left - more.right) / density, 0.01f)
        assertEquals(0f, (voice.left - input.right) / density, 0.01f)
        assertEquals(0f, (emoji.left - voice.right) / density, 0.01f)
        val expectedScale = 1f
        val visualSize = 40f
        val visualInset = (48f - visualSize) / 2f
        assertEquals(width - 144f - 16f * expectedScale, input.width / density, 0.6f)
        val surfaces = composeRule.onAllNodesWithTag("composer-icon-surface", useUnmergedTree = true).fetchSemanticsNodes()
        assertEquals(3, surfaces.size)
        if (width == 360 && fontScale == 1f) {
            val voiceSurface = composeRule.onAllNodesWithTag("composer-icon-surface", useUnmergedTree = true)
                .fetchSemanticsNodes().indices.sortedBy { composeRule.onAllNodesWithTag("composer-icon-surface", useUnmergedTree = true)[it].fetchSemanticsNode().boundsInRoot.left }[1]
            val voicePixels = composeRule.onAllNodesWithTag("composer-icon-surface", useUnmergedTree = true)[voiceSurface].captureToImage().toPixelMap()
            assertEquals(Color(0xFF00C2B3), voicePixels[voicePixels.width / 2, 4])
            val inputPixels = composeRule.onNodeWithTag("message-input").captureToImage().toPixelMap()
            assertEquals(Color(0xFFF2F5F5), inputPixels[inputPixels.width - 12, inputPixels.height / 2])
        }
        surfaces.forEach {
            assertEquals(visualSize, it.boundsInRoot.width / density, 0.6f)
            assertEquals(visualSize, it.boundsInRoot.height / density, 0.6f)
        }
        val visualBounds = surfaces.map { it.boundsInRoot }.sortedBy { it.left }
        assertEquals(visualInset, (input.left - visualBounds[0].right) / density, 0.6f)
        assertEquals(visualInset, (visualBounds[1].left - input.right) / density, 0.6f)
        assertEquals(visualInset * 2f, (visualBounds[2].left - visualBounds[1].right) / density, 0.6f)

        tapEdge("emoji-toggle", right = true)
        composeRule.onNodeWithTag("emoji-panel").assertIsDisplayed()
        tapEdge("composer-more", right = false)
        composeRule.onNodeWithTag("composer-more-panel").assertIsDisplayed()
        composeRule.onNodeWithTag("emoji-panel").assertDoesNotExist()

        tapEdge("composer-voice", right = true)
        val record = bounds("voice-record-button")
        assertAtLeast48Dp("voice record width=$width font=$fontScale", record.height, density)
        tapEdge("composer-voice", right = false)

        viewModel.onDraftChange("edge send")
        composeRule.waitForIdle()
        val send = bounds("send-message")
        assertAtLeast48Dp("send width=$width font=$fontScale", send.width, density)
        val sendSurface = bounds("composer-send-surface")
        val emojiSurface = composeRule.onAllNodesWithTag("composer-icon-surface", true)
            .fetchSemanticsNodes().maxBy { it.boundsInRoot.left }.boundsInRoot
        assertEquals(visualSize, sendSurface.width / density, 0.6f)
        assertEquals(visualSize, sendSurface.height / density, 0.6f)
        assertEquals(visualInset * 2f, (sendSurface.left - emojiSurface.right) / density, 0.6f)
        tapEdge("send-message", right = false)
        composeRule.waitUntil(timeoutMillis = 5_000) {
            viewModel.uiState.value.messages.any { it.text == "edge send" }
        }

        viewModel.onDraftChange("第一行消息\n第二行消息\n第三行消息")
        composeRule.waitForIdle()
        val layouts = mutableListOf<TextLayoutResult>()
        composeRule.onNodeWithTag("message-input").performSemanticsAction(SemanticsActions.GetTextLayoutResult) { it(layouts) }
        assertEquals(3, layouts.single().lineCount)
        assertTrue("Multiline input must grow above its minimum", bounds("message-input").height / density > 48f)
        assertTrue("Text layout must not overflow vertically", !layouts.single().didOverflowHeight)
        assertTrue("Text must fit inside the padded field", layouts.single().getLineBottom(2) <= bounds("message-input-touch-target").height - 14f * density + 1f)
        viewModel.onDraftChange("")
        composeRule.waitForIdle()

        composeRule.onNodeWithTag("message-input-touch-target").performTouchInput {
            click(Offset(input.width / 2f, 1f))
        }
        composeRule.onNodeWithTag("message-input").assertIsFocused()
        if (width == 360 && fontScale == 1f) {
            val inputPixels = composeRule.onNodeWithTag("message-input").captureToImage().toPixelMap()
            assertEquals(Color(0xFFE5F3EF), inputPixels[inputPixels.width - 12, inputPixels.height / 2])
        }
    }

    private fun assertAtLeast48Dp(label: String, pixels: Float, density: Float) {
        assertTrue("$label touch target is smaller than 48dp: ${pixels / density}dp", pixels / density >= 48f)
    }

    private fun bounds(tag: String) =
        composeRule.onNodeWithTag(tag, useUnmergedTree = true).fetchSemanticsNode().boundsInRoot

    private fun tapEdge(tag: String, right: Boolean) {
        val target = bounds(tag)
        composeRule.onNodeWithTag(tag, useUnmergedTree = true).performTouchInput {
            val x = if (right) target.width - 1f else 1f
            click(Offset(x, target.height / 2f))
        }
    }
}
