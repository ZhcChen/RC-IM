package com.redcode.im.androidapp.feature.settings.v4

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
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AuthDevice
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.LoginHistoryRecord
import com.redcode.im.androidapp.e2ee.E2eeDeviceInfo
import com.redcode.im.androidapp.feature.auth.legalDocumentText
import com.redcode.im.androidapp.feature.settings.DeactivateViewModel
import com.redcode.im.androidapp.feature.settings.E2eeDeviceManagementUiState
import com.redcode.im.androidapp.feature.settings.E2eeDeviceManagementViewModel
import com.redcode.im.androidapp.feature.settings.FeedbackCategories
import com.redcode.im.androidapp.feature.settings.FeedbackViewModel
import com.redcode.im.androidapp.feature.settings.LoginDevicesViewModel
import com.redcode.im.androidapp.feature.settings.LoginHistoryViewModel
import com.redcode.im.androidapp.feature.settings.PasswordViewModel
import com.redcode.im.androidapp.feature.settings.SettingsDocumentUiState
import com.redcode.im.androidapp.feature.settings.VersionViewModel
import com.redcode.im.androidapp.ui.brand.BrandLogo
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Alert
import com.redcode.im.androidapp.ui.v4.V4Button
import com.redcode.im.androidapp.ui.v4.V4ButtonKind
import com.redcode.im.androidapp.ui.v4.V4ErrorState
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4IconBlock
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4Loading
import com.redcode.im.androidapp.ui.v4.V4OverlayHost
import com.redcode.im.androidapp.ui.v4.V4RowTone
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4SettingsRow
import com.redcode.im.androidapp.ui.v4.V4Check
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.update.updateFailureMessageRes

// v4 设置子页（011 T030，原型 ui-v4/mobile/pages/settings.js 的 account / devices / history / e2ee / password /
// deactivate / feedback / about 与 legal）：只换视图层，数据与动作沿用 v3 的 ViewModel；testTag 尽量与 v3 同名。

// region 账号与安全

/** 账号与安全（原型 `account`）：账号、安全入口（修改密码 / 登录设备 / 登录记录 / 加密设备 / 黑名单）、注销账号。 */
@Composable
internal fun V4AccountSecurityPage(
    currentUser: AuthUser,
    showE2eeDevices: Boolean,
    e2eeDeviceSummary: String,
    onBack: () -> Unit,
    onOpenLoginDevices: () -> Unit,
    onOpenE2eeDevices: () -> Unit,
    onOpenLoginHistory: () -> Unit,
    onOpenPassword: () -> Unit,
    onOpenBlockedUsers: () -> Unit,
    onOpenDeactivate: () -> Unit,
) {
    V4AcctScaffold(
        title = appString(R.string.account_security),
        onBack = onBack,
        modifier = Modifier.testTag("account-security-screen"),
        scrollTag = "account-security-list",
    ) {
        Spacer(Modifier.height(8.dp))
        V4Section(title = appString(R.string.account_info)) {
            V4ListRow(
                label = appString(R.string.account),
                trailing = V4RowTrailing.Value(currentUser.accountName),
                modifier = Modifier.testTag("account-security-account"),
            )
        }
        V4Section(title = appString(R.string.sign_in_security)) {
            V4SettingsRow(
                R.drawable.v4_ic_key, V4IconTint.Blue, appString(R.string.change_password),
                subtitle = appString(R.string.change_password_description),
                modifier = Modifier.testTag("settings-password"),
                onClick = onOpenPassword,
            )
            V4SettingsRow(
                R.drawable.v4_ic_devices, V4IconTint.Orange, appString(R.string.login_devices),
                subtitle = appString(R.string.login_devices_description),
                divider = true,
                modifier = Modifier.testTag("settings-login-devices"),
                onClick = onOpenLoginDevices,
            )
            V4SettingsRow(
                R.drawable.v4_ic_clock, V4IconTint.Gray, appString(R.string.login_history),
                subtitle = appString(R.string.login_history_description),
                divider = true,
                modifier = Modifier.testTag("settings-login-history"),
                onClick = onOpenLoginHistory,
            )
            if (showE2eeDevices) {
                V4SettingsRow(
                    R.drawable.v4_ic_shield, V4IconTint.Green, appString(R.string.encryption_devices),
                    subtitle = e2eeDeviceSummary.ifBlank { appString(R.string.encryption_devices_description) },
                    divider = true,
                    modifier = Modifier.testTag("settings-e2ee-devices"),
                    onClick = onOpenE2eeDevices,
                )
            }
            V4SettingsRow(
                R.drawable.v4_ic_ct_block, V4IconTint.Red, appString(R.string.blocked_users),
                subtitle = appString(R.string.blocked_users_description),
                divider = true,
                modifier = Modifier.testTag("settings-blocked"),
                onClick = onOpenBlockedUsers,
            )
        }
        V4Section(footer = appString(R.string.deactivate_account_description)) {
            V4ListRow(
                label = appString(R.string.deactivate_account),
                tone = V4RowTone.Danger,
                modifier = Modifier.testTag("settings-deactivate"),
                onClick = onOpenDeactivate,
            )
        }
    }
}

