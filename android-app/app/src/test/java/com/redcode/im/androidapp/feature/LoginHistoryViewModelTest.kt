package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.LoginHistoryRecord
import com.redcode.im.androidapp.data.auth.AuthRepository
import com.redcode.im.androidapp.feature.settings.LoginHistoryViewModel
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class LoginHistoryViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun refresh_loadsRecords() =
        runTest {
            val viewModel = LoginHistoryViewModel(FakeLoginHistoryRepository(records()))

            viewModel.refresh()
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertFalse(state.isLoading)
            assertNull(state.errorMessage)
            assertEquals(2, state.records.size)
            assertEquals("Pixel 8 Pro", state.records.first().deviceName)
        }

    @Test
    fun refresh_failureExposesErrorAndRetryRecovers() =
        runTest {
            val repository = FailingLoginHistoryRepository("网络不可用", records())
            val viewModel = LoginHistoryViewModel(repository)

            viewModel.refresh()
            advanceUntilIdle()

            assertEquals("网络不可用", viewModel.uiState.value.errorMessage)

            repository.fail = false
            viewModel.refresh()
            advanceUntilIdle()

            assertNull(viewModel.uiState.value.errorMessage)
            assertEquals(2, viewModel.uiState.value.records.size)
        }

    @Test
    fun refresh_emptyResultShowsEmptyRecords() =
        runTest {
            val viewModel = LoginHistoryViewModel(FakeLoginHistoryRepository(emptyList()))

            viewModel.refresh()
            advanceUntilIdle()

            assertFalse(viewModel.uiState.value.isLoading)
            assertEquals(emptyList<LoginHistoryRecord>(), viewModel.uiState.value.records)
        }

    private fun records(): List<LoginHistoryRecord> =
        listOf(
            LoginHistoryRecord(
                id = "log-1",
                ipAddress = "203.0.113.10",
                loginMethod = "password",
                loginAt = "2026-08-10T08:00:00Z",
                success = true,
                deviceName = "Pixel 8 Pro",
                platform = "android",
            ),
            LoginHistoryRecord(
                id = "log-2",
                ipAddress = "203.0.113.20",
                loginMethod = "password",
                loginAt = "2026-08-09T23:17:00Z",
                success = false,
                failureReason = "密码验证失败",
                deviceName = "Mi MIX 2S",
                platform = "android",
            ),
        )

    private class FakeLoginHistoryRepository(
        private val result: List<LoginHistoryRecord>,
    ) : AuthRepository {
        private val _session = MutableStateFlow<com.redcode.im.androidapp.core.model.AuthSession?>(null)
        override val session: StateFlow<com.redcode.im.androidapp.core.model.AuthSession?> = _session

        override suspend fun login(accountName: String, password: String) = error("不应调用")

        override suspend fun register(accountName: String, password: String, nickname: String) = error("不应调用")

        override suspend fun logout() {
            _session.value = null
        }

        override suspend fun loginHistory(): List<LoginHistoryRecord> = result
    }

    private class FailingLoginHistoryRepository(
        private val failureMessage: String,
        private val result: List<LoginHistoryRecord>,
    ) : AuthRepository {
        var fail = true
        private val _session = MutableStateFlow<com.redcode.im.androidapp.core.model.AuthSession?>(null)
        override val session: StateFlow<com.redcode.im.androidapp.core.model.AuthSession?> = _session

        override suspend fun login(accountName: String, password: String) = error("不应调用")

        override suspend fun register(accountName: String, password: String, nickname: String) = error("不应调用")

        override suspend fun logout() {
            _session.value = null
        }

        override suspend fun loginHistory(): List<LoginHistoryRecord> {
            if (fail) throw IllegalArgumentException(failureMessage)
            return result
        }
    }
}
