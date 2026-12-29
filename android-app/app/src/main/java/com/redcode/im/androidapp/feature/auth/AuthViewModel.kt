package com.redcode.im.androidapp.feature.auth

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.core.model.AccountPhoneRule
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.data.auth.AuthRepository
import com.redcode.im.androidapp.data.auth.SessionEndReason
import com.redcode.im.androidapp.data.settings.SettingsRepository
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.data.preferences.UserPreferenceStore
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerMessage

enum class AuthMode {
    Login,
    Register,
}

data class AuthFormState(
    val mode: AuthMode = AuthMode.Login,
    val accountName: String = "",
    val password: String = "",
    val nickname: String = "",
    val passwordConfirmation: String = "",
    val hasAcceptedTerms: Boolean = false,
    val isLoading: Boolean = false,
    val errorMessage: String? = null,
    val showTermsPrompt: Boolean = false,
    /** 已生效的账号手机号规则（见 [effectiveOrNull]）；null 时登录/注册页与旧版一致。 */
    val phoneRule: AccountPhoneRule? = null,
    /** 手机号模式下输入的本地号码（不含区号），与 [accountName] 分开保存，切换模式时互不覆盖。 */
    val phoneLocalNumber: String = "",
    /** 登录页选择了「使用其他账号登录」。 */
    val useOtherAccount: Boolean = false,
    /** [errorMessage] 的类别（v4 T031）：本地校验落到字段，请求失败决定提示条样式。 */
    val errorKind: AuthErrorKind? = null,
)

data class AuthUiState(
    val mode: AuthMode = AuthMode.Login,
    val accountName: String = "",
    val password: String = "",
    val nickname: String = "",
    val passwordConfirmation: String = "",
    val hasAcceptedTerms: Boolean = false,
    val isLoading: Boolean = false,
    val isRestoringSession: Boolean = true,
    val errorMessage: String? = null,
    /** 未勾选协议就提交时弹出提示对话框（ui-v3 25:2226）；不会代替用户勾选。 */
    val showTermsPrompt: Boolean = false,
    val session: AuthSession? = null,
    val phoneRule: AccountPhoneRule? = null,
    val phoneLocalNumber: String = "",
    /** 账号输入框是否显示为「+区号 + 数字号码」。 */
    val isPhoneAccountMode: Boolean = false,
    /** 登录页是否显示「使用其他账号登录 / 使用手机号登录」切换。 */
    val canSwitchAccountInput: Boolean = false,
    /** [errorMessage] 的类别；null 表示没有错误。 */
    val errorKind: AuthErrorKind? = null,
    /** 011 T044：最近一次被动退出的原因（登录页顶部一行提示）；有请求错误时让位给错误。 */
    val sessionEndReason: SessionEndReason? = null,
) {
    /** 本地校验错误所在的字段；请求失败（提示条）时为 null。 */
    val errorField: AuthFormField? get() = (errorKind as? AuthErrorKind.Validation)?.field
}

