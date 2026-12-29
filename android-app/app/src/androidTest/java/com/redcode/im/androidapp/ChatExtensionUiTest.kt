package com.redcode.im.androidapp

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertTextContains
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.click
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.performTouchInput
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.feature.chat.ChatConversationDetailScreen
import com.redcode.im.androidapp.feature.chat.ChatDetailAction
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.feature.chat.ChatDetailScreen
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import org.junit.Rule
import org.junit.Test

class ChatExtensionUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun chatDetailEmojiPanelInsertsDraft() {
        val viewModel = viewModel()

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(summary = summary(), viewModel = viewModel, onBack = {})
            }
        }

        composeRule.onNodeWithTag("emoji-toggle").performClick()
        composeRule.onNodeWithTag("emoji-panel").assertIsDisplayed()
        composeRule.onNodeWithTag("emoji-item-0").performClick()

        composeRule.onNodeWithTag("message-input").assertTextContains("😀")
    }

    @Test
    fun chatDetailStickerPanelCanSendDefaultSticker() {
        val viewModel = viewModel()

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(summary = summary(), viewModel = viewModel, onBack = {})
            }
        }

        composeRule.onNodeWithTag("emoji-toggle").performClick()
        composeRule.onNodeWithTag("emoji-panel").assertIsDisplayed()
        composeRule.onNodeWithTag("sticker-toggle").performClick()
        composeRule.onNodeWithTag("sticker-panel").assertIsDisplayed()
        composeRule.onNodeWithTag("sticker-item-redcode-ok").performClick()
        composeRule.waitForIdle()

        composeRule.onNodeWithText("[图片]", substring = true).assertDoesNotExist()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching {
                composeRule.onNodeWithTag("media-image-${"emoji-items/redcode-ok.gif".hashCode()}").assertIsDisplayed()
            }.isSuccess
        }
        composeRule
            .onNodeWithTag("media-image-${"emoji-items/redcode-ok.gif".hashCode()}")
            .assertIsDisplayed()
    }

    @Test
    fun chatComposerPanelsAreMutuallyExclusiveAndExposeVoice() {
        val viewModel = viewModel()

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(summary = summary(), viewModel = viewModel, onBack = {})
            }
        }

        composeRule.onNodeWithTag("composer-voice").assertIsDisplayed()
        composeRule.onNodeWithTag("emoji-panel").assertDoesNotExist()
        composeRule.onNodeWithTag("composer-more-panel").assertDoesNotExist()

        composeRule.onNodeWithTag("emoji-toggle").performClick()
        waitForTag("emoji-panel")
        composeRule.onNodeWithTag("composer-more-panel").assertDoesNotExist()

        composeRule.onNodeWithTag("composer-more").performClick()
        waitForTag("composer-more-panel")
        waitForTagGone("emoji-panel")

        composeRule.onNodeWithTag("emoji-toggle").performClick()
        waitForTag("emoji-panel")
        waitForTagGone("composer-more-panel")

        composeRule.onNodeWithTag("emoji-toggle").performClick()
        waitForTagGone("emoji-panel")
    }

    @Test
    fun chatComposerPanelsCloseOnMessageTimelineTap() {
        val viewModel = viewModel()

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(summary = summary(), viewModel = viewModel, onBack = {})
            }
        }

        composeRule.onNodeWithTag("emoji-toggle").performClick()
        waitForTag("emoji-panel")
        composeRule.onNodeWithTag("message-timeline").performTouchInput { click() }
        waitForTagGone("emoji-panel")

        composeRule.onNodeWithTag("composer-more").performClick()
        waitForTag("composer-more-panel")
        composeRule.onNodeWithTag("message-timeline").performTouchInput { click() }
        waitForTagGone("composer-more-panel")
    }

    @Test
    fun composerPlusSwitchesToSendWhileDraftHasContent() {
        val viewModel = viewModel()

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(summary = summary(), viewModel = viewModel, onBack = {})
            }
        }

        composeRule.onNodeWithTag("composer-more").assertIsDisplayed()
        composeRule.onNodeWithTag("send-message").assertDoesNotExist()

        composeRule.onNodeWithTag("message-input").performTextInput(" ")
        composeRule.onNodeWithTag("send-message").assertIsDisplayed()
        composeRule.onNodeWithTag("composer-more").assertDoesNotExist()

        composeRule.onNodeWithTag("message-input").performTextInput("hello")
        composeRule.onNodeWithTag("send-message").performClick()
        composeRule.waitForIdle()

        composeRule.onNodeWithTag("send-message").assertDoesNotExist()
        composeRule.onNodeWithTag("composer-more").assertIsDisplayed()
    }

    @Test
    fun chatDetailSettingsToggleLocalPreferences() {
        val viewModel = viewModel()

        composeRule.setContent {
            RedCodeTheme {
                var actionsOpen by remember { mutableStateOf(false) }
                var action by remember { mutableStateOf<ChatDetailAction?>(null) }
                Box(modifier = Modifier.fillMaxSize()) {
                    ChatDetailScreen(
                        summary = summary(),
                        viewModel = viewModel,
                        onBack = {},
                        onOpenConversationDetail = { actionsOpen = true },
                        pendingAction = action,
                        onActionConsumed = { action = null },
                    )
                    if (actionsOpen) {
                        ChatConversationDetailScreen(
                            summary = summary(),
                            onBack = { actionsOpen = false },
                            onOpenSearch = {
                                actionsOpen = false
                                action = ChatDetailAction.Search
                            },
                            onOpenChatSettings = {
                                actionsOpen = false
                                action = ChatDetailAction.Settings
                            },
                            onClearHistory = {
                                actionsOpen = false
                                action = ChatDetailAction.ClearHistory
                            },
                        )
                    }
                }
            }
        }

        composeRule.onNodeWithTag("chat-actions-more").performClick()
        waitForTag("chat-conversation-detail")
        composeRule.onNodeWithTag("chat-settings-open").performClick()
        composeRule.onNodeWithTag("chat-background-cycle").performClick()
        composeRule.onNodeWithTag("chat-font-cycle").performClick()
        composeRule.onNodeWithTag("chat-enter-to-send-toggle").performClick()
        composeRule.onNodeWithTag("chat-auto-download-toggle").performClick()

        composeRule.onNodeWithText("背景：暖色").assertIsDisplayed()
        composeRule.onNodeWithText("字体：120%").assertIsDisplayed()
        composeRule.onNodeWithText("回车发送：已开启").assertIsDisplayed()
        composeRule.onNodeWithText("自动下载：已开启").assertIsDisplayed()
    }

    private fun viewModel(): ChatDetailViewModel =
        ChatDetailViewModel(
            chatRepository = InMemoryChatRepository(),
            roomId = "room-general",
            currentUserId = "user-me",
            currentUserName = "Me",
        )

    private fun summary(): ChatSummary =
        ChatSummary(
            roomId = "room-general",
            title = "聊天扩展测试",
            roomType = ChatRoomType.Group,
            lastMessagePreview = "",
        )

    private fun waitForTag(tag: String) {
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag(tag).assertExists() }.isSuccess
        }
    }

    private fun waitForTagGone(tag: String) {
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag(tag).assertDoesNotExist() }.isSuccess
        }
    }
}