// endregion

// region 登录设备

/** 登录设备（原型 `devices`）：说明头、当前设备、其他设备（下线确认）、登录记录入口；加载 / 错误 / 空态。 */
@Composable
internal fun V4LoginDevicesPage(
    viewModel: LoginDevicesViewModel,
    onBack: () -> Unit,
    onOpenLoginHistory: (() -> Unit)? = null,
) {
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    var pendingRevoke by remember { mutableStateOf<AuthDevice?>(null) }
    val active = state.activeDevices
    val phase = v4AcctListPhase(state.isLoading, state.errorMessage, active.isEmpty())
    V4AcctScaffold(
        title = appString(R.string.login_devices),
        onBack = onBack,
        modifier = Modifier.testTag("login-devices-screen"),
        overlay = {
            pendingRevoke?.let { device ->
                V4OverlayHost(onDismissed = { pendingRevoke = null }) { visible, dismiss ->
                    Box(Modifier.fillMaxSize().testTag("login-devices-confirmation-dialog")) {
                        V4Alert(
                            visible = visible,
                            title = appString(R.string.g2_revoke_device_title),
                            text = appString(R.string.g2_revoke_device_body),
                            confirmLabel = appString(R.string.g2_revoke_login),
                            danger = true,
                            onConfirm = { viewModel.revoke(device.deviceId) },
                            onDismiss = dismiss,
                            confirmTestTag = "login-devices-confirm",
                        )
                    }
                }
            }
        },
    ) {
        V4AcctHero(
            icon = R.drawable.v4_ic_devices,
            title = appString(R.string.g2_active_devices_count, active.size),
            text = appString(R.string.v4_acct_devices_hero),
            modifier = Modifier.testTag("login-devices-summary"),
        )
        V4AcctPhaseContent(
            phase = phase,
            loadingText = appString(R.string.g2_devices_loading),
            errorTitle = appString(R.string.g2_devices_load_failed),
            errorMessage = state.errorMessage,
            emptyTitle = appString(R.string.g2_devices_empty),
            onRetry = viewModel::refresh,
            emptyIcon = R.drawable.v4_ic_devices,
            loadingTag = "login-devices-loading",
            errorTag = "login-devices-error",
            retryTag = "login-devices-retry",
            emptyTag = "login-devices-empty",
        ) {
            state.successMessage?.let { V4AcctNote(it, textTag = "login-devices-success") }
            state.errorMessage?.let {
                V4AcctNote(
                    it,
                    warn = true,
                    textTag = "login-devices-error",
                    linkLabel = appString(R.string.retry),
                    linkTag = "login-devices-retry",
                    onLink = viewModel::refresh,
                )
            }
            val split = v4AcctSplitDevices(active)
            if (split.current.isNotEmpty()) {
                V4Section(title = appString(R.string.v4_acct_devices_current_section)) {
                    split.current.forEachIndexed { index, device ->
                        V4AcctDeviceRow(device, divider = index > 0) {
                            V4AcctTag(appString(R.string.g2_current), V4AcctTagKind.Ok)
                        }
                    }
                }
            }
            if (split.others.isEmpty()) {
                V4Section(title = appString(R.string.v4_acct_devices_others_title)) {
                    Row(
                        Modifier.fillMaxWidth().padding(14.dp).testTag("login-devices-no-others"),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                    ) {
                        V4Icon(R.drawable.v4_ic_check_circle, contentDescription = null, size = 20.dp, tint = V4Theme.colors.success)
                        Text(appString(R.string.v4_acct_devices_no_others), style = V4Theme.typography.md, color = V4Theme.colors.textSecondary)
                    }
                }
            } else {
                V4Section(
                    title = appString(R.string.v4_acct_devices_others_section, split.others.size),
                    footer = appString(R.string.v4_acct_devices_others_footer),
                ) {
                    split.others.forEachIndexed { index, device ->
                        val operating = state.operatingDeviceId == device.deviceId
                        V4AcctDeviceRow(device, divider = index > 0) {
                            V4AcctPill(
                                text = appString(if (operating) R.string.g2_revoking else R.string.revoke),
                                onClick = { pendingRevoke = device },
                                danger = true,
                                busy = operating,
                                enabled = state.operatingDeviceId == null,
                                modifier = Modifier.testTag("auth-device-revoke-${device.deviceId}"),
                            )
                        }
                    }
                }
            }
        }
        if (onOpenLoginHistory != null) {
            V4Section {
                V4SettingsRow(
                    R.drawable.v4_ic_clock, V4IconTint.Gray, appString(R.string.login_history),
                    modifier = Modifier.testTag("login-devices-history"),
                    onClick = onOpenLoginHistory,
                )
            }
        }
    }
}

@Composable
private fun V4AcctDeviceRow(device: AuthDevice, divider: Boolean, trailing: @Composable () -> Unit) {
    val platform = v4AcctPlatformLabel(device.platform).text()
    val subtitle = if (device.isCurrent) platform else "$platform · ${v4AcctDeviceActivity(device.lastSeenAt).text()}"
    V4AcctItemRow(
        icon = v4AcctDeviceIcon(device.platform),
        tint = v4AcctDeviceTint(device.platform),
        title = v4AcctDeviceName(device).text(),
        subtitles = listOf(subtitle),
        divider = divider,
        modifier = Modifier.testTag("auth-device-${device.deviceId}"),
        trailing = trailing,
    )
}

