package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.data.auth.AuthRepository
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.feature.settings.DeactivateViewModel
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class DeactivateViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun submit_requiresExactConfirmationAndAgreement() =
        runTest {
            val repository = InMemoryAuthRepository().apply { register("tester", "password1", "Tester") }
            val viewModel = DeactivateViewModel(repository)

            viewModel.onConfirmationChange("注销账号")
            assertFalse(viewModel.uiState.value.canSubmit)

            viewModel.onAgreedChange(true)
            assertTrue(viewModel.uiState.value.canSubmit)

            viewModel.submit()
            advanceUntilIdle()

            assertTrue(viewModel.uiState.value.isSuccess)
            assertFalse(viewModel.uiState.value.isSubmitting)
            assertTrue(repository.session.value != null)
        }

    @Test
    fun submit_ignoresMismatchedConfirmation() {
        val repository = InMemoryAuthRepository()
        val viewModel = DeactivateViewModel(repository)
        viewModel.onConfirmationChange("注销")
        viewModel.onAgreedChange(true)

        viewModel.submit()

        assertFalse(viewModel.uiState.value.isSubmitting)
        assertEquals(null, viewModel.uiState.value.errorMessage)
    }

    @Test
    fun submit_failureKeepsDraftForRetry() =
        runTest {
            val repository = FailingAuthRepository("注销请求失败，账号仍保持正常状态。")
            val viewModel = DeactivateViewModel(repository)
            viewModel.onConfirmationChange("注销账号")
            viewModel.onAgreedChange(true)

            viewModel.submit()
            advanceUntilIdle()

            assertFalse(viewModel.uiState.value.isSuccess)
            assertEquals("注销请求失败，账号仍保持正常状态。", viewModel.uiState.value.errorMessage)
            assertEquals("注销账号", viewModel.uiState.value.confirmation)
            assertTrue(viewModel.uiState.value.agreed)
            assertTrue(viewModel.uiState.value.canSubmit)
        }

    @Test
    fun editingFieldsClearsErrorAndSuccess() =
        runTest {
            val repository = InMemoryAuthRepository().apply { register("tester", "password1", "Tester") }
            val viewModel = DeactivateViewModel(repository)
            viewModel.onConfirmationChange("注销账号")
            viewModel.onAgreedChange(true)
            viewModel.submit()
            advanceUntilIdle()
            assertTrue(viewModel.uiState.value.isSuccess)

            viewModel.onConfirmationChange("")

            assertFalse(viewModel.uiState.value.isSuccess)
            assertEquals("", viewModel.uiState.value.confirmation)
        }

    private class FailingAuthRepository(
        private val failureMessage: String,
    ) : AuthRepository {
        private val _session = MutableStateFlow<AuthSession?>(null)
        override val session: StateFlow<AuthSession?> = _session

        override suspend fun login(accountName: String, password: String): AuthSession = error("不应调用")

        override suspend fun register(accountName: String, password: String, nickname: String): AuthSession = error("不应调用")

        override suspend fun deactivateAccount(): String = throw IllegalArgumentException(failureMessage)

        override suspend fun logout() {
            _session.value = null
        }
    }
}
