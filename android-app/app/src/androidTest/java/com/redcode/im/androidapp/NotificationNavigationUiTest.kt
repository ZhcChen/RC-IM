package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.di.AppContainer
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import java.time.Instant
import kotlinx.coroutines.runBlocking
import org.junit.Rule
import org.junit.Test

class NotificationNavigationUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun notificationChatOpensChatDetailDirectly() {
        val authRepository = InMemoryAuthRepository()
        runBlocking { authRepository.register("tester", "password1") }
        val container =
            AppContainer(
                environment = RedCodeEnvironment.localEmulator(),
                authRepositoryOverride = authRepository,
                chatRepositoryOverride = InMemoryChatRepository(),
                contactsRepositoryOverride = InMemoryContactsRepository(),
                roomRepositoryOverride = InMemoryRoomRepository(),
            )

        composeRule.setContent {
            RedCodeTheme {
                RedCodeApp(
                    container = container,
                    notificationChat =
                        ChatSummary(
                            roomId = "room-notification",
                            title = "通知跳转会话",
                            roomType = ChatRoomType.Group,
                            lastMessagePreview = "新消息",
                            updatedAt = Instant.now(),
                        ),
                )
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("chat-detail").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("chat-detail").assertIsDisplayed()
        composeRule.onNodeWithText("通知跳转会话").assertIsDisplayed()
    }
}