// endregion

// region 登录记录

/** 登录记录（原型 `history`）：失败提示条、按天分组的记录（结果标签与时间）；加载 / 错误 / 空态。 */
@Composable
internal fun V4LoginHistoryPage(
    viewModel: LoginHistoryViewModel,
    onBack: () -> Unit,
    onOpenPassword: (() -> Unit)? = null,
) {
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    LaunchedEffect(viewModel) { viewModel.refresh() }
    val phase = v4AcctListPhase(state.isLoading, state.errorMessage, state.records.isEmpty())
    V4AcctScaffold(
        title = appString(R.string.login_history),
        onBack = onBack,
        modifier = Modifier.testTag("login-history-screen"),
    ) {
        V4AcctPhaseContent(
            phase = phase,
            loadingText = appString(R.string.g2_login_history_loading),
            errorTitle = appString(R.string.g2_login_history_load_failed),
            errorMessage = state.errorMessage,
            emptyTitle = appString(R.string.g2_login_history_empty),
            emptyText = appString(R.string.g2_login_history_empty_hint),
            onRetry = viewModel::refresh,
            emptyIcon = R.drawable.v4_ic_clock,
            loadingTag = "login-history-loading",
            errorTag = "login-history-error",
            retryTag = "login-history-retry",
            emptyTag = "login-history-empty",
        ) {
            Column(Modifier.fillMaxWidth().testTag("login-history-content")) {
                val failures = v4AcctHistoryFailureCount(state.records)
                state.errorMessage?.let {
                    V4AcctNote(it, warn = true, textTag = "login-history-error", linkLabel = appString(R.string.retry), linkTag = "login-history-retry", onLink = viewModel::refresh)
                }
                if (failures > 0) {
                    V4AcctNote(
                        appString(R.string.v4_acct_history_failed_note, failures),
                        warn = true,
                        textTag = "login-history-failed-note",
                        linkLabel = onOpenPassword?.let { appString(R.string.change_password) },
                        linkTag = "login-history-change-password",
                        onLink = onOpenPassword,
                    )
                } else {
                    Spacer(Modifier.height(8.dp))
                }
                v4AcctHistoryGroups(state.records).forEach { group ->
                    V4Section(title = group.title.text()) {
                        group.records.forEachIndexed { index, record -> V4AcctHistoryRow(record, divider = index > 0) }
                    }
                }
            }
        }
    }
}

@Composable
private fun V4AcctHistoryRow(record: LoginHistoryRecord, divider: Boolean) {
    V4AcctItemRow(
        icon = v4AcctDeviceIcon(record.platform),
        tint = if (record.success) V4IconTint.Gray else V4IconTint.Red,
        title = v4AcctHistoryDeviceLabel(record).text(),
        subtitles = listOf("${v4AcctHistoryLocation(record)} · ${v4AcctLoginMethod(record.loginMethod).text()}"),
        divider = divider,
        modifier = Modifier.testTag("login-history-record-${record.id}"),
    ) {
        Column(horizontalAlignment = Alignment.End, verticalArrangement = Arrangement.spacedBy(3.dp)) {
            Text(v4AcctHistoryTime(record).text(), style = V4Theme.typography.sm, color = V4Theme.colors.textSecondary)
            V4AcctTag(v4AcctHistoryTag(record).text(), if (record.success) V4AcctTagKind.Ok else V4AcctTagKind.Bad)
        }
    }
}

// endregion

// region 加密设备

/** 加密设备（原型 `e2ee`）：说明头、待批准（批准）、已批准设备（指纹、当前标签、撤销）；加载 / 错误 / 空态。 */
@Composable
internal fun V4E2eeDevicesPage(
    uiState: E2eeDeviceManagementUiState?,
    viewModel: E2eeDeviceManagementViewModel?,
    onBack: () -> Unit,
    onRetry: () -> Unit = { viewModel?.refresh() },
) {
    val devices = uiState?.devices.orEmpty()
    val phase = v4AcctListPhase(uiState?.isLoading == true, uiState?.errorMessage, devices.isEmpty())
    V4AcctScaffold(
        title = appString(R.string.encryption_devices),
        onBack = onBack,
        modifier = Modifier.testTag("e2ee-devices-screen"),
    ) {
        V4AcctHero(icon = R.drawable.v4_ic_shield, text = appString(R.string.e2ee_device_safety_hint))
        V4AcctPhaseContent(
            phase = phase,
            loadingText = appString(R.string.loading_devices),
            errorTitle = appString(R.string.v4_acct_e2ee_load_failed),
            errorMessage = uiState?.errorMessage,
            emptyTitle = appString(R.string.no_encryption_devices),
            onRetry = onRetry,
            emptyIcon = R.drawable.v4_ic_shield,
            loadingTag = "e2ee-devices-loading",
            errorTag = "e2ee-devices-error",
            retryTag = "e2ee-devices-retry",
            emptyTag = "e2ee-devices-empty",
        ) {
            val state = uiState ?: return@V4AcctPhaseContent
            state.errorMessage?.let {
                V4AcctNote(it, warn = true, textTag = "e2ee-devices-error", linkLabel = appString(R.string.retry), linkTag = "e2ee-devices-retry", onLink = onRetry)
            }
            val split = v4AcctSplitE2ee(state.devices, state.currentDeviceId)
            if (split.pending.isNotEmpty()) {
                V4Section(
                    title = appString(R.string.v4_acct_e2ee_pending_section, split.pending.size),
                    footer = appString(R.string.e2ee_device_pending_hint),
                ) {
                    split.pending.forEachIndexed { index, device -> V4AcctE2eeRow(device, state, viewModel, divider = index > 0) }
                }
            }
            if (split.others.isNotEmpty()) {
                V4Section(title = appString(R.string.v4_acct_e2ee_approved_section)) {
                    split.others.forEachIndexed { index, device -> V4AcctE2eeRow(device, state, viewModel, divider = index > 0) }
                }
            }
        }
    }
}

