package com.redcode.im.androidapp

import android.Manifest
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTouchInput
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.feature.chat.AudioRecorder
import com.redcode.im.androidapp.feature.chat.AudioRecordingResult
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.feature.chat.ChatDetailScreen
import com.redcode.im.androidapp.feature.chat.SherpaOnnxVoiceTranscriber
import com.redcode.im.androidapp.feature.chat.VoiceTranscriber
import com.redcode.im.androidapp.feature.chat.VoiceTranscriptionPhase
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import java.io.File
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test

class VoiceRecordingUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Before
    fun grantMicrophonePermission() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        if (context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == android.content.pm.PackageManager.PERMISSION_GRANTED) return
        InstrumentationRegistry.getInstrumentation().uiAutomation.grantRuntimePermission(
            context.packageName,
            Manifest.permission.RECORD_AUDIO,
        )
    }

    @Test
    fun voiceRecordingLongPressShowsOverlayAndSendsOnRelease() {
        val recorder = InMemoryAudioRecorder()
        val delegate = InMemoryChatRepository()
        var uploadedPayload: AttachmentUploadPayload? = null
        val repository = object : ChatRepository by delegate {
            override suspend fun uploadAndSendAttachment(
                roomId: String,
                senderId: String,
                senderName: String,
                file: AttachmentUploadPayload,
                type: MessagePartType,
                text: String?,
                quotedMessageId: String?,
                onProgress: (String, Float) -> Unit,
            ): ChatMessage {
                uploadedPayload = file
                return delegate.uploadAndSendAttachment(roomId, senderId, senderName, file, type, text, quotedMessageId, onProgress)
            }
        }
        val viewModel =
            ChatDetailViewModel(
                chatRepository = repository,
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
                            title = "录音测试",
                            roomType = ChatRoomType.Group,
                            lastMessagePreview = "",
                        ),
                    viewModel = viewModel,
                    onBack = {},
                    audioRecorder = recorder,
                )
            }
        }

        composeRule.onNodeWithTag("composer-voice").performClick()
        composeRule.onNodeWithTag("voice-record-button").assertIsDisplayed()
        composeRule.onNodeWithTag("voice-record-button").performTouchInput { down(center) }
        composeRule.mainClock.advanceTimeBy(1_200)
        composeRule.waitForIdle()
        composeRule.runOnIdle {
            assertTrue(recorder.started)
        }
        composeRule.onNodeWithTag("voice-recording-overlay").assertIsDisplayed()
        composeRule.onNodeWithTag("voice-cancel-send").assertIsDisplayed()
        composeRule.onNodeWithTag("voice-transcribe").assertIsDisplayed()
        composeRule.onNodeWithTag("voice-recording-duration").assertIsDisplayed()
        composeRule.onNodeWithTag("voice-record-button").performTouchInput { up() }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            viewModel.uiState.value.messages.any { message ->
                message.parts.any { it.type == MessagePartType.Audio }
            }
        }
        assertTrue(recorder.stopped)
        val payload = checkNotNull(uploadedPayload)
        assertEquals(recorder.outputPath, payload.localPath)
        val recording = File(checkNotNull(payload.localPath))
        assertTrue(recording.isFile)
        assertEquals(listOf<Byte>(0, 1, 2, 3), recording.readBytes().toList())
        assertEquals(recording.readBytes().toList(), payload.bytes.toList())
        assertEquals(1_000, payload.durationMs)
    }

    @Test
    fun voiceRecordingDragToCancelDropsRecording() {
        val recorder = InMemoryAudioRecorder()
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
                            title = "录音测试",
                            roomType = ChatRoomType.Group,
                            lastMessagePreview = "",
                        ),
                    viewModel = viewModel,
                    onBack = {},
                    audioRecorder = recorder,
                )
            }
        }

        composeRule.onNodeWithTag("composer-voice").performClick()
        composeRule.onNodeWithTag("voice-record-button").performTouchInput {
            down(center)
        }
        composeRule.mainClock.advanceTimeBy(1_200)
        composeRule.waitForIdle()
        val buttonBounds =
            composeRule.onNodeWithTag("voice-record-button").fetchSemanticsNode().boundsInRoot
        val cancelCenter =
            composeRule.onNodeWithTag("voice-cancel-send").fetchSemanticsNode().boundsInRoot.center
        composeRule.onNodeWithTag("voice-record-button").performTouchInput {
            moveTo(cancelCenter - buttonBounds.topLeft)
            up()
        }

        composeRule.waitForIdle()
        assertTrue(recorder.started)
        assertTrue(recorder.cancelled)
        assertFalse(
            viewModel.uiState.value.messages.any { message ->
                message.parts.any { it.type == MessagePartType.Audio }
            },
        )
    }

    @Test
    fun voiceRecordingDragToTranscribeSendsMessage() {
        val recorder = InMemoryAudioRecorder()
        val viewModel =
            ChatDetailViewModel(
                chatRepository = InMemoryChatRepository(),
                roomId = "room-general",
                currentUserId = "user-me",
                currentUserName = "Me",
                voiceTranscriber = FakeVoiceTranscriber("你好，世界"),
            )

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(
                    summary =
                        ChatSummary(
                            roomId = "room-general",
                            title = "录音测试",
                            roomType = ChatRoomType.Group,
                            lastMessagePreview = "",
                        ),
                    viewModel = viewModel,
                    onBack = {},
                    audioRecorder = recorder,
                )
            }
        }

        composeRule.onNodeWithTag("composer-voice").performClick()
        composeRule.onNodeWithTag("voice-record-button").performTouchInput {
            down(center)
        }
        composeRule.mainClock.advanceTimeBy(1_200)
        composeRule.waitForIdle()
        val buttonBounds =
            composeRule.onNodeWithTag("voice-record-button").fetchSemanticsNode().boundsInRoot
        val transcribeCenter =
            composeRule.onNodeWithTag("voice-transcribe").fetchSemanticsNode().boundsInRoot.center
        composeRule.onNodeWithTag("voice-record-button").performTouchInput {
            moveTo(transcribeCenter - buttonBounds.topLeft)
            up()
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            viewModel.uiState.value.voiceTranscription.phase == VoiceTranscriptionPhase.Success
        }
        composeRule.onNodeWithTag("voice-recording-overlay").assertIsDisplayed()
        composeRule.onNodeWithTag("voice-transcription-panel").assertIsDisplayed()
        composeRule.onNodeWithTag("voice-transcription-send").assertIsDisplayed()
        composeRule.runOnIdle {
            assertTrue(viewModel.uiState.value.draft.isEmpty())
            assertEquals("你好，世界", viewModel.uiState.value.voiceTranscription.text)
        }
        composeRule.onNodeWithTag("voice-transcription-send").performClick()

        composeRule.waitUntil(timeoutMillis = 5_000) {
            viewModel.uiState.value.messages.any { it.text == "你好，世界" }
        }
        composeRule.onNodeWithTag("voice-recording-overlay").assertDoesNotExist()
        composeRule.runOnIdle {
            assertTrue(viewModel.uiState.value.draft.isEmpty())
        }
    }

    @Test
    fun voiceRecordingTranscribeCancelSendKeepsDraftAndReturnsToVoiceMode() {
        val recorder = InMemoryAudioRecorder()
        val viewModel =
            ChatDetailViewModel(
                chatRepository = InMemoryChatRepository(),
                roomId = "room-general",
                currentUserId = "user-me",
                currentUserName = "Me",
                voiceTranscriber = FakeVoiceTranscriber("你好，世界"),
            )

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(
                    summary =
                        ChatSummary(
                            roomId = "room-general",
                            title = "录音测试",
                            roomType = ChatRoomType.Group,
                            lastMessagePreview = "",
                        ),
                    viewModel = viewModel,
                    onBack = {},
                    audioRecorder = recorder,
                )
            }
        }

        composeRule.onNodeWithTag("composer-voice").performClick()
        composeRule.onNodeWithTag("voice-record-button").performTouchInput {
            down(center)
        }
        composeRule.mainClock.advanceTimeBy(1_200)
        composeRule.waitForIdle()
        val buttonBounds =
            composeRule.onNodeWithTag("voice-record-button").fetchSemanticsNode().boundsInRoot
        val transcribeCenter =
            composeRule.onNodeWithTag("voice-transcribe").fetchSemanticsNode().boundsInRoot.center
        composeRule.onNodeWithTag("voice-record-button").performTouchInput {
            moveTo(transcribeCenter - buttonBounds.topLeft)
            up()
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            viewModel.uiState.value.voiceTranscription.phase == VoiceTranscriptionPhase.Success
        }
        composeRule.onNodeWithTag("voice-transcription-cancel-send").performClick()
        composeRule.waitForIdle()

        composeRule.onNodeWithTag("voice-recording-overlay").assertDoesNotExist()
        composeRule.onNodeWithTag("voice-record-button").assertIsDisplayed()
        composeRule.runOnIdle {
            assertTrue(viewModel.uiState.value.draft.isEmpty())
            assertEquals(
                VoiceTranscriptionPhase.Idle,
                viewModel.uiState.value.voiceTranscription.phase,
            )
        }
    }

    @Test
    fun voiceRecordingDragToTranscribeWithRealSherpaSendsMessage() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val transcriber = SherpaOnnxVoiceTranscriber(context)
        runBlocking {
            if (!transcriber.isModelReady()) {
                transcriber.prepareModel { }
            }
        }
        val recorder = BundledAudioRecorder()
        val viewModel =
            ChatDetailViewModel(
                chatRepository = InMemoryChatRepository(),
                roomId = "room-general",
                currentUserId = "user-me",
                currentUserName = "Me",
                voiceTranscriber = transcriber,
            )

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(
                    summary =
                        ChatSummary(
                            roomId = "room-general",
                            title = "录音测试",
                            roomType = ChatRoomType.Group,
                            lastMessagePreview = "",
                        ),
                    viewModel = viewModel,
                    onBack = {},
                    audioRecorder = recorder,
                )
            }
        }

        composeRule.onNodeWithTag("composer-voice").performClick()
        composeRule.onNodeWithTag("voice-record-button").performTouchInput {
            down(center)
        }
        composeRule.mainClock.advanceTimeBy(1_200)
        composeRule.waitForIdle()
        val buttonBounds =
            composeRule.onNodeWithTag("voice-record-button").fetchSemanticsNode().boundsInRoot
        val transcribeCenter =
            composeRule.onNodeWithTag("voice-transcribe").fetchSemanticsNode().boundsInRoot.center
        composeRule.onNodeWithTag("voice-record-button").performTouchInput {
            moveTo(transcribeCenter - buttonBounds.topLeft)
            up()
        }

        composeRule.waitUntil(timeoutMillis = 30_000) {
            viewModel.uiState.value.voiceTranscription.phase == VoiceTranscriptionPhase.Success
        }
        composeRule.onNodeWithTag("voice-recording-overlay").assertIsDisplayed()
        composeRule.onNodeWithTag("voice-transcription-panel").assertIsDisplayed()
        composeRule.onNodeWithTag("voice-transcription-send").performClick()

        composeRule.waitUntil(timeoutMillis = 5_000) {
            viewModel.uiState.value.messages.size > 1
        }
        composeRule.runOnIdle {
            assertTrue(viewModel.uiState.value.draft.isEmpty())
            assertEquals(
                VoiceTranscriptionPhase.Idle,
                viewModel.uiState.value.voiceTranscription.phase,
            )
        }
    }

    private class InMemoryAudioRecorder : AudioRecorder {
        var started = false
        var stopped = false
        var cancelled = false
        var outputPath: String? = null
            private set

        override suspend fun start(outputPath: String) {
            started = true
            this.outputPath = outputPath
            File(outputPath).parentFile?.mkdirs()
            File(outputPath).writeBytes(byteArrayOf(0, 1, 2, 3))
        }

        override suspend fun stop(): AudioRecordingResult {
            stopped = true
            return AudioRecordingResult(
                path = outputPath ?: error("录音未开始"),
                durationMs = 1_000L,
            )
        }

        override fun cancel() {
            cancelled = true
        }
    }

    private class BundledAudioRecorder : AudioRecorder {
        var started = false
        var stopped = false
        private var outputPath: String? = null

        override suspend fun start(outputPath: String) {
            started = true
            this.outputPath = outputPath
            File(outputPath).parentFile?.mkdirs()
            InstrumentationRegistry.getInstrumentation().context.assets
                .open("sherpa-bilingual-voice-test.m4a")
                .use { input ->
                    File(outputPath).outputStream().use { output -> input.copyTo(output) }
                }
        }

        override suspend fun stop(): AudioRecordingResult {
            stopped = true
            return AudioRecordingResult(
                path = outputPath ?: error("录音未开始"),
                durationMs = 1_000L,
            )
        }

        override fun cancel() = Unit
    }

    private class FakeVoiceTranscriber(
        private val text: String,
    ) : VoiceTranscriber {
        override suspend fun transcribe(
            audioPath: String,
            onProgress: (Float) -> Unit,
        ): String {
            onProgress(0.5f)
            return text
        }
    }
}
