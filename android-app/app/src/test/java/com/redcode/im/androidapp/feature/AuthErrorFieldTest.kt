package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.data.auth.AuthRepository
import com.redcode.im.androidapp.data.auth.SessionEndReason
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.feature.auth.AuthErrorKind
import com.redcode.im.androidapp.feature.auth.AuthFormField
import com.redcode.im.androidapp.feature.auth.AuthViewModel
import com.redcode.im.androidapp.network.NetworkFailure
import java.io.IOException
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/** 011 T031：登录 / 注册错误落到字段或提示条（口径同 iOS `AuthErrorKind`），提交与校验规则不变。 */
@OptIn(ExperimentalCoroutinesApi::class)
class AuthErrorFieldTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private class ThrowingRepository(private val error: Throwable) : AuthRepository {
        override val session: StateFlow<AuthSession?> = MutableStateFlow(null)
        var calls = 0

        override suspend fun login(accountName: String, password: String): AuthSession {
            calls++
            throw error
        }

        override suspend fun register(accountName: String, password: String, nickname: String): AuthSession {
            calls++
            throw error
        }

        override suspend fun logout() = Unit
    }

    private fun TestScope.viewModel(repository: AuthRepository, accepted: Boolean = true): AuthViewModel {
        val vm = AuthViewModel(repository, InMemoryUserPreferenceStore(initialAcceptedTerms = accepted))
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        advanceUntilIdle()
        return vm
    }

    @Test
    fun login401_isCredentialsBannerWithFixedMessage_notAField() =
        runTest {
            val vm = viewModel(ThrowingRepository(NetworkFailure(statusCode = 401, message = "Unauthorized", code = 40004)))
            vm.onAccountNameChange("tester")
            vm.onPasswordChange("password1")
            vm.submit()
            advanceUntilIdle()
            val state = vm.uiState.value
            assertEquals(AuthErrorKind.Credentials, state.errorKind)
            assertEquals("账号或密码错误", state.errorMessage)
            assertNull(state.errorField)
        }

    @Test
    fun offline_isNetworkBanner_andTypingClearsErrorAndKind() =
        runTest {
            val vm = viewModel(ThrowingRepository(IOException("Failed to connect to /10.0.2.2:8010")))
            vm.onAccountNameChange("tester")
            vm.onPasswordChange("password1")
            vm.submit()
            advanceUntilIdle()
            assertEquals(AuthErrorKind.Network(timeout = false), vm.uiState.value.errorKind)
            assertTrue(vm.uiState.value.errorMessage!!.isNotBlank())
            vm.onPasswordChange("password2")
            advanceUntilIdle()
            assertNull(vm.uiState.value.errorMessage)
            assertNull(vm.uiState.value.errorKind)
        }

    @Test
    fun registerValidation_landsOnNicknameAndConfirmationFields() =
        runTest {
            val repository = ThrowingRepository(IllegalStateException("x"))
            val vm = viewModel(repository)
            vm.toggleMode()
            vm.onAccountNameChange("tester")
            vm.onNicknameChange("n".repeat(51))
            vm.onPasswordChange("password1")
            vm.onPasswordConfirmationChange("password1")
            vm.submit()
            advanceUntilIdle()
            assertEquals(AuthFormField.Nickname, vm.uiState.value.errorField)
            vm.onNicknameChange("Ana")
            vm.onPasswordConfirmationChange("password2")
            vm.submit()
            advanceUntilIdle()
            assertEquals(AuthFormField.Confirmation, vm.uiState.value.errorField)
            assertEquals("两次输入的密码不一致", vm.uiState.value.errorMessage)
            assertEquals(0, repository.calls)
        }

    @Test
    fun termsNotAccepted_showsPromptWithoutError_agreeThenSubmitSends() =
        runTest {
            val repository = ThrowingRepository(IllegalArgumentException("注册失败"))
            val vm = viewModel(repository, accepted = false)
            vm.onAccountNameChange("tester")
            vm.onPasswordChange("password1")
            vm.submit()
            advanceUntilIdle()
            assertTrue(vm.uiState.value.showTermsPrompt)
            assertNull(vm.uiState.value.errorKind)
            assertEquals(0, repository.calls)
            // “同意并继续”：勾选后继续提交。
            vm.setAcceptedTerms(true)
            vm.submit()
            advanceUntilIdle()
            assertEquals(1, repository.calls)
            assertEquals(AuthErrorKind.Other, vm.uiState.value.errorKind)
        }

    /** 011 T044（对齐 T091）：封禁 / 删号登录给明确文案，不落服务端西语原文。 */
    @Test
    fun bannedAndDeletedLogin_haveDedicatedMessages() =
        runTest {
            val banned = viewModel(ThrowingRepository(NetworkFailure(statusCode = 403, message = "La cuenta ha sido bloqueada y no se puede iniciar sesión", code = 40301)))
            banned.onAccountNameChange("tester")
            banned.onPasswordChange("password1")
            banned.submit()
            advanceUntilIdle()
            assertEquals(AuthErrorKind.Banned, banned.uiState.value.errorKind)
            assertEquals("账号已被封禁：无法登录。如有疑问请联系管理员。", banned.uiState.value.errorMessage)

            val deleted = viewModel(ThrowingRepository(NetworkFailure(statusCode = 404, message = "Esta cuenta no existe o fue eliminada", code = 40410)))
            deleted.onAccountNameChange("tester")
            deleted.onPasswordChange("password1")
            deleted.submit()
            advanceUntilIdle()
            assertEquals(AuthErrorKind.AccountDeleted, deleted.uiState.value.errorKind)
            assertEquals("账号不存在或已被删除：请确认账号是否正确，或使用其他账号登录。", deleted.uiState.value.errorMessage)
        }

    @Test
    fun register403_isNotBanned() {
        val failure = NetworkFailure(statusCode = 403, message = "registration closed", code = 40301)
        assertEquals(AuthErrorKind.Other, AuthErrorKind.classify(failure, isRegistering = true))
        assertEquals(AuthErrorKind.Banned, AuthErrorKind.classify(failure))
        assertEquals(AuthErrorKind.Other, AuthErrorKind.classify(NetworkFailure(statusCode = 403, message = "forbidden", code = 40399)))
    }

    /** L3 发现：被动退出回到登录页时清掉表单里上次登录的密码，账号保留。 */
    @Test
    fun passiveSessionEnd_clearsPasswordKeepsAccount() =
        runTest {
            val reason = MutableStateFlow<SessionEndReason?>(null)
            val repository =
                object : AuthRepository {
                    override val session: StateFlow<AuthSession?> = MutableStateFlow(null)
                    override val sessionEndReason: StateFlow<SessionEndReason?> = reason

                    override suspend fun login(accountName: String, password: String): AuthSession = error("unused")

                    override suspend fun register(accountName: String, password: String, nickname: String): AuthSession = error("unused")

                    override suspend fun logout() = Unit
                }
            val vm = viewModel(repository)
            vm.onAccountNameChange("tester")
            vm.onPasswordChange("password1")
            advanceUntilIdle()
            reason.value = SessionEndReason.Revoked
            advanceUntilIdle()
            assertEquals("", vm.uiState.value.password)
            assertEquals("tester", vm.uiState.value.accountName)
        }

    /** 被动退出原因随仓储显示在登录页；再次提交时收起。 */
    @Test
    fun sessionEndReason_shownThenClearedOnSubmit() =
        runTest {
            val reason = MutableStateFlow<SessionEndReason?>(SessionEndReason.Banned)
            val repository =
                object : AuthRepository {
                    override val session: StateFlow<AuthSession?> = MutableStateFlow(null)
                    override val sessionEndReason: StateFlow<SessionEndReason?> = reason

                    override fun clearSessionEndReason() {
                        reason.value = null
                    }

                    override suspend fun login(accountName: String, password: String): AuthSession = throw IOException("offline")

                    override suspend fun register(accountName: String, password: String, nickname: String): AuthSession = error("unused")

                    override suspend fun logout() = Unit
                }
            val vm = viewModel(repository)
            assertEquals(SessionEndReason.Banned, vm.uiState.value.sessionEndReason)
            vm.onAccountNameChange("tester")
            vm.onPasswordChange("password1")
            vm.submit()
            advanceUntilIdle()
            assertNull(vm.uiState.value.sessionEndReason)
        }
}