@Composable
private fun V4AcctE2eeRow(
    device: E2eeDeviceInfo,
    state: E2eeDeviceManagementUiState,
    viewModel: E2eeDeviceManagementViewModel?,
    divider: Boolean,
) {
    val isCurrent = device.id == state.currentDeviceId
    V4AcctItemRow(
        icon = R.drawable.v4_ic_smartphone,
        tint = v4AcctE2eeTint(device.status),
        title = device.deviceLabel.ifBlank { appString(R.string.unnamed_device) },
        titleTag = if (isCurrent) appString(R.string.g2_current) else null,
        subtitles = listOf(v4AcctE2eeStatus(device.status).text()),
        subtitleDanger = device.status == V4AcctE2eeRevoked,
        divider = divider,
        modifier = Modifier.testTag("e2ee-device-${device.id}"),
        extra = {
            if (device.credentialFingerprint.isNotBlank()) {
                SelectionContainer {
                    Text(
                        appString(R.string.e2ee_device_fingerprint, device.credentialFingerprint),
                        style = V4Theme.typography.xs,
                        color = V4Theme.colors.textSecondary,
                        modifier = Modifier.testTag("e2ee-device-fingerprint-${device.id}"),
                    )
                }
            }
        },
    ) {
        val idle = state.operatingDeviceId == null
        when {
            state.operatingDeviceId == device.id -> V4Spinner(size = 18.dp)
            else -> when (v4AcctE2eeAction(device, state.currentDeviceId)) {
                V4AcctE2eeAction.Approve ->
                    V4AcctPill(
                        appString(R.string.approve),
                        onClick = { viewModel?.approve(device) },
                        primary = true,
                        enabled = idle,
                        modifier = Modifier.testTag("e2ee-device-approve-${device.id}"),
                    )
                V4AcctE2eeAction.Revoke ->
                    V4AcctPill(
                        appString(R.string.revoke),
                        onClick = { viewModel?.revoke(device) },
                        danger = true,
                        enabled = idle,
                        modifier = Modifier.testTag("e2ee-device-revoke-${device.id}"),
                    )
                V4AcctE2eeAction.None -> Unit
            }
        }
    }
}

// endregion

// region 修改密码

/** 修改密码（原型 `password`）：当前 / 新 / 确认密码（可显示密码）、规则提示、主按钮；成功态。 */
@Composable
internal fun V4PasswordPage(viewModel: PasswordViewModel, onBack: () -> Unit) {
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    V4AcctScaffold(
        title = appString(R.string.change_password),
        onBack = onBack,
        modifier = Modifier.testTag("password-screen"),
    ) {
        if (state.isSuccess) {
            V4AcctResult(
                title = appString(R.string.g2_password_changed),
                text = appString(R.string.g2_password_changed_hint),
                actionLabel = appString(R.string.g2_done),
                onAction = {
                    viewModel.reset()
                    onBack()
                },
                titleTag = "password-success",
                actionTag = "password-reset-form",
            )
            return@V4AcctScaffold
        }
        val errorField = v4AcctPasswordErrorField(state.errorMessage)
        fun errorFor(field: V4AcctPasswordField) = state.errorMessage.takeIf { errorField == field }
        Spacer(Modifier.height(8.dp))
        V4AcctField(
            value = state.currentPassword,
            onValueChange = viewModel::onCurrentPasswordChange,
            tag = "password-current",
            label = appString(R.string.g2_old_password),
            placeholder = appString(R.string.g2_old_password_hint),
            error = errorFor(V4AcctPasswordField.Current),
            errorTag = "password-error",
            password = true,
        )
        V4AcctField(
            value = state.newPassword,
            onValueChange = viewModel::onNewPasswordChange,
            tag = "password-new",
            label = appString(R.string.g2_new_password),
            placeholder = appString(R.string.g2_new_password_hint),
            hint = appString(R.string.g2_password_rule),
            error = errorFor(V4AcctPasswordField.New),
            errorTag = "password-error",
            password = true,
        )
        V4AcctField(
            value = state.confirmation,
            onValueChange = viewModel::onConfirmationChange,
            tag = "password-confirmation",
            label = appString(R.string.g2_confirm_new_password),
            placeholder = appString(R.string.g2_confirm_new_password_hint),
            error = errorFor(V4AcctPasswordField.Confirm),
            errorTag = "password-error",
            password = true,
        )
        V4AcctFootButton(
            text = appString(if (state.isSubmitting) R.string.g2_changing else R.string.change_password),
            onClick = viewModel::submit,
            tag = "password-submit",
            enabled = state.canSubmit,
        )
    }
}

