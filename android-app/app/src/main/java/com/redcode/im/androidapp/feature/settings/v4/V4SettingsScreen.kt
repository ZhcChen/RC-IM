package com.redcode.im.androidapp.feature.settings.v4

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.ui.i18n.appLanguageName
import com.redcode.im.androidapp.core.model.ChatFolder
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.NotificationPreferences
import com.redcode.im.androidapp.core.model.PrivacyPreferences
import com.redcode.im.androidapp.data.chat.ChatFolderDraft
import com.redcode.im.androidapp.data.entitlements.AccountEntitlements
import com.redcode.im.androidapp.data.preferences.SharedPreferencesAutoDownloadPreferenceStore
import com.redcode.im.androidapp.data.usersettings.PrivacyExceptionRule
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.appString
import androidx.compose.ui.platform.LocalContext
import com.redcode.im.androidapp.feature.network.NetworkDiagnosticsDialog
import com.redcode.im.androidapp.feature.permissions.rememberNotificationPermissionAccess
import com.redcode.im.androidapp.feature.settings.ChatSettingsViewModel
import com.redcode.im.androidapp.feature.settings.SettingsViewModel
import com.redcode.im.androidapp.ui.components.RedCodeSubpageHost
import com.redcode.im.androidapp.ui.components.SubpageRoute
import com.redcode.im.androidapp.ui.components.payloadAs
import com.redcode.im.androidapp.ui.v4.V4ToastHost
import com.redcode.im.androidapp.ui.v4.rememberV4ToastState
import com.redcode.im.androidapp.ui.v4.shell.LocalV4ShellInsets
import kotlinx.coroutines.launch

// v4 设置 Tab（011 T030 Android，原型 `ui-v4/mobile/pages/settings.js`）：只重写视图层，复用 SettingsViewModel、
// ChatSettingsViewModel 等现有能力；服务端设置接 v4 接口（V4UserSettingsController），分组管理接 V4ChatFolderManager。
// 账号与安全、登录设备、登录记录、加密设备、修改密码、注销、反馈、关于由外壳通过 [V4SettingsScreen.accountPage] 提供。

/** 由外壳渲染的账号类子页（v3 页面或其 v4 版本）。 */
enum class V4StAccountPage { Account, LoginDevices, LoginHistory, BlockedUsers, E2eeDevices, Password, Deactivate, Feedback, Version }

/** 设置 Tab 内的页面栈。 */
internal sealed interface V4StRoute {
    val key: String
    val isV4: Boolean get() = true

    data object Root : V4StRoute { override val key = "root" }
    data object Notifications : V4StRoute { override val key = "notifications" }

    /** 011 T050：聊天设置。 */
    data object Chat : V4StRoute { override val key = "chat" }
    data object Privacy : V4StRoute { override val key = "privacy" }
    data object Data : V4StRoute { override val key = "data" }
    data object Folders : V4StRoute { override val key = "folders" }
    data class FolderEdit(val folderId: String?) : V4StRoute { override val key = "folder:${folderId ?: "new"}" }
    data class FolderPick(val exclude: Boolean) : V4StRoute { override val key = "folder-pick:$exclude" }
    data object Language : V4StRoute { override val key = "language" }

    /** 023 FR-009：我的订阅。 */
    data object Subscription : V4StRoute { override val key = "subscription" }

    /** 019 FR-030：自动翻译（账号级）。 */
    data object AutoTranslate : V4StRoute { override val key = "translate" }

    /** 019 FR-034：某条隐私规则的例外名单，及从联系人里选人加入“总是允许 / 从不允许”。 */
    data class PrivacyExceptions(val rule: PrivacyExceptionRule) : V4StRoute { override val key = "privacy-exceptions:${rule.wire}" }
    data class PrivacyExceptionPick(val rule: PrivacyExceptionRule, val allow: Boolean) : V4StRoute {
        override val key = "privacy-exceptions-pick:${rule.wire}:$allow"
    }
    data class Account(val page: V4StAccountPage) : V4StRoute {
        override val key = "account:${page.name}"
    }
}

/** 进入设置 Tab 时的落点（“我的 → 账号与安全”从这里直达）。 */
internal fun v4SettingsInitialRoute(page: V4StAccountPage?): V4StRoute = page?.let { V4StRoute.Account(it) } ?: V4StRoute.Root

