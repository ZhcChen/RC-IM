package com.redcode.im.androidapp.feature.auth

import android.text.Html
import android.text.style.BulletSpan
import android.text.style.RelativeSizeSpan
import android.text.style.StyleSpan
import android.text.style.UnderlineSpan
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.systemBarsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.font.FontStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextDecoration
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.em
import androidx.compose.ui.unit.sp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.config.AppFeatureFlags
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.core.model.SettingsDocumentKind
import com.redcode.im.androidapp.feature.network.NetworkDiagnosticsDialog
import com.redcode.im.androidapp.feature.settings.SettingsDocumentUiState
import com.redcode.im.androidapp.feature.settings.v4.V4LegalDocumentPage
import com.redcode.im.androidapp.feature.system.V4AuthCountry
import com.redcode.im.androidapp.feature.system.V4PhoneHint
import com.redcode.im.androidapp.feature.system.V4SysAlert
import com.redcode.im.androidapp.feature.system.V4SysAlertButton
import com.redcode.im.androidapp.feature.system.V4SysErrorBanner
import com.redcode.im.androidapp.feature.system.V4SysField
import com.redcode.im.androidapp.feature.system.V4SysLink
import com.redcode.im.androidapp.feature.system.V4SysNote
import com.redcode.im.androidapp.feature.system.V4SysPrimaryButton
import com.redcode.im.androidapp.feature.system.V4SysReadonlyField
import com.redcode.im.androidapp.feature.system.V4SysSection
import com.redcode.im.androidapp.feature.system.V4SysStep
import com.redcode.im.androidapp.feature.system.VSpace
import com.redcode.im.androidapp.ui.brand.BrandLogo
import com.redcode.im.androidapp.ui.i18n.LocalAppLanguage
import com.redcode.im.androidapp.ui.i18n.LocalAppLanguageChoice
import com.redcode.im.androidapp.ui.i18n.appLanguageName
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4BackButton
import com.redcode.im.androidapp.ui.v4.V4Check
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Sheet
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle
import java.util.Locale

/** 登录页里的三个页面：登录、注册（随 [AuthMode]）、找回密码（纯说明页，本地状态）。 */
private enum class AuthPage { Login, Register, Reset }

/**
 * 启动过渡（原型 `boot`）：Logo 呼吸 + 转圈“正在恢复会话” + 底部端到端加密说明。
 * 恢复会话只读本机安全存储，没有网络错误态（原型 `boot/error` 不适用）。
 */
