package com.redcode.im.androidapp.feature.settings.v4

import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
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
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.config.AppEdition
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.ui.i18n.appLanguageName
import com.redcode.im.androidapp.core.model.NotificationPreferences
import com.redcode.im.androidapp.core.model.PrivacyPreferences
import com.redcode.im.androidapp.data.usersettings.UserSettingsPatch
import com.redcode.im.androidapp.feature.settings.ChatSettingsViewModel
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4RowTone
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4SettingsRow
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle

// 设置首页、通知与声音、隐私与安全、数据与存储、语言（原型 settingsRoot / notifications / privacy / dataPage / language）。

@Composable
internal fun V4SettingsRootPage(
    foldersSupported: Boolean?,
    folderCount: Int,
    deviceCount: Int?,
    appearanceSummary: String,
    languageSummary: String,
    topBar: (@Composable () -> Unit)?,
    bottomInset: androidx.compose.ui.unit.Dp,
    onOpen: (V4SettingsEntry) -> Unit,
    onLogout: () -> Unit,
    /** 019 FR-030：自动翻译入口（权益允许且服务端设置可用时显示）及其摘要（开启 / 关闭）。 */
    autoTranslateVisible: Boolean = false,
    autoTranslateSummary: String? = null,
) {
    var confirmLogout by remember { mutableStateOf(false) }
    V4StScaffold(
        title = appString(R.string.settings),
        onBack = null,
        topBar = topBar ?: { V4TopBar(title = appString(R.string.settings), style = V4TopBarStyle.Grouped) },
        bottomInset = bottomInset,
        modifier = Modifier.testTag("settings-list"),
    ) {
        V4SettingsEntry.visibleSections(AppEdition.current, foldersSupported, autoTranslateVisible).forEach { section ->
            V4Section {
                section.forEachIndexed { index, entry ->
                    val value =
                        when (entry) {
                            V4SettingsEntry.Devices -> deviceCount?.toString()
                            V4SettingsEntry.Appearance -> appearanceSummary
                            V4SettingsEntry.Folders -> folderCount.toString()
                            V4SettingsEntry.Language -> languageSummary
                            V4SettingsEntry.AutoTranslate -> autoTranslateSummary
                            else -> null
                        }
                    V4SettingsRow(
                        icon = entry.iconRes,
                        tint = entry.tint,
                        label = appString(entry.titleRes),
                        trailing = if (value.isNullOrEmpty()) V4RowTrailing.Chevron else V4RowTrailing.Value(value, chevron = true),
                        divider = index > 0,
                        modifier = Modifier.testTag(entry.testTag),
                        onClick = { onOpen(entry) },
                    )
                }
            }
        }
        V4Section {
            V4ListRow(
                label = appString(R.string.log_out),
                tone = V4RowTone.Danger,
                modifier = Modifier.testTag("logout"),
                onClick = { confirmLogout = true },
            )
        }
    }
    if (confirmLogout) {
        V4StConfirm(
            title = appString(R.string.logout_title),
            text = appString(R.string.logout_description),
            confirmLabel = appString(R.string.log_out),
            onConfirm = onLogout,
            onDismissed = { confirmLogout = false },
            confirmTestTag = "logout-confirmation",
        )
    }
}