class AuthViewModel(
    private val authRepository: AuthRepository,
    private val userPreferenceStore: UserPreferenceStore = InMemoryUserPreferenceStore(),
    private val logoutCleanup: suspend () -> Unit = {},
    /** 在清除本地会话之前执行（注销推送设备需要仍有效的访问令牌）；失败只记日志。 */
    private val beforeLogout: suspend () -> Unit = {},
    private val devPrefillAccountName: String = "",
    private val devPrefillPassword: String = "",
    /** 读取 `/settings/general` 的 `account_phone_rule`；为 null（测试/旧装配）时不启用手机号模式。 */
    private val settingsRepository: SettingsRepository? = null,
) : ViewModel() {
    private val formState =
        MutableStateFlow(
            AuthFormState(
                accountName = devPrefillAccountName,
                password = devPrefillPassword,
                // 调试预填的是普通账号：规则生效时也直接落在「其他账号」输入，保证预填可用。
                useOtherAccount = devPrefillAccountName.isNotBlank(),
            ),
        )
    private val restoringSession = MutableStateFlow(true)

    val uiState: StateFlow<AuthUiState> =
        combine(formState, authRepository.session, restoringSession, authRepository.sessionEndReason) { form, session, restoring, endReason ->
            AuthUiState(
                mode = form.mode,
                accountName = form.accountName,
                password = form.password,
                nickname = form.nickname,
                passwordConfirmation = form.passwordConfirmation,
                hasAcceptedTerms = form.hasAcceptedTerms,
                isLoading = form.isLoading,
                isRestoringSession = restoring,
                errorMessage = form.errorMessage,
                showTermsPrompt = form.showTermsPrompt,
                session = session,
                phoneRule = form.phoneRule,
                phoneLocalNumber = form.phoneLocalNumber,
                isPhoneAccountMode = isPhoneAccountMode(form.phoneRule, form.mode, form.useOtherAccount),
                canSwitchAccountInput = form.phoneRule != null && form.mode == AuthMode.Login,
                errorKind = form.errorKind.takeIf { form.errorMessage != null },
                sessionEndReason = endReason,
            )
        }.stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), AuthUiState())

    init {
        viewModelScope.launch {
            runCatchingCancellable { authRepository.restoreSession() }
            restoringSession.value = false
        }
        viewModelScope.launch {
            // 011 T044：被动退出（登录失效 / 封禁 / 删号）回到登录页时，不保留上次登录表单里的密码（与手动退出一致）；
            // 账号保留，方便重新登录。
            authRepository.sessionEndReason.collect { reason ->
                if (reason != null) formState.update { it.copy(password = "", passwordConfirmation = "") }
            }
        }
        viewModelScope.launch {
            userPreferenceStore.acceptedTerms.collect { acceptedTerms ->
                formState.update {
                    if (it.hasAcceptedTerms == acceptedTerms) {
                        it
                    } else {
                        it.copy(hasAcceptedTerms = acceptedTerms)
                    }
                }
            }
        }
        settingsRepository?.let { repository ->
            viewModelScope.launch {
                repository.settings
                    .map { it.accountPhoneRule.effectiveOrNull() }
                    .distinctUntilChanged()
                    .collect { rule -> applyPhoneRule(rule) }
            }
            refreshPhoneRule()
        }
    }

    private fun applyPhoneRule(rule: AccountPhoneRule?) {
        formState.update {
            if (it.phoneRule == rule) {
                it
            } else {
                it.copy(
                    phoneRule = rule,
                    phoneLocalNumber = rule?.let { r -> filterPhoneLocalNumber(it.phoneLocalNumber, r) }.orEmpty(),
                )
            }
        }
    }

    /** 登录/注册页打开时读取公开设置；失败保持最后已知值（无值即普通账号输入），不打断页面。 */
    private fun refreshPhoneRule() {
        val repository = settingsRepository ?: return
        viewModelScope.launch { repository.refreshGeneralSettingsIfStale() }
    }

    fun onPhoneLocalNumberChange(value: String) {
        formState.update { form ->
            val rule = form.phoneRule ?: return@update form
            form.copy(phoneLocalNumber = filterPhoneLocalNumber(value, rule), errorMessage = null)
        }
    }

    /** 登录页切换「使用其他账号登录」（true）或回到手机号（false）；注册页不受影响。 */
    fun setUseOtherAccount(useOtherAccount: Boolean) {
        formState.update { it.copy(useOtherAccount = useOtherAccount, errorMessage = null) }
    }

    fun onAccountNameChange(value: String) {
        formState.update { it.copy(accountName = value, errorMessage = null) }
    }

    fun onPasswordChange(value: String) {
        formState.update { it.copy(password = value, errorMessage = null) }
    }

    fun onNicknameChange(value: String) {
        formState.update { it.copy(nickname = value, errorMessage = null) }
    }

    fun onPasswordConfirmationChange(value: String) {
        formState.update { it.copy(passwordConfirmation = value, errorMessage = null) }
    }

    fun toggleMode() {
        formState.update {
            it.copy(
                mode = if (it.mode == AuthMode.Login) AuthMode.Register else AuthMode.Login,
                password = "",
                nickname = "",
                passwordConfirmation = "",
                errorMessage = null,
                showTermsPrompt = false,
            )
        }
        refreshPhoneRule()
    }

    fun dismissTermsPrompt() {
        formState.update { it.copy(showTermsPrompt = false) }
    }

    fun setAcceptedTerms(accepted: Boolean) {
        formState.update { it.copy(hasAcceptedTerms = accepted, errorMessage = null, showTermsPrompt = false) }
        viewModelScope.launch {
            userPreferenceStore.setAcceptedTerms(accepted)
        }
    }

    fun submit() {
        val formSnapshot = formState.value
        if (formSnapshot.isLoading) return
        if (!formSnapshot.hasAcceptedTerms) {
            formState.update { it.copy(errorMessage = null, showTermsPrompt = true) }
            return
        }
        val phoneRule = formSnapshot.phoneRule
        val accountName =
            if (phoneRule != null && isPhoneAccountMode(phoneRule, formSnapshot.mode, formSnapshot.useOtherAccount)) {
                if (!isPhoneLocalNumberComplete(formSnapshot.phoneLocalNumber, phoneRule)) {
                    formState.update {
                        it.copy(
                            errorMessage = AppText.string(R.string.auth_phone_number_length_error, phoneRule.localLength),
                            errorKind = AuthErrorKind.Validation(AuthFormField.Account),
                        )
                    }
                    return
                }
                composePhoneAccountName(formSnapshot.phoneLocalNumber, phoneRule)
            } else {
                formSnapshot.accountName
            }
        if (formSnapshot.mode == AuthMode.Register) {
            if (formSnapshot.nickname.trim().length > 50) {
                formState.update {
                    it.copy(errorMessage = AppText.string(R.string.g2_nickname_too_long), errorKind = AuthErrorKind.Validation(AuthFormField.Nickname))
                }
                return
            }
            if (formSnapshot.password != formSnapshot.passwordConfirmation) {
                formState.update {
                    it.copy(errorMessage = AppText.string(R.string.g2_passwords_mismatch), errorKind = AuthErrorKind.Validation(AuthFormField.Confirmation))
                }
                return
            }
        }
        formState.update { it.copy(isLoading = true, errorMessage = null) }
        // 再次提交登录 / 注册时收起被动退出原因（对齐 macOS `AuthSessionEndBanner`）。
        authRepository.clearSessionEndReason()
        viewModelScope.launch {
            runCatchingCancellable {
                if (formSnapshot.mode == AuthMode.Login) {
                    authRepository.login(accountName, formSnapshot.password)
                } else {
                    authRepository.register(accountName, formSnapshot.password, formSnapshot.nickname)
                }
            }.onFailure { error ->
                val kind = AuthErrorKind.classify(error, isRegistering = formSnapshot.mode != AuthMode.Login)
                formState.update { it.copy(errorMessage = authFailureMessage(kind, error), errorKind = kind) }
            }
            formState.update { it.copy(isLoading = false) }
        }
    }

    fun logout() {
        viewModelScope.launch {
            // 退出登录在本地一定生效：服务端注销或本地清理的失败只记日志，
            // 不能把技术性异常文案显示到登录页（用户无法处理，也与退出结果无关）。
            runCatching { beforeLogout() }.exceptionOrNull()?.let { logLogoutFailure("beforeLogout", it) }
            runCatching { authRepository.logout() }.exceptionOrNull()?.let { logLogoutFailure("logout", it) }
            runCatching { logoutCleanup() }.exceptionOrNull()?.let { logLogoutFailure("cleanup", it) }
            formState.update {
                it.copy(
                    mode = AuthMode.Login,
                    accountName = "",
                    password = "",
                    nickname = "",
                    passwordConfirmation = "",
                    errorMessage = null,
                    phoneLocalNumber = "",
                    useOtherAccount = false,
                )
            }
        }
    }
}

private fun logLogoutFailure(stage: String, error: Throwable) {
    // 单元测试（JVM）里 android.util.Log 不可用，日志失败不能影响退出流程。
    runCatching { android.util.Log.w("RedCodeLogout", "退出登录阶段失败：$stage", error) }
}
