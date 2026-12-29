package com.redcode.im.androidapp

import android.app.Activity
import android.app.Instrumentation
import android.content.Intent
import androidx.activity.ComponentActivity
import androidx.compose.ui.test.junit4.createAndroidComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performClick
import androidx.core.content.FileProvider
import androidx.test.espresso.intent.Intents
import androidx.test.espresso.intent.matcher.IntentMatchers.hasAction
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.feature.chat.ChatDetailScreen
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import java.io.File
import org.junit.After
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class AttachmentPickerUiTest {
    @get:Rule
    val composeRule = createAndroidComposeRule<ComponentActivity>()

    @Before
    fun initIntents() {
        Intents.init()
    }

    @After
    fun releaseIntents() {
        Intents.release()
    }

    @Test
    fun pickedDocumentUploadsAsFileAttachment() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val file = File(context.cacheDir, "redcode-media/picker-test.txt")
        file.parentFile?.mkdirs()
        file.writeText("attachment payload")
        val uri =
            FileProvider.getUriForFile(
                context,
                "${context.packageName}.fileprovider",
                file,
            )
        val resultData =
            Intent().apply {
                data = uri
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            }
        Intents.intending(hasAction(Intent.ACTION_OPEN_DOCUMENT))
            .respondWith(Instrumentation.ActivityResult(Activity.RESULT_OK, resultData))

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
                            title = "附件选择测试",
                            roomType = ChatRoomType.Group,
                            lastMessagePreview = "",
                        ),
                    viewModel = viewModel,
                    onBack = {},
                )
            }
        }

        composeRule.onNodeWithTag("composer-more").performClick()
        composeRule.onNodeWithTag("pick-attachment").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            viewModel.uiState.value.messages.any { message ->
                message.parts.any { part ->
                    part.type == MessagePartType.File &&
                        part.attachment?.name == "picker-test.txt"
                }
            }
        }

        assertTrue(file.exists())
        file.delete()
    }
}