@Composable
fun AuthRestoringScreen() {
    val colors = V4Theme.colors
    Box(
        Modifier
            .fillMaxSize()
            .background(colors.bg)
            .systemBarsPadding()
            .testTag("auth-restoring"),
    ) {
        Column(
            Modifier.align(Alignment.Center).padding(horizontal = 32.dp).padding(bottom = 60.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            BrandLogo(size = 120.dp, breathing = true)
            Text(
                "Chatly",
                style = V4Theme.typography.xl.copy(fontSize = 26.sp, fontWeight = FontWeight.Bold),
                color = colors.text,
                modifier = Modifier.padding(top = 22.dp),
            )
            Row(
                Modifier.padding(top = 28.dp),
                horizontalArrangement = Arrangement.spacedBy(10.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                V4Spinner(size = 18.dp)
                Text(appString(R.string.v4_boot_restoring), style = V4Theme.typography.md, color = colors.textSecondary)
            }
        }
        Row(
            Modifier.align(Alignment.BottomCenter).padding(bottom = 30.dp),
            horizontalArrangement = Arrangement.spacedBy(6.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            V4Icon(R.drawable.v4_ic_lock, contentDescription = null, size = 12.dp, tint = colors.textTertiary)
            Text(appString(R.string.v4_boot_e2ee_footer), style = V4Theme.typography.xs, color = colors.textTertiary)
        }
    }
}

/**
 * 登录 / 注册 / 找回密码（011 T031，原型 `login`、`register`、`reset`；口径同 iOS `V4AuthEntryView`）。
 * 只换视图：表单状态、校验与提交都在 [AuthViewModel]。
 */
@Composable
fun AuthScreen(
    viewModel: AuthViewModel,
    onOpenDocument: (SettingsDocumentKind) -> Unit,
    onSelectLanguage: (AppLanguage) -> Unit = {},
) {
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    var resetting by rememberSaveable { mutableStateOf(false) }
    var languagePickerVisible by remember { mutableStateOf(false) }
    var networkDiagnosticsVisible by remember { mutableStateOf(false) }
    val focusManager = LocalFocusManager.current
    val page = when {
        resetting -> AuthPage.Reset
        state.mode == AuthMode.Register -> AuthPage.Register
        else -> AuthPage.Login
    }
    BackHandler(enabled = page != AuthPage.Login && !languagePickerVisible && !state.showTermsPrompt) {
        if (resetting) resetting = false else viewModel.toggleMode()
    }
    val openDiagnostics = {
        focusManager.clearFocus()
        networkDiagnosticsVisible = true
    }
    Box(Modifier.fillMaxSize().background(if (page == AuthPage.Reset) V4Theme.colors.groupedBackground else V4Theme.colors.bg)) {
        when (page) {
            AuthPage.Login ->
                LoginPage(
                    state = state,
                    viewModel = viewModel,
                    onOpenDocument = onOpenDocument,
                    onOpenLanguage = {
                        focusManager.clearFocus()
                        languagePickerVisible = true
                    },
                    onForgot = {
                        focusManager.clearFocus()
                        resetting = true
                    },
                    onOpenDiagnostics = openDiagnostics,
                )
            AuthPage.Register ->
                RegisterPage(state = state, viewModel = viewModel, onOpenDocument = onOpenDocument, onOpenDiagnostics = openDiagnostics)
            AuthPage.Reset -> ResetPasswordPage(onBack = { resetting = false })
        }
        TermsAlert(
            visible = state.showTermsPrompt,
            onDismiss = viewModel::dismissTermsPrompt,
            onAgree = {
                // “同意并继续”是用户明确同意：勾选后继续提交（原型 `agree-go`）。
                viewModel.setAcceptedTerms(true)
                viewModel.submit()
            },
            onOpenDocument = onOpenDocument,
        )
        LanguageSheet(
            visible = languagePickerVisible,
            current = LocalAppLanguageChoice.current,
            onDismiss = { languagePickerVisible = false },
            onSelect = { option ->
                onSelectLanguage(option)
                languagePickerVisible = false
            },
        )
    }
    if (networkDiagnosticsVisible) {
        NetworkDiagnosticsDialog(onDismiss = { networkDiagnosticsVisible = false })
    }
}

@Composable
private fun LoginPage(
    state: AuthUiState,
    viewModel: AuthViewModel,
    onOpenDocument: (SettingsDocumentKind) -> Unit,
    onOpenLanguage: () -> Unit,
    onForgot: () -> Unit,
    onOpenDiagnostics: () -> Unit,
) {
    val colors = V4Theme.colors
    val focusManager = LocalFocusManager.current
    val language = LocalAppLanguage.current
    Box(Modifier.fillMaxSize().testTag("login-screen")) {
        Column(
            Modifier
                .fillMaxSize()
                .systemBarsPadding()
                .imePadding()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 24.dp)
                .padding(top = 48.dp, bottom = 20.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            BrandLogo(size = 96.dp)
            Text(
                "Chatly",
                style = V4Theme.typography.xl.copy(fontSize = 26.sp, fontWeight = FontWeight.Bold),
                color = colors.text,
                modifier = Modifier.padding(top = 18.dp, bottom = 4.dp).testTag("auth-heading"),
            )
            Text(
                appString(if (state.isPhoneAccountMode) R.string.v4_auth_login_phone_lead else R.string.v4_auth_login_account_lead),
                style = V4Theme.typography.md,
                color = colors.textSecondary,
                textAlign = TextAlign.Center,
                modifier = Modifier.padding(bottom = 18.dp).testTag("auth-description"),
            )
            AuthRequestErrorBanner(state, onOpenDiagnostics)
            AccountFields(state, viewModel)
            AuthPasswordInput(
                state = state,
                value = state.password,
                onValueChange = viewModel::onPasswordChange,
                label = appString(R.string.password),
                placeholder = appString(R.string.enter_password),
                tag = "password-input",
                field = AuthFormField.Password,
                imeAction = ImeAction.Done,
                onDone = viewModel::submit,
            )
            Row(Modifier.fillMaxWidth().padding(bottom = 6.dp), horizontalArrangement = Arrangement.SpaceBetween) {
                if (state.canSwitchAccountInput) {
                    V4SysLink(
                        appString(if (state.isPhoneAccountMode) R.string.auth_use_other_account else R.string.auth_use_phone_account),
                        onClick = {
                            focusManager.clearFocus()
                            viewModel.setUseOtherAccount(state.isPhoneAccountMode)
                        },
                        modifier = Modifier.weight(1f, fill = false).testTag("account-input-mode-toggle"),
                    )
                } else {
                    Spacer(Modifier.size(1.dp))
                }
                V4SysLink(appString(R.string.v4_auth_forgot), onClick = onForgot, modifier = Modifier.testTag("forgot-password-link"))
            }
            V4SysPrimaryButton(
                text = appString(if (state.isLoading) R.string.v4_auth_logging_in else R.string.login),
                onClick = viewModel::submit,
                loading = state.isLoading,
                tag = "auth-submit",
                modifier = Modifier.padding(top = 8.dp),
            )
            V4SysLink(
                appString(R.string.v4_auth_no_account_register),
                onClick = viewModel::toggleMode,
                color = colors.accent,
                bold = true,
                small = false,
                modifier = Modifier.padding(top = 10.dp).testTag("toggle-auth-mode"),
            )
            Spacer(Modifier.weight(1f, fill = true).heightIn(min = 18.dp))
            AuthConsent(state.hasAcceptedTerms, viewModel::setAcceptedTerms, onOpenDocument)
            // 不显眼的入口：连不上服务器时再用，不打断正常登录流程。
            V4SysLink(
                appString(R.string.network_diagnostics),
                onClick = onOpenDiagnostics,
                color = colors.textTertiary,
                modifier = Modifier.testTag("network-diagnostics-link"),
            )
        }
        if (AppFeatureFlags.languageSwitcherVisible) {
            Row(
                Modifier
                    .align(Alignment.TopEnd)
                    .statusBarsPadding()
                    .padding(top = 6.dp, end = 12.dp)
                    .heightIn(min = 36.dp)
                    .clip(RoundedCornerShape(18.dp))
                    .background(colors.roundButtonFill)
                    .clickable(role = Role.Button, onClick = onOpenLanguage)
                    .padding(horizontal = 12.dp, vertical = 8.dp)
                    .testTag("auth-language-button"),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                V4Icon(R.drawable.v4_ic_globe, contentDescription = null, size = 16.dp, tint = colors.text)
                Text(appLanguageName(language), style = V4Theme.typography.sm.copy(fontWeight = FontWeight.Medium), color = colors.text)
            }
        }
    }
}

@Composable
private fun RegisterPage(
    state: AuthUiState,
    viewModel: AuthViewModel,
    onOpenDocument: (SettingsDocumentKind) -> Unit,
    onOpenDiagnostics: () -> Unit,
) {
    val colors = V4Theme.colors
    Column(Modifier.fillMaxSize().systemBarsPadding().testTag("register-screen")) {
        V4TopBar(
            title = appString(R.string.v4_auth_register_title),
            navigation = { V4BackButton(viewModel::toggleMode, Modifier.testTag("register-back")) },
        )
        Column(
            Modifier
                .weight(1f)
                .fillMaxWidth()
                .imePadding()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 24.dp)
                .padding(top = 8.dp, bottom = 30.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            // 说明“手机号将作为登录账号”只在手机号规则生效时显示（普通账号注册不提手机号）。
            if (state.isPhoneAccountMode) {
                Text(
                    appString(R.string.v4_auth_register_lead),
                    style = V4Theme.typography.md,
                    color = colors.textSecondary,
                    textAlign = TextAlign.Center,
                    modifier = Modifier.padding(bottom = 18.dp).testTag("auth-description"),
                )
            }
            AuthRequestErrorBanner(state, onOpenDiagnostics)
            AccountFields(state, viewModel)
            V4SysField(
                label = "${appString(R.string.nickname)} · ${appString(R.string.optional)}",
                value = state.nickname,
                onValueChange = viewModel::onNicknameChange,
                tag = "nickname-input",
                placeholder = appString(R.string.nickname_hint),
                error = state.errorMessage.takeIf { state.errorField == AuthFormField.Nickname },
                errorTag = "auth-error",
                modifier = Modifier.padding(bottom = 14.dp),
            )
            AuthPasswordInput(
                state = state,
                value = state.password,
                onValueChange = viewModel::onPasswordChange,
                label = appString(R.string.password),
                placeholder = appString(R.string.password_minimum),
                tag = "password-input",
                field = AuthFormField.Password,
                hint = appString(R.string.auth_password_hint),
                hintTag = "auth-password-hint",
            )
            AuthPasswordInput(
                state = state,
                value = state.passwordConfirmation,
                onValueChange = viewModel::onPasswordConfirmationChange,
                label = appString(R.string.confirm_password),
                placeholder = appString(R.string.confirm_password_hint),
                tag = "password-confirmation-input",
                field = AuthFormField.Confirmation,
                imeAction = ImeAction.Done,
                onDone = viewModel::submit,
            )
            Box(Modifier.padding(top = 4.dp, bottom = 14.dp)) {
                AuthConsent(state.hasAcceptedTerms, viewModel::setAcceptedTerms, onOpenDocument)
            }
            V4SysPrimaryButton(
                text = appString(if (state.isLoading) R.string.v4_auth_registering else R.string.register_and_login),
                onClick = viewModel::submit,
                loading = state.isLoading,
                tag = "auth-submit",
            )
            V4SysLink(
                appString(R.string.v4_auth_have_account_login),
                onClick = viewModel::toggleMode,
                color = colors.accent,
                bold = true,
                small = false,
                modifier = Modifier.padding(top = 10.dp).testTag("toggle-auth-mode"),
            )
        }
    }
}

/** 找回密码（原型 `reset`）：后端没有自助找回，只说明联系管理员；无客服联系方式数据，不显示该分组。 */
@Composable
private fun ResetPasswordPage(onBack: () -> Unit) {
    val colors = V4Theme.colors
    Column(Modifier.fillMaxSize().systemBarsPadding().testTag("auth-reset-content")) {
        V4TopBar(
            title = appString(R.string.auth_forgot_password),
            style = V4TopBarStyle.Grouped,
            navigation = { V4BackButton(onBack, Modifier.testTag("auth-reset-back-button")) },
        )
        Column(Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState())) {
            Column(
                Modifier.fillMaxWidth().padding(horizontal = 32.dp, vertical = 12.dp).testTag("auth-reset-notice"),
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                Box(Modifier.size(64.dp).background(colors.accentSoft, CircleShape), contentAlignment = Alignment.Center) {
                    V4Icon(R.drawable.v4_ic_key, contentDescription = null, size = 30.dp, tint = colors.accent)
                }
                Text(
                    appString(R.string.auth_reset_notice_title),
                    style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold),
                    color = colors.text,
                    textAlign = TextAlign.Center,
                    modifier = Modifier.padding(top = 12.dp, bottom = 4.dp),
                )
                Text(
                    appString(R.string.auth_reset_notice_body),
                    style = V4Theme.typography.sm.copy(lineHeight = 20.sp),
                    color = colors.textSecondary,
                    textAlign = TextAlign.Center,
                )
            }
            V4SysSection(title = appString(R.string.v4_reset_steps_title)) {
                V4SysStep(1, appString(R.string.v4_reset_step1_title), appString(R.string.v4_reset_step1_detail))
                V4SysStep(2, appString(R.string.v4_reset_step2_title), appString(R.string.v4_reset_step2_detail))
                V4SysStep(3, appString(R.string.v4_reset_step3_title), appString(R.string.v4_reset_step3_detail))
            }
            VSpace(14.dp)
            V4SysNote(appString(R.string.auth_reset_notice_warning), modifier = Modifier.testTag("auth-reset-warning"))
            V4SysPrimaryButton(
                text = appString(R.string.back_to_login),
                onClick = onBack,
                tag = "auth-reset-back",
                modifier = Modifier.padding(horizontal = 16.dp, vertical = 20.dp),
            )
        }
    }
}

/** 账号输入：手机号规则生效时为“国家 / 地区”只读行 + 带区号的手机号；否则为普通账号。 */
@Composable
private fun AccountFields(state: AuthUiState, viewModel: AuthViewModel) {
    val rule = state.phoneRule
    val accountError = state.errorMessage.takeIf { state.errorField == AuthFormField.Account }
    if (rule != null && state.isPhoneAccountMode) {
        val locale = Locale.forLanguageTag(LocalAppLanguage.current.languageTag)
        V4AuthCountry.name(rule.countryCode, locale)?.let { name ->
            V4SysReadonlyField(
                label = appString(R.string.v4_auth_country),
                value = name,
                trailing = "+${rule.countryCode}",
                modifier = Modifier.padding(bottom = 14.dp).testTag("auth-country"),
            )
        }
        val hint = when (val h = V4PhoneHint.of(state.phoneLocalNumber, rule)) {
            is V4PhoneHint.LocalOnly -> appString(R.string.v4_auth_phone_local_hint, h.length)
            is V4PhoneHint.Remaining -> appString(R.string.v4_auth_phone_remaining, h.count)
            is V4PhoneHint.SavedAs -> appString(R.string.v4_auth_phone_saved_as, h.accountName)
        }
        V4SysField(
            label = appString(R.string.auth_phone_number),
            value = state.phoneLocalNumber,
            onValueChange = viewModel::onPhoneLocalNumberChange,
            tag = "phone-account-input",
            placeholder = appString(R.string.v4_auth_phone_placeholder, rule.localLength),
            prefix = "+${rule.countryCode}",
            prefixTag = "phone-country-code",
            keyboardType = KeyboardType.Number,
            hint = hint,
            hintTag = "phone-account-hint",
            error = accountError,
            errorTag = "auth-error",
            modifier = Modifier.padding(bottom = 14.dp),
        )
    } else {
        V4SysField(
            label = appString(R.string.account),
            value = state.accountName,
            onValueChange = viewModel::onAccountNameChange,
            tag = "account-input",
            placeholder = appString(R.string.enter_account),
            error = accountError,
            errorTag = "auth-error",
            modifier = Modifier.padding(bottom = 14.dp),
        )
    }
}

@Composable
private fun AuthPasswordInput(
    state: AuthUiState,
    value: String,
    onValueChange: (String) -> Unit,
    label: String,
    placeholder: String,
    tag: String,
    field: AuthFormField,
    hint: String? = null,
    hintTag: String? = null,
    imeAction: ImeAction = ImeAction.Next,
    onDone: (() -> Unit)? = null,
) {
    V4SysField(
        label = label,
        value = value,
        onValueChange = onValueChange,
        tag = tag,
        placeholder = placeholder,
        password = true,
        hint = hint,
        hintTag = hintTag,
        error = state.errorMessage.takeIf { state.errorField == field },
        errorTag = "auth-error",
        imeAction = imeAction,
        onDone = onDone,
        modifier = Modifier.padding(bottom = 14.dp),
    )
}

/** 请求失败的顶部提示条：401 账号或密码错误、断网带网络诊断、其它服务端文案；426 交给强制更新页。 */
@Composable
private fun AuthRequestErrorBanner(state: AuthUiState, onOpenDiagnostics: () -> Unit) {
    val message = state.errorMessage
    if (message == null) {
        // 011 T044：被动退出（登录失效 / 封禁 / 删号 / 过期）回到登录页时，同一位置显示一行原因；再次提交时收起。
        state.sessionEndReason?.let { reason ->
            V4SysErrorBanner(
                text = appString(R.string.auth_notice_format, appString(reason.titleRes), appString(reason.bodyRes)),
                icon = R.drawable.v4_ic_alert,
                modifier = Modifier.padding(bottom = 14.dp).testTag("auth-session-end-notice"),
            )
        }
        return
    }
    val kind = state.errorKind
    if (kind is AuthErrorKind.Validation || kind == AuthErrorKind.UpgradeRequired) return
    val network = kind is AuthErrorKind.Network
    V4SysErrorBanner(
        text = message,
        icon = if (network) R.drawable.v4_ic_wifi_off else R.drawable.v4_ic_alert,
        linkLabel = if (network) appString(R.string.network_diagnostics) else null,
        onLink = if (network) onOpenDiagnostics else null,
        linkTag = "auth-error-diagnostics",
        modifier = Modifier.padding(bottom = 14.dp).testTag("auth-error"),
    )
}

/** 协议勾选（原型 `.st-agree`）：复选圈 + “我已阅读并同意《用户协议》和《隐私政策》”。 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun AuthConsent(
    checked: Boolean,
    onCheckedChange: (Boolean) -> Unit,
    onOpenDocument: (SettingsDocumentKind) -> Unit,
) {
    val colors = V4Theme.colors
    val description = appString(R.string.agree_to_terms_description)
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.Center, verticalAlignment = Alignment.CenterVertically) {
        Box(
            Modifier
                .size(36.dp)
                .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Checkbox) { onCheckedChange(!checked) }
                .semantics { contentDescription = description }
                .testTag("agreement-toggle"),
            contentAlignment = Alignment.Center,
        ) {
            V4Check(checked, Modifier.size(20.dp))
        }
        FlowRow(Modifier.weight(1f, fill = false).testTag("auth-consent-content"), itemVerticalAlignment = Alignment.CenterVertically) {
            val prefix = appString(R.string.auth_consent_prefix)
            val suffix = appString(R.string.auth_consent_suffix)
            val style = V4Theme.typography.xs
            if (prefix.isNotEmpty()) Text("$prefix ", style = style, color = colors.textSecondary, modifier = Modifier.testTag("auth-consent-prefix"))
            ConsentLink(appString(R.string.user_agreement), "user-agreement-link") { onOpenDocument(SettingsDocumentKind.UserAgreement) }
            Text(" ${appString(R.string.auth_consent_connector)} ", style = style, color = colors.textSecondary)
            ConsentLink(appString(R.string.privacy_policy), "privacy-policy-link") { onOpenDocument(SettingsDocumentKind.PrivacyPolicy) }
            if (suffix.isNotEmpty()) Text(" $suffix", style = style, color = colors.textSecondary, modifier = Modifier.testTag("auth-consent-suffix"))
        }
    }
}

@Composable
private fun ConsentLink(text: String, tag: String, onClick: () -> Unit) {
    Text(
        text,
        style = V4Theme.typography.xs.copy(fontWeight = FontWeight.Medium),
        color = V4Theme.colors.link,
        modifier = Modifier
            .heightIn(min = 32.dp)
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onClick)
            .padding(vertical = 8.dp)
            .testTag(tag),
    )
}

/** 未勾选协议（原型 `login/terms`）：“返回勾选 / 同意并继续”。 */
@Composable
private fun androidx.compose.foundation.layout.BoxScope.TermsAlert(
    visible: Boolean,
    onDismiss: () -> Unit,
    onAgree: () -> Unit,
    onOpenDocument: (SettingsDocumentKind) -> Unit,
) {
    V4SysAlert(
        visible = visible,
        title = appString(R.string.auth_terms_prompt_title),
        text = appString(R.string.auth_terms_prompt_body),
        onDismiss = onDismiss,
        modifier = Modifier.testTag("auth-terms-dialog"),
        body = {
            Row(Modifier.padding(top = 8.dp), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                ConsentLink(appString(R.string.user_agreement), "auth-terms-user-agreement") { onOpenDocument(SettingsDocumentKind.UserAgreement) }
                ConsentLink(appString(R.string.privacy_policy), "auth-terms-privacy-policy") { onOpenDocument(SettingsDocumentKind.PrivacyPolicy) }
            }
        },
    ) {
        V4SysAlertButton(appString(R.string.auth_terms_prompt_confirm), onDismiss, Modifier.weight(1f), tag = "auth-terms-dismiss")
        V4SysAlertButton(appString(R.string.v4_auth_agree_continue), onAgree, Modifier.weight(1f), primary = true, tag = "auth-terms-agree")
    }
}

/** 登录页语言选择（正常版；西语固定版无入口）：v4 底部面板，列表同设置“语言”页。 */
@Composable
private fun androidx.compose.foundation.layout.BoxScope.LanguageSheet(
    visible: Boolean,
    current: AppLanguage,
    onDismiss: () -> Unit,
    onSelect: (AppLanguage) -> Unit,
) {
    val colors = V4Theme.colors
    V4Sheet(visible = visible, onDismiss = onDismiss, title = appString(R.string.language), modifier = Modifier.testTag("auth-language-sheet")) {
        Column(Modifier.padding(horizontal = 16.dp).padding(bottom = 16.dp).background(colors.sectionBackground, RoundedCornerShape(12.dp))) {
            AppLanguage.options().forEachIndexed { index, option ->
                Row(
                    Modifier
                        .fillMaxWidth()
                        .heightIn(min = 48.dp)
                        .clickable(role = Role.RadioButton) { onSelect(option) }
                        .padding(horizontal = 14.dp)
                        .testTag("auth-language-${option.name}"),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(appLanguageName(option), style = V4Theme.typography.md, color = colors.text, modifier = Modifier.weight(1f))
                    if (option == current) V4Icon(R.drawable.v4_ic_check, contentDescription = null, size = 20.dp, tint = colors.accent)
                }
                if (index < AppLanguage.options().lastIndex) {
                    Box(Modifier.fillMaxWidth().padding(start = 14.dp).size(width = 0.dp, height = 0.5.dp).background(colors.separator))
                }
            }
        }
    }
}

/** 协议页（登录前从登录 / 注册页打开）：与登录后同一个 v4 页面。 */
@Composable
fun LegalDocumentScreen(
    state: SettingsDocumentUiState,
    onBack: () -> Unit,
    windowInsets: WindowInsets = WindowInsets.safeDrawing,
    onRetry: (() -> Unit)? = null,
) {
    V4LegalDocumentPage(state = state, onBack = onBack, windowInsets = windowInsets, onRetry = onRetry)
}

internal fun legalDocumentText(content: String): AnnotatedString {
    val html = Html.fromHtml(content, Html.FROM_HTML_MODE_LEGACY)
    val bulletStarts = html.getSpans(0, html.length, BulletSpan::class.java).map { html.getSpanStart(it) }.toSet()
    val offsets = IntArray(html.length + 1)
    val readable = buildString {
        html.forEachIndexed { index, character ->
            if (index in bulletStarts) append("• ")
            offsets[index] = length
            append(character)
        }
        offsets[html.length] = length
    }
    return AnnotatedString.Builder(readable).apply {
        html.getSpans(0, html.length, Any::class.java).forEach { span ->
            val style = when (span) {
                is StyleSpan -> SpanStyle(
                    fontWeight = if (span.style and android.graphics.Typeface.BOLD != 0) FontWeight.Bold else null,
                    fontStyle = if (span.style and android.graphics.Typeface.ITALIC != 0) FontStyle.Italic else null,
                )
                is RelativeSizeSpan -> SpanStyle(fontSize = span.sizeChange.em)
                is UnderlineSpan -> SpanStyle(textDecoration = TextDecoration.Underline)
                else -> null
            }
            if (style != null) addStyle(style, offsets[html.getSpanStart(span)], offsets[html.getSpanEnd(span)])
        }
    }.toAnnotatedString()
}
