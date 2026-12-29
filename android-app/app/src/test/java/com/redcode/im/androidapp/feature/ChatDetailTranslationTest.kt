package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AppSettings
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageRuntimeSettings
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.data.settings.InMemorySettingsRepository
import com.redcode.im.androidapp.data.settings.SettingsRepository
import com.redcode.im.androidapp.data.translation.TranslationLanguage
import com.redcode.im.androidapp.data.translation.TranslationRepository
import com.redcode.im.androidapp.data.translation.TranslationResult
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.feature.chat.TranslationPhase
import java.time.Instant
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ChatDetailTranslationTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private val incoming =
        ChatMessage(
            id = "m1",
            roomId = "room-general",
            senderId = "user-other",
            senderName = "Other",
            text = "你好，明天见",
            status = MessageStatus.Sent,
            createdAt = Instant.parse("2026-11-03T00:00:00Z"),
        )

    private class StubTranslation(var available: Boolean = true) : TranslationRepository {
        val calls = mutableListOf<String>()

        override suspend fun isAvailable(): Boolean = available

        override suspend fun translate(text: String, source: TranslationLanguage, target: TranslationLanguage) =
            TranslationResult("T:$text", source, target).also { calls += text }
    }

    private fun chatRepository(): ChatRepository =
        object : ChatRepository by InMemoryChatRepository() {
            override fun messages(roomId: String): Flow<List<ChatMessage>> = MutableStateFlow(listOf(incoming))
        }

    private fun settings(e2ee: Boolean): SettingsRepository =
        object : SettingsRepository by InMemorySettingsRepository() {
            override val settings: StateFlow<AppSettings> =
                MutableStateFlow(
                    AppSettings(messageRuntime = MessageRuntimeSettings(contentAuditMode = if (e2ee) "e2ee" else "plaintext")),
                )
        }

    private fun viewModel(
        translation: TranslationRepository?,
        consent: InMemoryUserPreferenceStore = InMemoryUserPreferenceStore(),
        e2ee: Boolean = false,
    ) =
        ChatDetailViewModel(
            chatRepository = chatRepository(),
            roomId = "room-general",
            currentUserId = "user-me",
            currentUserName = "Me",
            settingsRepository = settings(e2ee),
            translationRepository = translation,
            translationConsentStore = consent,
        )

    @Test
    fun translateMessage_withConsentReachesSuccessInUiState() = runTest {
        val stub = StubTranslation()
        val consent = InMemoryUserPreferenceStore().also { it.setTranslationDisclosureAccepted(true) }
        val viewModel = viewModel(stub, consent)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect {} }
        runCurrent()
        assertTrue(viewModel.uiState.value.translation.available)
        assertTrue(viewModel.canTranslate(incoming))

        viewModel.translateMessage(incoming, TranslationLanguage.Zh, TranslationLanguage.En)
        runCurrent()

        val item = viewModel.uiState.value.translation.items.getValue("m1")
        assertEquals(TranslationPhase.Success, item.phase)
        assertEquals("T:你好，明天见", item.text)
        assertNotNull(viewModel.translationFor(incoming))
    }

    @Test
    fun firstTranslation_asksForDisclosureAndSendsNothingUntilConfirmed() = runTest {
        val stub = StubTranslation()
        val viewModel = viewModel(stub)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect {} }
        runCurrent()

        viewModel.translateMessage(incoming, TranslationLanguage.Zh, TranslationLanguage.En)
        runCurrent()
        assertEquals("m1", viewModel.uiState.value.translation.pendingDisclosure?.messageId)
        assertTrue(stub.calls.isEmpty())

        viewModel.confirmTranslationDisclosure()
        runCurrent()

        assertEquals(null, viewModel.uiState.value.translation.pendingDisclosure)
        assertEquals(listOf("你好，明天见"), stub.calls)
    }

    @Test
    fun endToEndEncryptedMode_offersNoTranslationEntry() = runTest {
        val viewModel = viewModel(StubTranslation(), e2ee = true)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect {} }
        runCurrent()

        assertFalse(viewModel.canTranslate(incoming))
    }

    @Test
    fun withoutTranslationRepository_noEntryIsOffered() = runTest {
        val viewModel = viewModel(translation = null)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect {} }
        runCurrent()

        assertFalse(viewModel.canTranslate(incoming))
        assertFalse(viewModel.uiState.value.translation.available)
    }

    @Test
    fun serverUnavailable_hidesTheEntry() = runTest {
        val viewModel = viewModel(StubTranslation(available = false))
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect {} }
        runCurrent()

        assertFalse(viewModel.canTranslate(incoming))
    }
}
