package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.feature.settings.PasswordViewModel
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class PasswordViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun submit_changesPasswordAndKeepsCurrentSession() =
        runTest {
            val repository = InMemoryAuthRepository().apply { register("tester", "password1", "Tester") }
            val viewModel = PasswordViewModel(repository)
            viewModel.onCurrentPasswordChange("password1")
            viewModel.onNewPasswordChange("newpass2")
            viewModel.onConfirmationChange("newpass2")

            viewModel.submit()
            advanceUntilIdle()

            assertTrue(viewModel.uiState.value.isSuccess)
            assertTrue(repository.session.value != null)
            repository.logout()
            assertEquals("tester", repository.login("tester", "newpass2").user.accountName)
        }

    @Test
    fun submit_withWrongCurrentPasswordKeepsFormForRetry() =
        runTest {
            val repository = InMemoryAuthRepository().apply { register("tester", "password1", "Tester") }
            val viewModel = PasswordViewModel(repository)
            viewModel.onCurrentPasswordChange("wrongpass1")
            viewModel.onNewPasswordChange("newpass2")
            viewModel.onConfirmationChange("newpass2")

            viewModel.submit()
            advanceUntilIdle()

            assertEquals("旧密码错误", viewModel.uiState.value.errorMessage)
            assertEquals("newpass2", viewModel.uiState.value.newPassword)
            assertFalse(viewModel.uiState.value.isSubmitting)
        }

    @Test
    fun submit_rejectsWeakOrMismatchedPasswordBeforeRepository() {
        val repository = InMemoryAuthRepository()
        val viewModel = PasswordViewModel(repository)
        viewModel.onCurrentPasswordChange("password1")
        viewModel.onNewPasswordChange("password")
        viewModel.onConfirmationChange("different1")

        viewModel.submit()

        assertEquals("新密码需包含字母和数字", viewModel.uiState.value.errorMessage)
    }
}