@Composable
internal fun V4NotificationsPage(
    state: V4UserSettingsState,
    local: NotificationPreferences,
    receiveEnabled: Boolean,
    systemAllowed: Boolean,
    systemOpensSettings: Boolean,
    onBack: () -> Unit,
    onPatch: (UserSettingsPatch) -> Unit,
    onReset: () -> Unit,
    onToggleReceive: () -> Unit,
    onManagePermission: () -> Unit,
    onLocalChange: ((NotificationPreferences) -> NotificationPreferences) -> Unit,
) {
    var confirmReset by remember { mutableStateOf(false) }
    val settings = state.settings
    V4StScaffold(title = appString(R.string.v4_settings_notifications), onBack = onBack, modifier = Modifier.testTag("settings-notifications-screen")) {
        if (!systemAllowed) {
            V4Section {
                V4ListRow(
                    label = appString(R.string.v4_notifications_system_off),
                    subtitle = appString(R.string.system_notification_permission_disabled),
                    trailing = V4RowTrailing.Value(appString(if (systemOpensSettings) R.string.notification_go_to_settings else R.string.enable_system_notifications), chevron = true),
                    modifier = Modifier.testTag("notification-system-permission"),
                    onClick = onManagePermission,
                )
            }
        }
        if (state.showsServerSettings && settings != null) {
            V4Section(title = appString(R.string.v4_notifications_private)) {
                V4ListRow(
                    label = appString(R.string.v4_notifications_private_toggle),
                    trailing = V4RowTrailing.Switch(settings.notifyPrivate) { onPatch(UserSettingsPatch(notifyPrivate = it)) },
                    modifier = Modifier.testTag("toggle-notify-private"),
                )
                V4ListRow(
                    label = appString(R.string.v4_notifications_preview),
                    subtitle = appString(R.string.v4_notifications_preview_hint),
                    trailing = V4RowTrailing.Switch(settings.notifyShowPreview) { onPatch(UserSettingsPatch(notifyShowPreview = it)) },
                    divider = true,
                    modifier = Modifier.testTag("toggle-notify-preview"),
                )
            }
            V4Section(title = appString(R.string.v4_notifications_group)) {
                V4ListRow(
                    label = appString(R.string.v4_notifications_group_toggle),
                    trailing = V4RowTrailing.Switch(settings.notifyGroup) { onPatch(UserSettingsPatch(notifyGroup = it)) },
                    modifier = Modifier.testTag("toggle-notify-group"),
                )
                V4ListRow(
                    label = appString(R.string.mention_notifications),
                    subtitle = appString(R.string.mention_notifications_description),
                    trailing = V4RowTrailing.Switch(local.mentions) { enabled -> onLocalChange { it.copy(mentions = enabled) } },
                    divider = true,
                    modifier = Modifier.testTag("toggle-notification-mentions"),
                )
            }
        }
        V4Section(title = appString(R.string.v4_notifications_device), footer = appString(R.string.v4_notifications_device_footer)) {
            V4ListRow(
                label = appString(R.string.receive_notifications),
                trailing = V4RowTrailing.Switch(receiveEnabled) { onToggleReceive() },
                modifier = Modifier.testTag("toggle-notification"),
            )
            if (!state.showsServerSettings) {
                V4ListRow(
                    label = appString(R.string.mention_notifications),
                    subtitle = appString(R.string.mention_notifications_description),
                    trailing = V4RowTrailing.Switch(local.mentions) { enabled -> onLocalChange { it.copy(mentions = enabled) } },
                    divider = true,
                    modifier = Modifier.testTag("toggle-notification-mentions"),
                )
            }
            V4ListRow(
                label = appString(R.string.message_summaries),
                subtitle = appString(R.string.message_summaries_description),
                trailing = V4RowTrailing.Switch(local.summaries) { enabled -> onLocalChange { it.copy(summaries = enabled) } },
                divider = true,
                modifier = Modifier.testTag("toggle-notification-summaries"),
            )
            V4ListRow(
                label = appString(R.string.file_notifications),
                subtitle = appString(R.string.file_notifications_description),
                trailing = V4RowTrailing.Switch(local.fileAlerts) { enabled -> onLocalChange { it.copy(fileAlerts = enabled) } },
                divider = true,
                modifier = Modifier.testTag("toggle-notification-file-alerts"),
            )
            if (systemAllowed) {
                V4ListRow(
                    label = appString(R.string.system_notification_permission),
                    trailing = V4RowTrailing.Value(appString(R.string.manage), chevron = true),
                    divider = true,
                    modifier = Modifier.testTag("notification-system-permission"),
                    onClick = onManagePermission,
                )
            }
        }
        V4NotificationAlertSections()
        if (state.showsServerSettings) {
            V4Section(footer = appString(R.string.v4_notifications_reset_footer)) {
                V4ListRow(
                    label = appString(R.string.v4_notifications_reset),
                    tone = V4RowTone.Danger,
                    enabled = !state.isResetting,
                    modifier = Modifier.testTag("notifications-reset"),
                    onClick = { confirmReset = true },
                )
            }
        }
    }
    if (confirmReset) {
        V4StConfirm(
            title = appString(R.string.v4_notifications_reset_title),
            text = appString(R.string.v4_notifications_reset_footer),
            confirmLabel = appString(R.string.v4_notifications_reset_confirm),
            onConfirm = onReset,
            onDismissed = { confirmReset = false },
            confirmTestTag = "notifications-reset-confirm",
        )
    }
}

