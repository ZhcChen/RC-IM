package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performClick
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.feature.chat.ChatDetailScreen
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import org.junit.Rule
import org.junit.Test

class CameraCaptureUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun chatDetailOffersPhotoAndVideoCaptureEntries() {
        val viewModel =
            ChatDetailViewModel(
                chatRepository = InMemoryChatRepository(),
                roomId = "room-general",
                currentUserId = "user-me",
                currentUserName = "Me",
            )

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(
                    summary =
                        ChatSummary(
                            roomId = "room-general",
                            title = "相机入口测试",
                            roomType = ChatRoomType.Group,
                            lastMessagePreview = "",
                        ),
                    viewModel = viewModel,
                    onBack = {},
                )
            }
        }

        composeRule.onNodeWithTag("composer-more").performClick()
        composeRule.onNodeWithTag("camera-photo").assertIsDisplayed()
        composeRule.onNodeWithTag("camera-video").assertIsDisplayed()
    }
}
