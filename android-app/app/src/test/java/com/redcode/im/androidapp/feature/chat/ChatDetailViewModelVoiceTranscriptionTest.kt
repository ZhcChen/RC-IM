package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ChatDetailViewModelVoiceTranscriptionTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun transcribeVoice_successKeepsDraftAndExposesText() =
        runTest {
            val transcriber = FakeVoiceTranscriber(Result.success(" 你好，世界 "))
            val viewModel = viewModel(transcriber)
            backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
                viewModel.uiState.collect()
            }

            viewModel.onDraftChange("已有内容")
            viewModel.transcribeVoice("/tmp/voice-1.m4a")
            advanceUntilIdle()

            assertEquals("已有内容", viewModel.uiState.value.draft)
            assertEquals(
                VoiceTranscriptionPhase.Success,
                viewModel.uiState.value.voiceTranscription.phase,
            )
            assertEquals("你好，世界", viewModel.uiState.value.voiceTranscription.text)
            assertEquals(listOf(0.25f, 0.8f), transcriber.progressValues)
            assertTrue(transcriber.audioPaths.single().endsWith("voice-1.m4a"))

            viewModel.sendVoiceTranscription()
            advanceUntilIdle()

            assertEquals("", viewModel.uiState.value.draft)
            assertTrue(
                viewModel.uiState.value.messages.any { it.text == "已有内容 你好，世界" },
            )
            assertEquals(
                VoiceTranscriptionPhase.Idle,
                viewModel.uiState.value.voiceTranscription.phase,
            )
        }

    @Test
    fun transcribeVoice_failureKeepsDraftAndShowsError() =
        runTest {
            val transcriber =
                FakeVoiceTranscriber(
                    Result.failure(VoiceTranscriptionException("模型加载失败")),
                )
            val viewModel = viewModel(transcriber)
            backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
                viewModel.uiState.collect()
            }
            viewModel.onDraftChange("草稿保留")

            viewModel.transcribeVoice("/tmp/voice-2.m4a")
            advanceUntilIdle()

            assertEquals("草稿保留", viewModel.uiState.value.draft)
            assertEquals(
                VoiceTranscriptionPhase.Error,
                viewModel.uiState.value.voiceTranscription.phase,
            )
            assertEquals("模型加载失败", viewModel.uiState.value.errorMessage)
        }

    @Test
    fun transcribeVoice_blankResultIsTreatedAsErrorWithoutClearingDraft() =
        runTest {
            val transcriber = FakeVoiceTranscriber(Result.success("   "))
            val viewModel = viewModel(transcriber)
            backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
                viewModel.uiState.collect()
            }

            viewModel.transcribeVoice("/tmp/voice-3.m4a")
            advanceUntilIdle()

            assertEquals("", viewModel.uiState.value.draft)
            assertEquals(
                VoiceTranscriptionPhase.Error,
                viewModel.uiState.value.voiceTranscription.phase,
            )
            assertEquals("未识别到语音内容，请重试", viewModel.uiState.value.errorMessage)
        }

    @Test
    fun dismissVoiceTranscription_returnsToIdle() =
        runTest {
            val viewModel =
                viewModel(
                    FakeVoiceTranscriber(
                        Result.failure(VoiceTranscriptionException("失败")),
                    ),
                )
            backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
                viewModel.uiState.collect()
            }
            viewModel.transcribeVoice("/tmp/voice-4.m4a")
            advanceUntilIdle()

            viewModel.dismissVoiceTranscription()
            advanceUntilIdle()

            assertEquals(VoiceTranscriptionPhase.Idle, viewModel.uiState.value.voiceTranscription.phase)
            assertEquals(null, viewModel.uiState.value.errorMessage)
        }

    @Test
    fun dismissVoiceTranscription_successKeepsDraftUnchanged() =
        runTest {
            val viewModel = viewModel(FakeVoiceTranscriber(Result.success("你好")))
            backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
                viewModel.uiState.collect()
            }
            viewModel.onDraftChange("已有")

            viewModel.transcribeVoice("/tmp/voice-7.m4a")
            advanceUntilIdle()
            assertEquals(VoiceTranscriptionPhase.Success, viewModel.uiState.value.voiceTranscription.phase)

            viewModel.dismissVoiceTranscription()
            advanceUntilIdle()

            assertEquals("已有", viewModel.uiState.value.draft)
            assertEquals(VoiceTranscriptionPhase.Idle, viewModel.uiState.value.voiceTranscription.phase)
        }

    @Test
    fun transcribeVoice_preparesModelBeforeTranscribing() =
        runTest {
            val transcriber =
                FakeVoiceTranscriber(
                    result = Result.success("你好"),
                    modelReady = false,
                )
            val viewModel = viewModel(transcriber)
            backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
                viewModel.uiState.collect()
            }

            viewModel.transcribeVoice("/tmp/voice-5.m4a")
            advanceUntilIdle()

            assertEquals(1, transcriber.prepareCalls)
            assertEquals(listOf(0.25f, 0.5f, 1f), transcriber.prepareProgressValues)
            assertEquals("", viewModel.uiState.value.draft)
            assertEquals("你好", viewModel.uiState.value.voiceTranscription.text)
            assertEquals(
                VoiceTranscriptionPhase.Success,
                viewModel.uiState.value.voiceTranscription.phase,
            )

            viewModel.sendVoiceTranscription()
            advanceUntilIdle()

            assertEquals("", viewModel.uiState.value.draft)
            assertTrue(viewModel.uiState.value.messages.any { it.text == "你好" })
        }

    @Test
    fun transcribeVoice_prepareFailureShowsError() =
        runTest {
            val transcriber =
                FakeVoiceTranscriber(
                    result = Result.success("你好"),
                    modelReady = false,
                    prepareFailure = IllegalStateException("下载失败"),
                )
            val viewModel = viewModel(transcriber)
            backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
                viewModel.uiState.collect()
            }

            viewModel.transcribeVoice("/tmp/voice-6.m4a")
            advanceUntilIdle()

            assertEquals("下载失败", viewModel.uiState.value.errorMessage)
            assertEquals(
                VoiceTranscriptionPhase.Error,
                viewModel.uiState.value.voiceTranscription.phase,
            )
        }

    @Test
    fun transcribeVoiceMessage_transcribesCachesAndTogglesExpansion() =
        runTest {
            val tempAudio = java.io.File.createTempFile("voice-msg-", ".wav")
            tempAudio.writeBytes(ByteArray(64))
            try {
                val transcriber = FakeVoiceTranscriber(Result.success("Hola amigo"))
                val cache = InMemoryVoiceTranscriptCacheStore()
                val viewModel =
                    ChatDetailViewModel(
                        chatRepository = InMemoryChatRepository(),
                        roomId = "room-general",
                        currentUserId = "user-me",
                        currentUserName = "Me",
                        voiceTranscriber = transcriber,
                        voiceTranscriptCacheStore = cache,
                    )
                backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
                    viewModel.uiState.collect()
                }
                val attachment =
                    com.redcode.im.androidapp.core.model.MessageAttachment(
                        key = "voice/msg-101.m4a",
                        name = "voice.m4a",
                        mime = "audio/mp4",
                        size = 64L,
                        durationMs = 3200,
                        localPath = tempAudio.absolutePath,
                    )

                viewModel.transcribeVoiceMessage(attachment)
                advanceUntilIdle()

                val first = viewModel.uiState.value.voiceMessageTranscripts[attachment.key]
                assertEquals(VoiceMessageTranscriptPhase.Success, first?.phase)
                assertEquals("Hola amigo", first?.text)
                assertEquals(true, first?.expanded)
                assertEquals("Hola amigo", cache.get(attachment.key))
                assertEquals(1, transcriber.audioPaths.size)

                // 再次点击收起，不重复调用推理
                viewModel.transcribeVoiceMessage(attachment)
                advanceUntilIdle()
                assertEquals(false, viewModel.uiState.value.voiceMessageTranscripts[attachment.key]?.expanded)
                assertEquals(1, transcriber.audioPaths.size)

                // 再次点击重新展开，仍复用缓存
                viewModel.transcribeVoiceMessage(attachment)
                advanceUntilIdle()
                assertEquals(true, viewModel.uiState.value.voiceMessageTranscripts[attachment.key]?.expanded)
                assertEquals(1, transcriber.audioPaths.size)
            } finally {
                tempAudio.delete()
            }
        }

    private fun viewModel(transcriber: VoiceTranscriber): ChatDetailViewModel =
        ChatDetailViewModel(
            chatRepository = InMemoryChatRepository(),
            roomId = "room-general",
            currentUserId = "user-me",
            currentUserName = "Me",
            voiceTranscriber = transcriber,
        )

    private class FakeVoiceTranscriber(
        private val result: Result<String>,
        private val modelReady: Boolean = true,
        private val prepareFailure: Throwable? = null,
    ) : VoiceTranscriber {
        val audioPaths = mutableListOf<String>()
        val progressValues = mutableListOf<Float>()
        var prepareCalls = 0
        val prepareProgressValues = mutableListOf<Float>()

        override fun isModelReady(): Boolean = modelReady

        override suspend fun prepareModel(onProgress: (Float) -> Unit) {
            prepareCalls += 1
            if (prepareFailure != null) throw prepareFailure
            onProgress(0.25f)
            onProgress(0.5f)
            prepareProgressValues += 0.25f
            prepareProgressValues += 0.5f
            onProgress(1f)
            prepareProgressValues += 1f
        }

        override suspend fun transcribe(
            audioPath: String,
            onProgress: (Float) -> Unit,
        ): String {
            audioPaths += audioPath
            onProgress(0.25f)
            onProgress(0.8f)
            progressValues += 0.25f
            progressValues += 0.8f
            return result.getOrThrow()
        }
    }
}