@Composable
internal fun V4PrivacyPage(
    state: V4UserSettingsState,
    local: PrivacyPreferences,
    deviceCount: Int?,
    blockedCount: Int?,
    onBack: () -> Unit,
    onPatch: (UserSettingsPatch) -> Unit,
    onTypingChange: (Boolean) -> Unit,
    onOpen: (V4StAccountPage) -> Unit,
    /** 019 FR-034：例外名单（null 时不显示例外入口）。 */
    exceptions: V4PrivacyExceptionsController? = null,
    onOpenExceptions: (com.redcode.im.androidapp.data.usersettings.PrivacyExceptionRule) -> Unit = {},
) {
    var picker by remember { mutableStateOf<V4PrivacyPicker?>(null) }
    // 服务端不推例外名单事件：每次进入隐私页重新读取。
    if (exceptions != null) LaunchedEffect(exceptions) { exceptions.load() }
    val settings = state.settings
    V4StScaffold(title = appString(R.string.v4_settings_privacy), onBack = onBack, modifier = Modifier.testTag("settings-privacy-screen")) {
        if (state.showsServerSettings && settings != null) {
            V4Section(title = appString(R.string.privacy), footer = appString(R.string.v4_privacy_last_seen_footer)) {
                V4PrivacyPicker.entries.forEachIndexed { index, item ->
                    V4ListRow(
                        label = appString(item.rowRes),
                        trailing = V4RowTrailing.Value(appString(item.optionLabels[item.selectedIndex(settings)]), chevron = true),
                        divider = index > 0,
                        modifier = Modifier.testTag("privacy-${item.name.lowercase()}"),
                        onClick = { picker = item },
                    )
                }
                V4ListRow(
                    label = appString(R.string.v4_privacy_find_by_phone),
                    trailing = V4RowTrailing.Switch(settings.discoverableByPhone) { onPatch(UserSettingsPatch(discoverableByPhone = it)) },
                    divider = true,
                    modifier = Modifier.testTag("toggle-find-by-phone"),
                )
            }
            if (exceptions != null) V4PrivacyExceptionsSection(exceptions, onOpenExceptions)
        }
        V4Section(title = appString(R.string.v4_privacy_messages), footer = if (state.showsServerSettings) appString(R.string.v4_privacy_read_receipts_hint) else null) {
            if (state.showsServerSettings && settings != null) {
                V4ListRow(
                    label = appString(R.string.read_receipts),
                    trailing = V4RowTrailing.Switch(settings.readReceiptsEnabled) { onPatch(UserSettingsPatch(readReceiptsEnabled = it)) },
                    modifier = Modifier.testTag("toggle-read-receipt"),
                )
            }
            V4ListRow(
                label = appString(R.string.typing_status),
                subtitle = appString(R.string.typing_status_description),
                trailing = V4RowTrailing.Switch(local.typingStatus, onTypingChange),
                divider = state.showsServerSettings,
                modifier = Modifier.testTag("toggle-typing-status"),
            )
        }
        V4Section(title = appString(R.string.v4_privacy_security), footer = appString(R.string.v4_privacy_blocked_footer)) {
            V4SettingsRow(
                icon = R.drawable.v4_ic_close,
                tint = V4IconTint.Red,
                label = appString(R.string.blocked_users),
                trailing = blockedCount?.let { V4RowTrailing.Value(it.toString(), chevron = true) } ?: V4RowTrailing.Chevron,
                modifier = Modifier.testTag("privacy-blocked"),
                onClick = { onOpen(V4StAccountPage.BlockedUsers) },
            )
            V4SettingsRow(
                icon = R.drawable.v4_ic_devices,
                tint = V4IconTint.Orange,
                label = appString(R.string.login_devices),
                trailing = deviceCount?.let { V4RowTrailing.Value(it.toString(), chevron = true) } ?: V4RowTrailing.Chevron,
                divider = true,
                modifier = Modifier.testTag("privacy-devices"),
                onClick = { onOpen(V4StAccountPage.LoginDevices) },
            )
            V4SettingsRow(
                icon = R.drawable.v4_ic_key,
                tint = V4IconTint.Blue,
                label = appString(R.string.change_password),
                divider = true,
                modifier = Modifier.testTag("privacy-password"),
                onClick = { onOpen(V4StAccountPage.Password) },
            )
            V4SettingsRow(
                icon = R.drawable.v4_ic_shield,
                tint = V4IconTint.Yellow,
                label = appString(R.string.account_security),
                divider = true,
                modifier = Modifier.testTag("privacy-account"),
                onClick = { onOpen(V4StAccountPage.Account) },
            )
        }
    }
    picker?.let { item ->
        V4StChoiceSheet(
            title = appString(item.titleRes),
            options = item.optionLabels.map { appString(it) },
            selectedIndex = settings?.let(item::selectedIndex) ?: -1,
            onSelect = { index -> onPatch(item.patch(index)) },
            onDismissed = { picker = null },
            testTagPrefix = "privacy-option",
        )
    }
}

