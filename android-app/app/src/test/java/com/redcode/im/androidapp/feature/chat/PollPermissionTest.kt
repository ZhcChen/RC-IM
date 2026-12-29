package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.*
import com.redcode.im.androidapp.data.polls.*
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.settings.SettingsRepository
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.*
import kotlinx.coroutines.ExperimentalCoroutinesApi
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class PollPermissionTest {
    @get:Rule val main = MainDispatcherRule()
    @Test fun creationFailsClosedForRuntimeModesAndRequiresGroup() = runTest {
        var settingsFail = true
        val settings = object : SettingsRepository {
            override val settings = MutableStateFlow(AppSettings())
            override suspend fun refreshGeneralSettings(): AppSettings {
                if (settingsFail) error("offline")
                return settings.value
            }
            override suspend fun setNotificationEnabled(enabled: Boolean) = Unit
            override suspend fun fetchDocument(kind: SettingsDocumentKind): DocumentContent = error("unused")
        }
        var created = 0
        val polls = object : PollRepository {
            override val revision = MutableStateFlow(0L)
            override fun invalidate() { revision.value++ }
            override suspend fun get(id: String): PollSnapshot = error("unused")
            override suspend fun create(roomId: String, question: String, options: List<String>, multiple: Boolean): PollSnapshot {
                created++; assertEquals("Q", question); assertEquals(listOf("A", "B"), options)
                return PollSnapshot(PollInfo("p", roomId, "me", question, multiple), emptyList())
            }
            override suspend fun vote(id: String, options: List<String>) = Unit
            override suspend fun clear(id: String) = Unit
            override suspend fun close(id: String) = Unit
        }
        val vm = ChatDetailViewModel(InMemoryChatRepository(), "room-general", "me", "Me", settingsRepository = settings, pollRepository = polls)
        val listener = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.pollCreationAllowed.collect() }
        runCurrent()
        assertFalse(vm.pollCreationAllowed.value)
        // 用户可在当前会话恢复运行模式校验，无需投票事件或 WebSocket 重连。
        settingsFail = false; vm.retryPollAvailability(); runCurrent()
        assertTrue(vm.pollCreationAllowed.value)
        settings.settings.value = AppSettings(messageRuntime = MessageRuntimeSettings(contentAuditMode = "e2ee"))
        runCurrent()
        assertFalse(vm.pollCreationAllowed.value)
        assertTrue(runCatching { vm.createPoll("Q", listOf("A", "B"), false) }.isFailure)
        settings.settings.value = AppSettings(messageRuntime = MessageRuntimeSettings(serverStorageMode = "relay_only"))
        runCurrent()
        assertFalse(vm.pollCreationAllowed.value)
        assertTrue(runCatching { vm.createPoll("Q", listOf("A", "B"), false) }.isFailure)
        assertEquals(0, created)
        settings.settings.value = AppSettings()
        vm.createPoll(" Q ", listOf(" A ", " B "), false)
        assertEquals(1, created)
        listener.cancel(); vm.close()
        val direct = ChatDetailViewModel(InMemoryChatRepository(), "not-a-group", "me", "Me", settingsRepository = settings, pollRepository = polls)
        assertTrue(runCatching { direct.createPoll("Q", listOf("A", "B"), false) }.isFailure)
        direct.close()
    }
}
