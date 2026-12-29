package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AccountPhoneRule
import com.redcode.im.androidapp.core.model.AppSettings
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.DocumentContent
import com.redcode.im.androidapp.core.model.SettingsDocumentKind
import com.redcode.im.androidapp.data.auth.AuthRepository
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.data.settings.SettingsRepository
import com.redcode.im.androidapp.feature.auth.AuthMode
import com.redcode.im.androidapp.feature.auth.AuthViewModel
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class AuthPhoneAccountViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private val mexico = AccountPhoneRule(countryCode = "52", localLength = 10)

    private fun TestScope.newViewModel(
        rule: AccountPhoneRule?,
        repository: RecordingAuthRepository = RecordingAuthRepository(),
        settings: FakeSettingsRepository = FakeSettingsRepository(remoteRule = rule),
        devPrefillAccountName: String = "",
    ): AuthViewModel {
        val viewModel =
            AuthViewModel(
                authRepository = repository,
                userPreferenceStore = InMemoryUserPreferenceStore(initialAcceptedTerms = true),
                devPrefillAccountName = devPrefillAccountName,
                settingsRepository = settings,
            )
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        advanceUntilIdle()
        return viewModel
    }

    @Test
    fun ruleNotEffective_keepsPlainAccountInputAndSubmitsTypedAccount() =
        runTest {
            val repository = RecordingAuthRepository()
            val settings = FakeSettingsRepository(remoteRule = null)
            val viewModel = newViewModel(rule = null, repository = repository, settings = settings)

            assertEquals(1, settings.refreshCalls)
            assertNull(viewModel.uiState.value.phoneRule)
            assertFalse(viewModel.uiState.value.isPhoneAccountMode)
            assertFalse(viewModel.uiState.value.canSwitchAccountInput)

            viewModel.onAccountNameChange("tester")
            viewModel.onPasswordChange("password1")
            viewModel.submit()
            advanceUntilIdle()
            assertEquals(listOf("tester"), repository.loginAccounts)

            viewModel.toggleMode()
            assertFalse(viewModel.uiState.value.isPhoneAccountMode)
            viewModel.onAccountNameChange("newbie")
            viewModel.onPasswordChange("password1")
            viewModel.onPasswordConfirmationChange("password1")
            viewModel.submit()
            advanceUntilIdle()
            assertEquals(listOf("newbie"), repository.registerAccounts)
        }

    @Test
    fun invalidRuleFromServer_isTreatedAsNotEffective() =
        runTest {
            val viewModel = newViewModel(rule = AccountPhoneRule(countryCode = "", localLength = 10))

            assertNull(viewModel.uiState.value.phoneRule)
            assertFalse(viewModel.uiState.value.isPhoneAccountMode)
        }

    @Test
    fun register_withRuleSubmitsCountryCodePlusLocalNumber() =
        runTest {
            val repository = RecordingAuthRepository()
            val viewModel = newViewModel(rule = mexico, repository = repository)

            viewModel.toggleMode()
            assertEquals(AuthMode.Register, viewModel.uiState.value.mode)
            assertTrue(viewModel.uiState.value.isPhoneAccountMode)
            assertFalse(viewModel.uiState.value.canSwitchAccountInput)

            viewModel.onPhoneLocalNumberChange("55-1234-5678 99")
            assertEquals("5512345678", viewModel.uiState.value.phoneLocalNumber)
            viewModel.onPasswordChange("password1")
            viewModel.onPasswordConfirmationChange("password1")
            viewModel.submit()
            advanceUntilIdle()

            assertEquals(listOf("525512345678"), repository.registerAccounts)
        }

    @Test
    fun register_withTooFewDigitsShowsErrorAndDoesNotCallRepository() =
        runTest {
            val repository = RecordingAuthRepository()
            val viewModel = newViewModel(rule = mexico, repository = repository)

            viewModel.toggleMode()
            viewModel.onPhoneLocalNumberChange("551234")
            viewModel.onPasswordChange("password1")
            viewModel.onPasswordConfirmationChange("password1")
            viewModel.submit()
            advanceUntilIdle()

            assertEquals("请输入 10 位手机号", viewModel.uiState.value.errorMessage)
            assertEquals(false, viewModel.uiState.value.isLoading)
            assertTrue(repository.registerAccounts.isEmpty())

            // 继续输入即清掉提示
            viewModel.onPhoneLocalNumberChange("5512345")
            assertNull(viewModel.uiState.value.errorMessage)
        }

    @Test
    fun login_withRuleDefaultsToPhoneModeAndSubmitsFullNumber() =
        runTest {
            val repository = RecordingAuthRepository()
            val viewModel = newViewModel(rule = mexico, repository = repository)

            assertEquals(AuthMode.Login, viewModel.uiState.value.mode)
            assertTrue(viewModel.uiState.value.isPhoneAccountMode)
            assertTrue(viewModel.uiState.value.canSwitchAccountInput)

            viewModel.onPhoneLocalNumberChange("5512345678")
            viewModel.onPasswordChange("password1")
            viewModel.submit()
            advanceUntilIdle()

            assertEquals(listOf("525512345678"), repository.loginAccounts)
        }

    @Test
    fun login_withTooFewDigitsDoesNotCallRepository() =
        runTest {
            val repository = RecordingAuthRepository()
            val viewModel = newViewModel(rule = mexico, repository = repository)

            viewModel.onPhoneLocalNumberChange("55")
            viewModel.onPasswordChange("password1")
            viewModel.submit()
            advanceUntilIdle()

            assertEquals("请输入 10 位手机号", viewModel.uiState.value.errorMessage)
            assertTrue(repository.loginAccounts.isEmpty())
        }

    @Test
    fun login_switchToOtherAccountSubmitsPlainAccountAndCanSwitchBack() =
        runTest {
            val repository = RecordingAuthRepository()
            val viewModel = newViewModel(rule = mexico, repository = repository)

            viewModel.onPhoneLocalNumberChange("5512345678")
            viewModel.setUseOtherAccount(true)
            assertFalse(viewModel.uiState.value.isPhoneAccountMode)
            assertTrue(viewModel.uiState.value.canSwitchAccountInput)

            viewModel.onAccountNameChange("legacy_user")
            viewModel.onPasswordChange("password1")
            viewModel.submit()
            advanceUntilIdle()
            assertEquals(listOf("legacy_user"), repository.loginAccounts)

            // 切回手机号：之前输入的本地号码仍在
            viewModel.setUseOtherAccount(false)
            assertTrue(viewModel.uiState.value.isPhoneAccountMode)
            assertEquals("5512345678", viewModel.uiState.value.phoneLocalNumber)
            viewModel.submit()
            advanceUntilIdle()
            assertEquals(listOf("legacy_user", "525512345678"), repository.loginAccounts)
        }

    @Test
    fun otherAccountChoiceDoesNotAffectRegister() =
        runTest {
            val viewModel = newViewModel(rule = mexico)

            viewModel.setUseOtherAccount(true)
            viewModel.toggleMode()

            assertTrue(viewModel.uiState.value.isPhoneAccountMode)
            assertFalse(viewModel.uiState.value.canSwitchAccountInput)
        }

    @Test
    fun ruleArrivingLater_switchesLoginToPhoneModeAndOpeningRegisterRefreshes() =
        runTest {
            val settings = FakeSettingsRepository(remoteRule = null)
            val viewModel = newViewModel(rule = null, settings = settings)
            assertFalse(viewModel.uiState.value.isPhoneAccountMode)

            settings.remoteRule = mexico
            viewModel.toggleMode()
            advanceUntilIdle()

            assertEquals(2, settings.refreshCalls)
            assertEquals(mexico, viewModel.uiState.value.phoneRule)
            assertTrue(viewModel.uiState.value.isPhoneAccountMode)
        }

    @Test
    fun refreshFailure_keepsPlainAccountInput() =
        runTest {
            val settings = FakeSettingsRepository(remoteRule = mexico, failRefresh = true)
            val viewModel = newViewModel(rule = mexico, settings = settings)

            assertNull(viewModel.uiState.value.phoneRule)
            assertFalse(viewModel.uiState.value.isPhoneAccountMode)
        }

    @Test
    fun devPrefilledAccountStartsInOtherAccountMode() =
        runTest {
            val viewModel = newViewModel(rule = mexico, devPrefillAccountName = "bm1023527951")

            assertFalse(viewModel.uiState.value.isPhoneAccountMode)
            assertEquals("bm1023527951", viewModel.uiState.value.accountName)
            assertTrue(viewModel.uiState.value.canSwitchAccountInput)
        }

    @Test
    fun logout_resetsPhoneInputToDefaultPhoneMode() =
        runTest {
            val viewModel = newViewModel(rule = mexico)
            viewModel.onPhoneLocalNumberChange("5512345678")
            viewModel.setUseOtherAccount(true)

            viewModel.logout()
            advanceUntilIdle()

            assertEquals("", viewModel.uiState.value.phoneLocalNumber)
            assertTrue(viewModel.uiState.value.isPhoneAccountMode)
        }

    class FakeSettingsRepository(
        var remoteRule: AccountPhoneRule?,
        private val failRefresh: Boolean = false,
    ) : SettingsRepository {
        private val state = MutableStateFlow(AppSettings())
        override val settings: StateFlow<AppSettings> = state.asStateFlow()
        var refreshCalls = 0

        override suspend fun refreshGeneralSettings(): AppSettings {
            refreshCalls += 1
            if (failRefresh) throw IllegalStateException("network down")
            state.value = state.value.copy(accountPhoneRule = remoteRule)
            return state.value
        }

        override suspend fun setNotificationEnabled(enabled: Boolean) = Unit

        override suspend fun fetchDocument(kind: SettingsDocumentKind): DocumentContent = DocumentContent("", "")
    }

    class RecordingAuthRepository : AuthRepository {
        override val session: StateFlow<AuthSession?> = MutableStateFlow(null)
        val loginAccounts = mutableListOf<String>()
        val registerAccounts = mutableListOf<String>()

        override suspend fun login(accountName: String, password: String): AuthSession {
            loginAccounts += accountName
            throw IllegalArgumentException("账号或密码错误")
        }

        override suspend fun register(accountName: String, password: String, nickname: String): AuthSession {
            registerAccounts += accountName
            throw IllegalArgumentException("注册失败")
        }

        override suspend fun logout() = Unit
    }
}