@Composable
internal fun V4DataPage(
    chatSettingsViewModel: ChatSettingsViewModel?,
    autoDownloadStore: com.redcode.im.androidapp.data.preferences.AutoDownloadPreferenceStore,
    onNetworkDiagnostics: () -> Unit,
    onBack: () -> Unit,
    /** 019 FR-031：附件缓存分类统计与清理（null 时只显示总量）。 */
    services: V4SettingsServices? = null,
    toast: com.redcode.im.androidapp.ui.v4.V4ToastState? = null,
) {
    V4StScaffold(title = appString(R.string.v4_settings_data), onBack = onBack, modifier = Modifier.testTag("settings-data-screen")) {
        if (chatSettingsViewModel != null) {
            val cache by chatSettingsViewModel.uiState.collectAsStateWithLifecycle()
            LaunchedEffect(chatSettingsViewModel) { chatSettingsViewModel.load() }
            V4Section(title = appString(R.string.v4_data_usage), footer = appString(R.string.v4_data_cache_footer)) {
                Row(Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 14.dp), verticalAlignment = Alignment.CenterVertically) {
                    androidx.compose.foundation.layout.Column(Modifier.weight(1f)) {
                        Text(v4FormatBytes(cache.cacheSizeBytes), style = V4Theme.typography.xxl, color = V4Theme.colors.text, modifier = Modifier.testTag("data-cache-size"))
                        Text(appString(R.string.v4_data_cache_label), style = V4Theme.typography.sm, color = V4Theme.colors.textSecondary)
                    }
                    if (cache.isClearingCache) V4Spinner()
                }
                V4ListRow(
                    label = appString(if (cache.isClearingCache) R.string.clearing else R.string.clear_cache),
                    tone = V4RowTone.Accent,
                    enabled = !cache.isClearingCache && cache.cacheSizeBytes > 0,
                    divider = true,
                    modifier = Modifier.testTag("data-clear-cache"),
                    onClick = chatSettingsViewModel::clearCache,
                )
                val message = cache.cacheError ?: cache.cacheMessage
                if (message != null) {
                    Text(message, style = V4Theme.typography.sm, color = if (cache.cacheError != null) V4Theme.colors.danger else V4Theme.colors.textSecondary, modifier = Modifier.padding(horizontal = 14.dp, vertical = 8.dp))
                }
            }
            // 分类统计跟随“清除缓存”与分类清理刷新。
            val breakdown = services?.storageBreakdown
            if (breakdown != null) {
                V4StorageCategoriesSection(
                    breakdown = breakdown,
                    clear = { category ->
                        services.clearStorage(category)
                        chatSettingsViewModel.load()
                    },
                    refreshKey = cache.cacheSizeBytes,
                    toast = toast,
                )
            }
        }
        // 019 FR-031：自动下载按 网络 × 会话类型 × 媒体类型 + 大小上限（设备级）。
        V4AutoDownloadSections(autoDownloadStore)
        V4Section(title = appString(R.string.v4_data_history)) {
            V4ListRow(
                label = appString(R.string.message_retention),
                // 值文案较长（“未配置，由管理员设置”），放副标题，避免挤压标题。
                subtitle = appString(R.string.message_retention_unconfigured),
            )
        }
        V4Section(title = appString(R.string.v4_data_network)) {
            V4SettingsRow(
                icon = R.drawable.v4_ic_wifi,
                tint = V4IconTint.Teal,
                label = appString(R.string.network_diagnostics),
                subtitle = appString(R.string.network_diagnostics_description),
                modifier = Modifier.testTag("settings-network-diagnostics"),
                onClick = onNetworkDiagnostics,
            )
        }
    }
}

@Composable
internal fun V4LanguagePage(
    selected: AppLanguage,
    onSelect: (AppLanguage) -> Unit,
    onBack: () -> Unit,
) {
    V4StScaffold(title = appString(R.string.language), onBack = onBack, modifier = Modifier.testTag("language-settings-screen")) {
        V4Section(title = appString(R.string.v4_language_interface), footer = appString(R.string.v4_language_footer)) {
            // 第一项“跟随系统”随界面语言翻译，其余 9 种按原语显示。
            AppLanguage.options().forEachIndexed { index, language ->
                V4ListRow(
                    label = appLanguageName(language),
                    trailing = V4RowTrailing.Check(language == selected),
                    divider = index > 0,
                    modifier = Modifier.testTag("settings-language-${language.languageTag}"),
                    onClick = { onSelect(language) },
                )
            }
        }
    }
}

/** 缓存大小（与 v3 数据页同格式：一位小数 + B / KB / MB / GB）。 */
internal fun v4FormatBytes(bytes: Long): String {
    if (bytes <= 0) return "0 B"
    val units = listOf("B", "KB", "MB", "GB")
    var value = bytes.toDouble()
    var unit = 0
    while (value >= 1024 && unit < units.lastIndex) {
        value /= 1024
        unit += 1
    }
    return String.format(java.util.Locale.US, "%.1f %s", value, units[unit])
}