/** 分组页面需要的数据（会话列表那一份分组 + 可选会话）。 */
data class V4FolderData(
    val folders: List<ChatFolder>,
    val limit: Int,
    /** null 尚未探测，false 为 v3 服务端（隐藏“聊天分组”入口）。 */
    val supported: Boolean?,
    val chats: List<ChatSummary>,
    val manager: V4ChatFolderManager,
)

@Composable
fun V4SettingsScreen(
    settingsViewModel: SettingsViewModel,
    chatSettingsViewModel: ChatSettingsViewModel?,
    userSettings: V4UserSettingsController,
    folderData: V4FolderData,
    deviceCount: Int?,
    blockedCount: Int?,
    appearanceSummary: String,
    onOpenAppearance: () -> Unit,
    onOpenFavorites: () -> Unit,
    onOpenMyStickers: () -> Unit,
    onLogout: () -> Unit,
    accountPage: @Composable (page: V4StAccountPage, open: (V4StAccountPage) -> Unit, back: () -> Unit) -> Unit,
    modifier: Modifier = Modifier,
    initialAccountPage: V4StAccountPage? = null,
    /** 作为 Tab 常驻时是否为当前 Tab；切走后回到根页，且不抢返回键。 */
    active: Boolean = true,
    /** 主导航栈盖在本页之上时传 false，避免隐藏中的设置子页劫持系统返回键。 */
    backEnabled: Boolean = active,
    rootTopBar: (@Composable () -> Unit)? = null,
    onSubpageChanged: (Boolean) -> Unit = {},
    /** 从栈底返回（不在 Tab 里、从“我的”直达账号页时）。 */
    onExit: () -> Unit = {},
    /** 019：例外名单、联系人、存储分类等额外依赖（外壳从 AppContainer 提供）。 */
    services: V4SettingsServices? = null,
) {
    val shellInsets = LocalV4ShellInsets.current
    val initial = remember(initialAccountPage) { v4SettingsInitialRoute(initialAccountPage) }
    val stack = remember(initial) { mutableStateListOf(initial) }
    val top = stack.lastOrNull() ?: V4StRoute.Root
    val scope = rememberCoroutineScope()
    val toast = rememberV4ToastState()
    val settingsState by userSettings.state.collectAsState()
    var folderDraft by remember { mutableStateOf<ChatFolderDraft?>(null) }
    var networkDiagnostics by remember { mutableStateOf(false) }
    val entitlements by AccountEntitlements.flow.collectAsState()
    val autoTranslateVisible = entitlements.showsAutoTranslateSettings && settingsState.showsServerSettings
    val androidContext = LocalContext.current
    val autoDownloadStore = remember { SharedPreferencesAutoDownloadPreferenceStore.get(androidContext) }
    val contacts by (services?.contacts ?: kotlinx.coroutines.flow.flowOf(emptyList())).collectAsStateWithLifecycle(initialValue = emptyList())

    fun push(route: V4StRoute) {
        stack.add(route)
    }
    fun back() {
        if (stack.size <= 1) onExit() else stack.removeAt(stack.lastIndex)
    }

    LaunchedEffect(active) {
        if (!active && stack.size > 1) {
            stack.clear()
            stack.add(initial)
        }
        if (active) userSettings.load()
    }
    LaunchedEffect(stack.size) { onSubpageChanged(stack.size > 1 || top != V4StRoute.Root) }
    DisposableEffect(Unit) { onDispose { onSubpageChanged(false) } }
    BackHandler(enabled = active && backEnabled && (stack.size > 1 || initial != V4StRoute.Root)) { back() }
    LaunchedEffect(settingsState.notice) {
        settingsState.notice?.let {
            toast.show(it.text())
            userSettings.clearNotice()
        }
    }

    if (networkDiagnostics) NetworkDiagnosticsDialog(onDismiss = { networkDiagnostics = false })

    val route = SubpageRoute(token = "v4-settings:${stack.joinToString("/") { it.key }}", depth = stack.size - 1, payload = top)
    Box(modifier.fillMaxSize().testTag("settings-screen")) {
        RedCodeSubpageHost(
            route = route,
            modifier = Modifier.fillMaxSize(),
            contentModifier = { r -> if (r.payloadAs<V4StRoute>()?.isV4 == false) shellInsets.nestedSubpage else Modifier },
        ) { r ->
            when (val page = r.payloadAs<V4StRoute>() ?: V4StRoute.Root) {
                V4StRoute.Root ->
                    V4SettingsRootPage(
                        foldersSupported = folderData.supported,
                        folderCount = folderData.folders.size,
                        deviceCount = deviceCount,
                        appearanceSummary = appearanceSummary,
                        languageSummary = appLanguageName(settingsViewModel.appLanguageChoice.collectAsStateWithLifecycle(AppLanguage.initialChoice()).value),
                        topBar = rootTopBar,
                        bottomInset = shellInsets.tabContentBottom,
                        onOpen = { entry ->
                            when (entry) {
                                V4SettingsEntry.Favorites -> onOpenFavorites()
                                V4SettingsEntry.Devices -> push(V4StRoute.Account(V4StAccountPage.LoginDevices))
                                V4SettingsEntry.Notifications -> push(V4StRoute.Notifications)
                                V4SettingsEntry.Chat -> push(V4StRoute.Chat)
                                V4SettingsEntry.Privacy -> push(V4StRoute.Privacy)
                                V4SettingsEntry.Data -> push(V4StRoute.Data)
                                V4SettingsEntry.Appearance -> onOpenAppearance()
                                V4SettingsEntry.Folders -> push(V4StRoute.Folders)
                                V4SettingsEntry.Language -> push(V4StRoute.Language)
                                V4SettingsEntry.AutoTranslate -> push(V4StRoute.AutoTranslate)
                                V4SettingsEntry.Stickers -> onOpenMyStickers()
                                V4SettingsEntry.Subscription -> push(V4StRoute.Subscription)
                                V4SettingsEntry.AccountSecurity -> push(V4StRoute.Account(V4StAccountPage.Account))
                                V4SettingsEntry.Feedback -> push(V4StRoute.Account(V4StAccountPage.Feedback))
                                V4SettingsEntry.NetworkDiagnostics -> networkDiagnostics = true
                                V4SettingsEntry.About -> push(V4StRoute.Account(V4StAccountPage.Version))
                            }
                        },
                        onLogout = onLogout,
                        autoTranslateVisible = autoTranslateVisible,
                        autoTranslateSummary =
                            settingsState.settings?.let { appString(if (it.translateReceiveAuto) R.string.v4_019s_on else R.string.v4_019s_off) },
                    )
                V4StRoute.Notifications -> {
                    val settings by settingsViewModel.settings.collectAsStateWithLifecycle()
                    val local by settingsViewModel.notifications.collectAsStateWithLifecycle(NotificationPreferences())
                    val access = rememberNotificationPermissionAccess()
                    var enableAfterPermission by remember { mutableStateOf<Int?>(null) }
                    LaunchedEffect(access.state.completionCount) {
                        val expected = enableAfterPermission
                        if (expected != null && access.state.completionCount >= expected) {
                            if (access.state.notificationsAllowed) settingsViewModel.setNotificationEnabled(true)
                            enableAfterPermission = null
                        }
                    }
                    V4NotificationsPage(
                        state = settingsState,
                        local = local,
                        receiveEnabled = settings.notificationEnabled,
                        systemAllowed = access.state.notificationsAllowed,
                        systemOpensSettings = access.state.opensSettings,
                        onBack = ::back,
                        onPatch = { patch -> scope.launch { userSettings.update(patch) } },
                        onReset = {
                            // 011 T050：本机提醒方式（声音、振动、应用内提醒、角标）一并恢复默认。
                            com.redcode.im.androidapp.feature.notifications.NotificationAlertStore.reset()
                            scope.launch { userSettings.resetNotifications() }
                        },
                        onToggleReceive = {
                            when {
                                settings.notificationEnabled -> {
                                    enableAfterPermission = null
                                    settingsViewModel.setNotificationEnabled(false)
                                }
                                access.state.notificationsAllowed -> settingsViewModel.setNotificationEnabled(true)
                                !access.state.requestInFlight -> {
                                    enableAfterPermission = access.state.completionCount + 1
                                    access.requestOrOpenSettings()
                                }
                            }
                        },
                        onManagePermission = { if (!access.state.requestInFlight) access.requestOrOpenSettings() },
                        onLocalChange = { transform -> settingsViewModel.updateNotifications(transform) },
                    )
                }
                V4StRoute.Chat -> V4ChatSettingsPage(onBack = ::back, onOpenAppearance = onOpenAppearance)
                V4StRoute.Subscription -> {
                    val controller = remember(services) { services?.subscription ?: V4SubscriptionController(remote = null, refreshEntitlements = {}) }
                    V4SubscriptionPage(plans = entitlements.plans, controller = controller, onBack = ::back)
                }
                V4StRoute.Privacy -> {
                    val privacy by settingsViewModel.privacy.collectAsStateWithLifecycle(PrivacyPreferences())
                    V4PrivacyPage(
                        state = settingsState,
                        local = privacy,
                        deviceCount = deviceCount,
                        blockedCount = blockedCount,
                        onBack = ::back,
                        onPatch = { patch -> scope.launch { userSettings.update(patch) } },
                        onTypingChange = { enabled -> settingsViewModel.updatePrivacy { it.copy(typingStatus = enabled) } },
                        onOpen = { push(V4StRoute.Account(it)) },
                        exceptions = services?.privacyExceptions?.takeIf { it.isAvailable && settingsState.showsServerSettings },
                        onOpenExceptions = { rule -> push(V4StRoute.PrivacyExceptions(rule)) },
                    )
                }
                V4StRoute.AutoTranslate ->
                    V4AutoTranslatePage(
                        state = settingsState,
                        entitlements = entitlements,
                        onPatch = { patch -> scope.launch { userSettings.update(patch) } },
                        onBack = ::back,
                    )
                is V4StRoute.PrivacyExceptions -> {
                    val controller = services?.privacyExceptions
                    if (controller != null) {
                        V4PrivacyExceptionsPage(
                            rule = page.rule,
                            controller = controller,
                            contacts = contacts,
                            fetchUser = services.fetchUser,
                            toast = toast,
                            onPick = { allow -> push(V4StRoute.PrivacyExceptionPick(page.rule, allow)) },
                            onBack = ::back,
                        )
                    }
                }
                is V4StRoute.PrivacyExceptionPick -> {
                    val controller = services?.privacyExceptions
                    if (controller != null) {
                        V4PrivacyExceptionPickPage(rule = page.rule, allow = page.allow, controller = controller, contacts = contacts, onBack = ::back)
                    }
                }
                V4StRoute.Data ->
                    V4DataPage(
                        chatSettingsViewModel = chatSettingsViewModel,
                        autoDownloadStore = autoDownloadStore,
                        onNetworkDiagnostics = { networkDiagnostics = true },
                        onBack = ::back,
                        services = services,
                        toast = toast,
                    )
                V4StRoute.Folders ->
                    V4FoldersPage(
                        data = folderData,
                        toast = toast,
                        onBack = ::back,
                        onEdit = { folder ->
                            folderDraft = folder?.let(ChatFolderDraft::from) ?: ChatFolderDraft()
                            push(V4StRoute.FolderEdit(folder?.id))
                        },
                    )
                is V4StRoute.FolderEdit ->
                    V4FolderEditPage(
                        data = folderData,
                        folderId = page.folderId,
                        draft = folderDraft ?: ChatFolderDraft(),
                        onDraftChange = { folderDraft = it },
                        toast = toast,
                        onPickChats = { exclude -> push(V4StRoute.FolderPick(exclude)) },
                        onBack = ::back,
                        onDone = {
                            folderDraft = null
                            back()
                        },
                    )
                is V4StRoute.FolderPick ->
                    V4FolderPickPage(
                        chats = folderData.chats,
                        selected = (folderDraft ?: ChatFolderDraft()).let { if (page.exclude) it.excludeRoomIds else it.includeRoomIds },
                        exclude = page.exclude,
                        onToggle = { roomId ->
                            val draft = folderDraft ?: ChatFolderDraft()
                            folderDraft =
                                if (page.exclude) {
                                    draft.copy(excludeRoomIds = V4ChatFolderRules.toggleRoom(draft.excludeRoomIds, roomId))
                                } else {
                                    draft.copy(includeRoomIds = V4ChatFolderRules.toggleRoom(draft.includeRoomIds, roomId))
                                }
                        },
                        onBack = ::back,
                    )
                V4StRoute.Language -> {
                    val language by settingsViewModel.appLanguageChoice.collectAsStateWithLifecycle(AppLanguage.initialChoice())
                    V4LanguagePage(selected = language, onSelect = settingsViewModel::setAppLanguage, onBack = ::back)
                }
                is V4StRoute.Account -> accountPage(page.page, { push(V4StRoute.Account(it)) }, ::back)
            }
        }
        V4ToastHost(toast)
    }
}