// endregion

// region 注销账号

/** 注销账号（原型 `deactivate`）：危险说明头、“我已了解”勾选、确认短语输入、危险主按钮 + 二次确认；完成态。 */
@Composable
internal fun V4DeactivatePage(
    viewModel: DeactivateViewModel,
    onBack: () -> Unit,
    onComplete: () -> Unit,
) {
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    var confirmationVisible by remember { mutableStateOf(false) }
    val phrase = appString(R.string.deactivate_account)
    V4AcctScaffold(
        title = appString(R.string.deactivate_account),
        onBack = if (state.isSuccess) null else onBack,
        modifier = Modifier.testTag("deactivate-screen"),
        overlay = {
            if (confirmationVisible && !state.isSuccess) {
                V4OverlayHost(onDismissed = { confirmationVisible = false }) { visible, dismiss ->
                    Box(Modifier.fillMaxSize().testTag("deactivate-confirmation-dialog")) {
                        V4Alert(
                            visible = visible,
                            title = appString(R.string.g2_deactivate_confirm_title),
                            text = appString(R.string.g2_deactivate_confirm_body),
                            confirmLabel = appString(R.string.g2_confirm_deactivate),
                            danger = true,
                            onConfirm = viewModel::submit,
                            onDismiss = dismiss,
                            confirmTestTag = "deactivate-confirm",
                        )
                    }
                }
            }
        },
    ) {
        if (state.isSuccess) {
            V4AcctResult(
                title = appString(R.string.g2_deactivate_done_title),
                text = appString(R.string.g2_deactivate_done_body),
                actionLabel = appString(R.string.g2_done),
                onAction = onComplete,
                titleTag = "deactivate-success",
                textTag = "deactivate-success-message",
                actionTag = "deactivate-complete",
            )
            return@V4AcctScaffold
        }
        V4AcctHero(
            icon = R.drawable.v4_ic_alert,
            title = appString(R.string.g2_deactivate_irreversible),
            text = appString(R.string.g2_deactivate_warning_detail),
            danger = true,
        )
        V4Section {
            Row(
                Modifier
                    .fillMaxWidth()
                    .heightIn(min = 46.dp)
                    .toggleable(
                        value = state.agreed,
                        interactionSource = remember { MutableInteractionSource() },
                        indication = null,
                        role = Role.Checkbox,
                        onValueChange = viewModel::onAgreedChange,
                    )
                    .testTag("deactivate-agreement")
                    .padding(horizontal = 14.dp, vertical = 10.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                Text(appString(R.string.g2_deactivate_ack), style = V4Theme.typography.md, color = V4Theme.colors.text, modifier = Modifier.weight(1f))
                V4Check(state.agreed)
            }
        }
        V4AcctField(
            value = state.confirmation,
            onValueChange = viewModel::onConfirmationChange,
            tag = "deactivate-confirmation",
            label = appString(R.string.g2_deactivate_type_to_confirm, phrase),
            placeholder = phrase,
            error = state.errorMessage,
            errorTag = "deactivate-error",
        )
        V4AcctFootButton(
            text = appString(if (state.isSubmitting) R.string.g2_deactivating else R.string.g2_deactivate_permanent),
            onClick = { confirmationVisible = true },
            tag = "deactivate-submit",
            enabled = state.canSubmit,
            kind = V4ButtonKind.Danger,
        )
    }
}

// endregion

// region 帮助与反馈

/** 帮助与反馈（原型 `feedback`）：问题类型、描述（计数）、联系方式、提交；完成态。 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun V4FeedbackPage(viewModel: FeedbackViewModel, onBack: () -> Unit) {
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    V4AcctScaffold(
        title = appString(R.string.feedback),
        onBack = onBack,
        modifier = Modifier.testTag("feedback-screen"),
    ) {
        if (state.isSuccess) {
            V4AcctResult(
                title = appString(R.string.feedback_submitted),
                text = appString(R.string.feedback_thanks),
                actionLabel = appString(R.string.continue_feedback),
                onAction = viewModel::reset,
                iconTag = "feedback-success-icon",
                titleTag = "feedback-success",
                actionTag = "feedback-continue",
            )
            return@V4AcctScaffold
        }
        Column(Modifier.fillMaxWidth().testTag("feedback-form")) {
            V4AcctSectionLabel(appString(R.string.feedback_category))
            FlowRow(
                Modifier.fillMaxWidth().padding(horizontal = 16.dp),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                FeedbackCategories.all.forEach { category ->
                    V4AcctChoiceChip(
                        text = appString(FeedbackCategories.labelRes(category)),
                        selected = state.category == category,
                        onClick = { viewModel.onCategoryChange(category) },
                        modifier = Modifier.testTag("feedback-category-${category.wire}"),
                    )
                }
            }
            Spacer(Modifier.height(8.dp))
            V4AcctField(
                value = state.content,
                onValueChange = viewModel::onContentChange,
                tag = "feedback-content",
                label = appString(R.string.feedback_content),
                placeholder = appString(R.string.feedback_content_hint),
                minLines = 5,
            )
            Text(
                v4AcctCounter(state.contentCount, V4AcctFeedbackMaxLength),
                style = V4Theme.typography.xs,
                color = V4Theme.colors.textSecondary,
                textAlign = TextAlign.End,
                modifier = Modifier.fillMaxWidth().padding(horizontal = 32.dp).testTag("feedback-content-count"),
            )
            // 019 FR-032：截图（≤4，系统图片选择器）与“附带设备信息与诊断日志”（默认开，上传前脱敏）。
            V4FeedbackScreenshots(state = state, viewModel = viewModel)
            V4AcctField(
                value = state.contact,
                onValueChange = viewModel::onContactChange,
                tag = "feedback-contact",
                label = appString(R.string.contact_optional),
                placeholder = appString(R.string.contact_hint),
                error = state.errorMessage,
                errorTag = "feedback-error",
            )
            V4Section {
                V4ListRow(
                    label = appString(R.string.v4_019s_feedback_diagnostics),
                    subtitle = appString(R.string.v4_019s_feedback_diagnostics_hint),
                    trailing = V4RowTrailing.Switch(state.includeDiagnostics, viewModel::onIncludeDiagnosticsChange),
                    enabled = !state.isSubmitting,
                    modifier = Modifier.testTag("feedback-diagnostics"),
                )
            }
            V4AcctFootButton(
                text = appString(if (state.isSubmitting) R.string.feedback_submitting else R.string.submit_feedback),
                onClick = viewModel::submit,
                tag = "feedback-submit",
                enabled = state.canSubmit,
            )
        }
    }
}

@Composable
private fun V4AcctSectionLabel(text: String) {
    Text(
        text.uppercase(),
        style = V4Theme.typography.sectionTitle,
        color = V4Theme.colors.textSecondary,
        modifier = Modifier.padding(start = 32.dp, end = 32.dp, top = 14.dp, bottom = 8.dp),
    )
}

/** 问题类型选择（原型 `K.seg`；分类较长的语言会换行，所以用可换行的胶囊组）。 */
@Composable
private fun V4AcctChoiceChip(text: String, selected: Boolean, onClick: () -> Unit, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Box(
        modifier
            .heightIn(min = 34.dp)
            .background(if (selected) colors.accent else colors.sectionBackground, CircleShape)
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.RadioButton, onClick = onClick)
            .padding(horizontal = 14.dp, vertical = 7.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            text,
            style = V4Theme.typography.sm.copy(fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal),
            color = if (selected) colors.accentText else colors.text,
        )
    }
}

// endregion

// region 关于 / 版本

/**
 * 关于（原型 `about`）：Logo + 应用名 + 版本、更新卡片（检查中 / 失败 / 已是最新 / 新版本下载安装）、自动下载开关、
 * 协议入口（可选）。强制更新时不显示返回钮并吞掉系统返回（与 v3 一致）。
 */
@Composable
internal fun V4VersionPage(
    viewModel: VersionViewModel,
    onBack: () -> Unit,
    onOpenUserAgreement: (() -> Unit)? = null,
    onOpenPrivacyPolicy: (() -> Unit)? = null,
) {
    val state by viewModel.state.collectAsStateWithLifecycle()
    val autoDownload by viewModel.autoDownload.collectAsStateWithLifecycle()
    val canGoBack = viewModel.canGoBack(state)
    // Google Play 渠道包：只跳转商店，不提供下载/安装与“自动下载”开关。
    val storeDistribution = viewModel.storeDistribution
    LaunchedEffect(Unit) { viewModel.onOpened() }
    BackHandler(enabled = !canGoBack) {
        // 强制更新状态下不提供返回操作，等待升级流程完成。
    }
    val appName = appString(R.string.app_name)
    V4AcctScaffold(
        title = appString(R.string.v4_acct_about_title, appName),
        onBack = if (canGoBack) onBack else null,
        modifier = Modifier.testTag("version-screen"),
        scrollTag = "version-content",
    ) {
        V4AcctAboutHeader(appName, viewModel.currentVersion, storeDistribution)
        V4AcctUpdateCard(
            phase = v4AcctUpdatePhase(state),
            currentVersion = viewModel.currentVersion,
            onCheck = viewModel::refresh,
            onDownload = viewModel::download,
            onInstall = viewModel::install,
            onRetry = viewModel::retry,
            storeDistribution = storeDistribution,
        )
        if (!storeDistribution) {
            V4Section {
                V4ListRow(
                    label = appString(R.string.update_auto_download),
                    subtitle = appString(R.string.update_auto_download_desc),
                    trailing = V4RowTrailing.Switch(autoDownload, viewModel::setAutoDownload),
                    modifier = Modifier.testTag("version-auto-download"),
                )
            }
        }
        // T040：本地诊断日志导出（天数 + 系统分享）。
        V4DiagnosticLogsSection()
        if (onOpenUserAgreement != null || onOpenPrivacyPolicy != null) {
            V4Section {
                if (onOpenUserAgreement != null) {
                    V4ListRow(appString(R.string.legal_user_agreement_title), trailing = V4RowTrailing.Chevron, modifier = Modifier.testTag("about-user-agreement"), onClick = onOpenUserAgreement)
                }
                if (onOpenPrivacyPolicy != null) {
                    V4ListRow(appString(R.string.g3_privacy_policy_title), trailing = V4RowTrailing.Chevron, divider = onOpenUserAgreement != null, modifier = Modifier.testTag("about-privacy-policy"), onClick = onOpenPrivacyPolicy)
                }
            }
        }
    }
}

@Composable
private fun V4AcctAboutHeader(appName: String, currentVersion: String, storeDistribution: Boolean = false) {
    val colors = V4Theme.colors
    Column(Modifier.fillMaxWidth().padding(top = 8.dp, bottom = 18.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        BrandLogo(size = 84.dp, modifier = Modifier.testTag("version-mark"))
        Text(appName, style = V4Theme.typography.xxl.copy(fontWeight = FontWeight.Bold), color = colors.text, modifier = Modifier.padding(top = 12.dp))
        Text(appString(R.string.current_version, currentVersion), style = V4Theme.typography.sm, color = colors.textSecondary, modifier = Modifier.padding(top = 2.dp))
        if (storeDistribution) {
            Text(
                appString(R.string.update_distribution_google_play),
                style = V4Theme.typography.xs,
                color = colors.textSecondary,
                modifier = Modifier.padding(top = 2.dp).testTag("version-distribution"),
            )
        }
    }
}

@Composable
private fun V4AcctUpdateCard(
    phase: V4AcctUpdatePhase,
    currentVersion: String,
    onCheck: () -> Unit,
    onDownload: () -> Unit,
    onInstall: () -> Unit,
    onRetry: () -> Unit,
    storeDistribution: Boolean = false,
) {
    when (phase) {
        V4AcctUpdatePhase.Checking ->
            V4Section {
                Row(
                    Modifier.fillMaxWidth().heightIn(min = 46.dp).padding(horizontal = 14.dp).testTag("version-state-loading"),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    V4Spinner(size = 20.dp)
                    Text(appString(R.string.checking_updates), style = V4Theme.typography.md, color = V4Theme.colors.text)
                }
            }
        is V4AcctUpdatePhase.CheckFailed ->
            V4Section {
                V4SettingsRow(
                    R.drawable.v4_ic_alert, V4IconTint.Red, appString(R.string.version_check_failed),
                    subtitle = appString(updateFailureMessageRes(phase.reason)),
                    trailing = null,
                    modifier = Modifier.testTag("version-check-error"),
                )
                V4AcctCenterAction(appString(R.string.check_again), onCheck, Modifier.testTag("version-retry"))
            }
        V4AcctUpdatePhase.UpToDate ->
            V4Section {
                V4SettingsRow(
                    R.drawable.v4_ic_check, V4IconTint.Green, appString(R.string.latest_version),
                    subtitle = appString(R.string.current_version, currentVersion),
                    trailing = null,
                    modifier = Modifier.testTag("version-state-latest"),
                )
                V4AcctCenterAction(appString(R.string.check_again), onCheck, Modifier.testTag("version-check-again"))
            }
        is V4AcctUpdatePhase.Available -> V4AcctAvailableCard(phase, onDownload, onInstall, onRetry, storeDistribution)
    }
}

@Composable
private fun V4AcctAvailableCard(
    phase: V4AcctUpdatePhase.Available,
    onDownload: () -> Unit,
    onInstall: () -> Unit,
    onRetry: () -> Unit,
    storeDistribution: Boolean = false,
) {
    val colors = V4Theme.colors
    val info = phase.info
    val stage = phase.stage
    Column(
        Modifier
            .padding(horizontal = V4Theme.dimens.sectionMargin)
            .fillMaxWidth()
            .background(colors.sectionBackground, RoundedCornerShape(12.dp))
            .padding(14.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            V4IconBlock(R.drawable.v4_ic_sparkle, V4IconTint.Blue)
            Column(Modifier.weight(1f)) {
                Text(
                    appString(if (phase.forced) R.string.must_update_to else R.string.new_version_found, info.version),
                    style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                    color = colors.text,
                    modifier = Modifier.testTag("version-state-update"),
                )
                if (phase.forced) {
                    Text(appString(R.string.required_compatibility_update), style = V4Theme.typography.sm, color = colors.danger)
                } else {
                    v4AcctFileSize(info.fileSize)?.let { Text(it, style = V4Theme.typography.sm, color = colors.textSecondary) }
                }
            }
        }
        info.releaseNotes?.takeIf { it.isNotBlank() }?.let { notes ->
            Column(
                Modifier.fillMaxWidth().background(colors.text.copy(alpha = 0.05f), RoundedCornerShape(12.dp)).padding(12.dp),
                verticalArrangement = Arrangement.spacedBy(4.dp),
            ) {
                Text(appString(R.string.update_release_notes), style = V4Theme.typography.sm, color = colors.textSecondary)
                Text(notes, style = V4Theme.typography.sm, color = colors.text, modifier = Modifier.testTag("version-release-notes"))
            }
        }
        val buttonModifier = Modifier.fillMaxWidth()
        when (stage) {
            V4AcctUpdateStage.Idle ->
                if (storeDistribution) {
                    V4Button(appString(R.string.update_action_open_store), onDownload, buttonModifier.testTag("version-open-store"))
                } else {
                    V4Button(appString(R.string.download_update), onDownload, buttonModifier.testTag("version-download"))
                }
            is V4AcctUpdateStage.Downloading ->
                Column(Modifier.fillMaxWidth().testTag("version-download-started"), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Row(Modifier.fillMaxWidth()) {
                        Text(appString(R.string.downloading_update), style = V4Theme.typography.sm, color = colors.text, modifier = Modifier.weight(1f))
                        stage.percent?.let { Text("$it%", style = V4Theme.typography.sm, color = colors.textSecondary) }
                    }
                    V4AcctProgress(stage.percent)
                }
            is V4AcctUpdateStage.Ready -> V4Button(appString(R.string.update_action_install), onInstall, buttonModifier.testTag("version-install"), icon = R.drawable.v4_ic_check)
            V4AcctUpdateStage.Installing -> V4Button(appString(R.string.update_installing), {}, buttonModifier.testTag("version-install"), enabled = false)
            is V4AcctUpdateStage.Failed ->
                Column(Modifier.fillMaxWidth().testTag("version-download-error"), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Text(
                        appString(if (storeDistribution) R.string.update_banner_failed else R.string.download_failed),
                        style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                        color = colors.danger,
                    )
                    Text(appString(updateFailureMessageRes(stage.reason)), style = V4Theme.typography.sm, color = colors.textSecondary)
                    V4Button(
                        appString(if (storeDistribution) R.string.update_action_retry else R.string.retry_download),
                        onRetry,
                        buttonModifier.testTag("version-download"),
                    )
                }
        }
    }
    val footer = when {
        stage is V4AcctUpdateStage.Ready -> appString(if (stage.awaitingPermission) R.string.update_awaiting_permission else R.string.update_downloaded_verified)
        phase.forced -> appString(R.string.forced_update_note)
        else -> appString(R.string.optional_update_description)
    }
    Text(
        footer,
        style = V4Theme.typography.xs,
        color = colors.textSecondary,
        modifier = Modifier
            .fillMaxWidth()
            .padding(start = 32.dp, end = 32.dp, top = 6.dp, bottom = 14.dp)
            .then(if (phase.forced && stage !is V4AcctUpdateStage.Ready) Modifier.testTag("version-forced-note") else Modifier),
    )
}

// endregion

// region 协议正文

/** 用户协议 / 隐私政策正文（原型 `legal`）：大标题 + 正文；加载 / 错误态。参数与 v3 `LegalDocumentScreen` 一致。 */
@Composable
internal fun V4LegalDocumentPage(
    state: SettingsDocumentUiState,
    onBack: () -> Unit,
    windowInsets: WindowInsets = WindowInsets.safeDrawing,
    onRetry: (() -> Unit)? = null,
) {
    val content = state.document?.content.orEmpty()
    val readable = remember(content) { legalDocumentText(content) }
    val title = state.document?.title ?: state.kind?.title.orEmpty()
    Box(Modifier.fillMaxSize().background(V4Theme.colors.groupedBackground)) {
        V4AcctScaffold(
            title = title,
            onBack = onBack,
            modifier = Modifier.windowInsetsPadding(windowInsets).testTag("legal-document-screen"),
            backTag = "legal-document-back",
        ) {
            when {
                state.isLoading -> V4Loading(Modifier.padding(top = 24.dp).testTag("legal-document-loading"))
                state.errorMessage != null ->
                    Column(Modifier.fillMaxWidth()) {
                        V4ErrorState(title = appString(R.string.load_failed), modifier = Modifier.testTag("legal-document-error"), text = state.errorMessage)
                        if (onRetry != null) {
                            V4Button(appString(R.string.retry), onRetry, Modifier.align(Alignment.CenterHorizontally).testTag("legal-document-retry"))
                        }
                    }
                else ->
                    Column(Modifier.fillMaxWidth().padding(horizontal = 20.dp, vertical = 16.dp).testTag("legal-document-body")) {
                        Text(title, style = V4Theme.typography.xxl.copy(fontWeight = FontWeight.Bold), color = V4Theme.colors.text)
                        Text(
                            readable,
                            style = V4Theme.typography.md.copy(lineHeight = V4Theme.typography.md.fontSize * 1.6f),
                            color = V4Theme.colors.text,
                            modifier = Modifier.padding(top = 18.dp).testTag("document-content"),
                        )
                    }
            }
        }
    }
}

// endregion
