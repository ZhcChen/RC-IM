package com.redcode.im.androidapp

import androidx.activity.compose.BackHandler
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.snap
import androidx.compose.animation.core.tween
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.consumeWindowInsets
import androidx.compose.foundation.layout.displayCutout
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.systemBars
import androidx.compose.foundation.layout.union
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import kotlinx.coroutines.flow.filter
import kotlinx.coroutines.flow.map
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.ime
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBars
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Surface
import androidx.compose.runtime.Composable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.layout.positionInRoot
import kotlin.math.roundToInt
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.key
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Alignment
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.hideFromAccessibility
import androidx.compose.ui.semantics.onClick
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.testTagsAsResourceId
import androidx.compose.ui.zIndex
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material.icons.filled.Search
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import com.redcode.im.androidapp.core.lifecycle.rememberOwnedOptionalViewModel
import com.redcode.im.androidapp.core.lifecycle.rememberOwnedViewModel
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.FriendRequest
import com.redcode.im.androidapp.core.model.FriendRequestStatus
import com.redcode.im.androidapp.core.model.NotificationPreferences
import com.redcode.im.androidapp.core.model.SettingsDocumentKind
import com.redcode.im.androidapp.di.AppContainer
import com.redcode.im.androidapp.feature.auth.AuthRestoringScreen
import com.redcode.im.androidapp.feature.auth.AuthScreen
import com.redcode.im.androidapp.feature.auth.AuthViewModel
import com.redcode.im.androidapp.feature.settings.v4.text
import com.redcode.im.androidapp.feature.auth.LegalDocumentScreen
import com.redcode.im.androidapp.feature.chat.AndroidAudioPlaybackController
import com.redcode.im.androidapp.feature.chat.ChatConversationDetailScreen
import com.redcode.im.androidapp.feature.chat.ChatDetailAction
import com.redcode.im.androidapp.feature.chat.ChatDetailScreen
import com.redcode.im.androidapp.feature.chat.ChatDetailRouteEntryStore
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.feature.chat.SherpaOnnxVoiceTranscriber
import com.redcode.im.androidapp.feature.chat.ChatListScreen
import com.redcode.im.androidapp.feature.chat.ChatListViewModel
import com.redcode.im.androidapp.feature.chat.FavoritesScreen
import com.redcode.im.androidapp.feature.chat.FavoritesViewModel
import com.redcode.im.androidapp.feature.chat.GlobalSearchScreen
import com.redcode.im.androidapp.feature.chat.GlobalSearchViewModel
import com.redcode.im.androidapp.feature.stickers.MyStickersScreen
import com.redcode.im.androidapp.feature.stickers.MyStickersViewModel
import com.redcode.im.androidapp.feature.stickers.StickerImageLoader
import com.redcode.im.androidapp.feature.stickers.StickerPackDetailScreen
import com.redcode.im.androidapp.feature.stickers.StickerPackDetailViewModel
import com.redcode.im.androidapp.feature.stickers.StickerStoreScreen
import com.redcode.im.androidapp.feature.stickers.StickerStoreViewModel
import com.redcode.im.androidapp.feature.stickers.StickerUrlResolver
import com.redcode.im.androidapp.feature.contacts.ContactsViewModel
import com.redcode.im.androidapp.feature.contacts.ContactProfileScreen
import com.redcode.im.androidapp.feature.contacts.v4.V4ContactsScreen
import com.redcode.im.androidapp.feature.contacts.v4.V4UserProfileFlow
import com.redcode.im.androidapp.feature.auth.effectiveOrNull
import com.redcode.im.androidapp.feature.contacts.ContactReportScreen
import com.redcode.im.androidapp.feature.contacts.ReportViewModel
import com.redcode.im.androidapp.feature.discover.QrLoginConfirmScreen
import com.redcode.im.androidapp.feature.discover.QrLoginConfirmViewModel
import com.redcode.im.androidapp.feature.discover.ScanScreen
import com.redcode.im.androidapp.feature.discover.ScanViewModel
import com.redcode.im.androidapp.feature.discover.ScannedUser
import com.redcode.im.androidapp.feature.discover.UserQrCodeScreen
import com.redcode.im.androidapp.feature.permissions.PermissionRecoveryPrompt
import com.redcode.im.androidapp.feature.permissions.NotificationPermissionPrompt
import com.redcode.im.androidapp.feature.settings.v4.V4MinePage
import com.redcode.im.androidapp.feature.settings.v4.V4SettingsScreen
import com.redcode.im.androidapp.feature.settings.v4.V4StAccountPage
import com.redcode.im.androidapp.feature.notifications.AppForegroundEvent
import com.redcode.im.androidapp.feature.notifications.AppForegroundTracker
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.feature.notifications.NotificationMessageParser
import com.redcode.im.androidapp.feature.notifications.GroupInvitationAlert
import com.redcode.im.androidapp.feature.notifications.GroupInvitationAlertGate
import com.redcode.im.androidapp.feature.notifications.GroupInvitationPush
import com.redcode.im.androidapp.feature.notifications.NotificationDestination
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import com.redcode.im.androidapp.feature.rooms.GroupLandingPage
import com.redcode.im.androidapp.feature.settings.ProfileScreen
import com.redcode.im.androidapp.feature.settings.ProfileViewModel
import com.redcode.im.androidapp.feature.settings.PasswordViewModel
import com.redcode.im.androidapp.feature.settings.FeedbackViewModel
import com.redcode.im.androidapp.feature.settings.DeactivateViewModel
import com.redcode.im.androidapp.feature.settings.ChatSettingsViewModel
import com.redcode.im.androidapp.feature.settings.BlockedUsersViewModel
import com.redcode.im.androidapp.feature.settings.LoginDevicesViewModel
import com.redcode.im.androidapp.feature.settings.LoginHistoryViewModel
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.update.UpdateHost
import com.redcode.im.androidapp.feature.settings.VersionViewModel
import com.redcode.im.androidapp.feature.settings.SettingsViewModel
import com.redcode.im.androidapp.ui.components.CachedAvatarBadge
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.components.RedCodeSubpageStack
import com.redcode.im.androidapp.ui.components.SubpageTransition
import com.redcode.im.androidapp.ui.components.SubpageRoute
import com.redcode.im.androidapp.ui.components.payloadAs
import com.redcode.im.androidapp.ui.i18n.AppLocalization
import com.redcode.im.androidapp.core.model.hasUnreadMark
import com.redcode.im.androidapp.feature.chat.v4.V4ArchivedChatsScreen
import com.redcode.im.androidapp.feature.chat.v4.V4NewChatScreen
import com.redcode.im.androidapp.ui.v4.InMemoryV4AppearanceStore
import com.redcode.im.androidapp.ui.v4.V4Alert
import com.redcode.im.androidapp.ui.v4.V4Appearance
import com.redcode.im.androidapp.ui.v4.V4AppearanceStore
import com.redcode.im.androidapp.ui.v4.V4Avatar
import com.redcode.im.androidapp.ui.v4.V4OverlayHost
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.rememberV4GlassState
import com.redcode.im.androidapp.ui.v4.shell.LocalV4ShellInsets
import com.redcode.im.androidapp.ui.v4.shell.V4AppearanceScreen
import com.redcode.im.androidapp.ui.v4.shell.V4PlusMenu
import com.redcode.im.androidapp.ui.v4.shell.V4PlusMenuAction
import com.redcode.im.androidapp.ui.v4.shell.V4ShellBottomBar
import com.redcode.im.androidapp.ui.v4.shell.V4ShellInsets
import com.redcode.im.androidapp.ui.v4.shell.V4ShellSurface
import com.redcode.im.androidapp.ui.v4.shell.V4ShellSystemBarsEffect
import com.redcode.im.androidapp.ui.v4.shell.V4ShellTab
import com.redcode.im.androidapp.ui.v4.shell.V4ShellTabContentSpacer
import com.redcode.im.androidapp.ui.v4.shell.V4ShellTabTopBar
import com.redcode.im.androidapp.ui.v4.shell.V4ChatSwipeInfo
import com.redcode.im.androidapp.ui.v4.shell.V4FollowPositionState
import com.redcode.im.androidapp.ui.v4.shell.V4TabSwipeAction
import com.redcode.im.androidapp.ui.v4.shell.rememberV4FollowPosition
import com.redcode.im.androidapp.ui.v4.shell.v4FollowPosition
import com.redcode.im.androidapp.ui.v4.shell.v4FollowSwipe
import com.redcode.im.androidapp.ui.v4.shell.v4SettleTarget
import com.redcode.im.androidapp.ui.v4.shell.v4TabFollowOwner
import com.redcode.im.androidapp.ui.v4.shell.v4VisiblePages
import com.redcode.im.androidapp.ui.v4.shell.v4TabSwipeDecision
import com.redcode.im.androidapp.ui.v4.shell.v4ShellAppearance
import com.redcode.im.androidapp.ui.v4.shell.v4ShellBadgeLabel
import com.redcode.im.androidapp.ui.v4.shell.v4ShellBottomBarItems
import com.redcode.im.androidapp.ui.v4.shell.v4ShellSystemBarIcons
import com.redcode.im.androidapp.ui.v4.shell.v4ShellTopBarColor
import com.redcode.im.androidapp.ui.v4.v4GlassSource
import com.redcode.im.androidapp.ui.i18n.appString
import java.time.Instant
import com.redcode.im.androidapp.data.chat.excludedFromTotalUnread
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * 底栏 Tab：v4 导航外壳的四项（聊天 / 联系人 / 设置 / 我的），定义见 [V4ShellTab]。
 * v3 的“发现”Tab 已取消，入口迁移见 [com.redcode.im.androidapp.ui.v4.shell.V3Entry]。
 */
typealias MainTab = V4ShellTab

internal fun mainTabBadgeCounts(
    chats: List<ChatSummary>,
    incomingRequests: List<FriendRequest>,
    pendingGroupInvitations: Int = 0,
    now: Instant = Instant.now(),
): Map<MainTab, Int> {
    // 015 FR-025：静音会话不计入底栏总未读（会话行自己的灰色未读数照常显示）。
    val unreadMessages =
        chats
            .filterNot { it.excludedFromTotalUnread(now) }
            .sumOf { it.unreadCount.coerceAtLeast(0).toLong() }
            .coerceAtMost(Int.MAX_VALUE.toLong())
            .toInt()
    val pendingFriendRequests =
        incomingRequests.count { it.isIncoming && it.status == FriendRequestStatus.Pending }

    return buildMap {
        unreadMessages.takeIf { it > 0 }?.let { put(MainTab.Chats, it) }
        // 联系人 Tab 总角标 = 好友申请 + 待处理群邀请。
        (pendingFriendRequests + pendingGroupInvitations.coerceAtLeast(0)).takeIf { it > 0 }?.let { put(MainTab.Contacts, it) }
    }
}

internal fun bottomTabBadgeLabel(count: Int): String? = v4ShellBadgeLabel(count)

/** 扫一扫的入口来源：聊天页“+”菜单、联系人页顶栏（原“发现”Tab 已取消）。 */
private enum class ScanOrigin {
    PlusMenu,
    Contacts,
}

/** 外观设置页在主栈里的路由标识。 */
private const val APPEARANCE_ROUTE = "v4-appearance"
private const val NEW_CHAT_ROUTE = "v4-new-chat"
private const val CHAT_ARCHIVE_ROUTE = "v4-chat-archive"

/** 从聊天 / 群里打开的用户资料（011 T028 起为 v4 资料页，分组底色顶栏）。 */
private const val CONTACT_PROFILE_ROUTE_PREFIX = "contact-profile:"

/**
 * 子页顶栏底色（状态栏 / 导航栏区域与之一致）：聊天页、新建聊天、已归档是白底顶栏，扫一扫是黑底，
 * 群组 / 联系人子页按各自上报的样式，其余 v4 子页（设置、资料、贴纸、收藏、搜索、举报、二维码等）是分组底色。
 */
internal fun v4ShellPageTopColor(
    token: String,
    colors: com.redcode.im.androidapp.ui.v4.V4Colors,
    groupsStyle: com.redcode.im.androidapp.ui.v4.V4TopBarStyle?,
    contactsStyle: com.redcode.im.androidapp.ui.v4.V4TopBarStyle?,
): androidx.compose.ui.graphics.Color =
    when {
        token.startsWith("scan:") -> androidx.compose.ui.graphics.Color.Black
        token.startsWith("chat:") || token == NEW_CHAT_ROUTE || token == CHAT_ARCHIVE_ROUTE -> colors.bg
        token.startsWith("groups:") -> if (groupsStyle == com.redcode.im.androidapp.ui.v4.V4TopBarStyle.Plain) colors.bg else colors.groupedBackground
        token.startsWith("tab:") -> if (contactsStyle == com.redcode.im.androidapp.ui.v4.V4TopBarStyle.Plain) colors.bg else colors.groupedBackground
        else -> colors.groupedBackground
    }

@Composable
fun RedCodeApp(
    container: AppContainer,
    notificationChat: ChatSummary? = null,
    onNotificationChatConsumed: () -> Unit = {},
    notificationDestination: NotificationDestination? = null,
    onNotificationDestinationConsumed: () -> Unit = {},
    /** 系统级唤起（`https://www.imchatly.com/g/<code>`）带来的群邀请码；登录后进入应用内加群页。 */
    pendingGroupInviteCode: String? = null,
    onPendingGroupInviteConsumed: () -> Unit = {},
    /** 011 T050：系统“分享到 Chatly”带来的内容；登录后先选会话并确认，再由 [onShareTargetChosen] 打开该会话发送。 */
    pendingShare: com.redcode.im.androidapp.feature.share.SharePayload? = null,
    onShareCancelled: () -> Unit = {},
    onShareTargetChosen: (ChatSummary) -> Unit = {},
) {
    val authViewModel =
        rememberOwnedViewModel {
            AuthViewModel(
                authRepository = container.authRepository,
                userPreferenceStore = container.userPreferenceStore,
                beforeLogout = {
                    val session = container.authRepository.session.value
                    container.pushRegistrar?.unregisterForLogout(
                        session?.let { com.redcode.im.androidapp.data.push.PushSession(it.user.id, it.tokens.accessToken) },
                    )
                },
                logoutCleanup = {
                    container.notificationDispatcher.clearAll()
                    container.clearLocalSessionState()
                },
                devPrefillAccountName =
                    if (BuildConfig.DEBUG && BuildConfig.REDCODE_DEV_PREFILL) {
                        BuildConfig.REDCODE_DEV_ACCOUNT_NAME
                    } else {
                        ""
                    },
                devPrefillPassword =
                    if (BuildConfig.DEBUG && BuildConfig.REDCODE_DEV_PREFILL) {
                        BuildConfig.REDCODE_DEV_PASSWORD
                    } else {
                        ""
                    },
                settingsRepository = container.settingsRepository,
            )
        }
    val settingsViewModel =
        rememberOwnedViewModel {
            SettingsViewModel(
                settingsRepository = container.settingsRepository,
                userPreferenceStore = container.userPreferenceStore,
            )
        }
    val authState by authViewModel.uiState.collectAsStateWithLifecycle()
    val documentState by settingsViewModel.document.collectAsStateWithLifecycle()
    // 传给 AppLocalization 的是用户选择（可能是“跟随系统”），由它解析成具体语言；读到偏好前按“从未选过”处理。
    val appLanguage by settingsViewModel.appLanguageChoice.collectAsStateWithLifecycle(initialValue = AppLanguage.initialChoice())
    val lifecycleOwner = LocalLifecycleOwner.current
    val appScope = rememberCoroutineScope()
    // v4 外观偏好（主题模式 / 主色 / 字号）：与语言、通知等偏好同一个 DataStore；读出前为 null。
    val appearanceStore =
        remember(container) {
            container.userPreferenceStore as? V4AppearanceStore ?: InMemoryV4AppearanceStore()
        }
    val persistedAppearance by remember(appearanceStore) { appearanceStore.v4Appearance.map<V4Appearance, V4Appearance?> { it } }
        .collectAsStateWithLifecycle(initialValue = null)
    val shellAppearance = v4ShellAppearance(persistedAppearance, isSystemInDarkTheme())

    LaunchedEffect(Unit) {
        container.notificationDispatcher.ensureChannels()
    }

    // FCM 令牌登记：已登录且“新消息通知”开启时登记；关闭通知时注销；未带 Firebase 配置时 sync 直接跳过。
    val pushSettings by settingsViewModel.settings.collectAsStateWithLifecycle()
    LaunchedEffect(authState.session?.user?.id, authState.session?.tokens?.accessToken, pushSettings.notificationEnabled) {
        val session = authState.session ?: return@LaunchedEffect
        container.pushRegistrar?.sync(
            com.redcode.im.androidapp.data.push.PushSession(session.user.id, session.tokens.accessToken),
            pushSettings.notificationEnabled,
        )
    }

    LaunchedEffect(authState.session?.user?.id, authState.session?.tokens?.accessToken) {
        authState.session?.let { session ->
            runCatching { container.prepareE2eeSession(session.user.id, session.tokens.accessToken) }
        }
    }
    // 客户端可见全局设置（/settings/general，公开接口）：冷启动与登录成功（账号切换）后立即刷新；并发调用由仓库合并。
    LaunchedEffect(container, authState.session?.user?.id) {
        container.settingsRepository.refreshGeneralSettingsIfStale(maxAgeMillis = 0)
    }
    DisposableEffect(lifecycleOwner, container, authState.session?.user?.id) {
        val observer =
            LifecycleEventObserver { _, event ->
                if (event == Lifecycle.Event.ON_RESUME) {
                    // 回到前台：缓存过期才刷新，失败保留最后已知值。
                    appScope.launch { container.settingsRepository.refreshGeneralSettingsIfStale() }
                    authState.session?.let { session ->
                        appScope.launch {
                            runCatching { container.refreshE2eeSession() }
                        }
                    }
                }
            }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose { lifecycleOwner.lifecycle.removeObserver(observer) }
    }
    // v4 令牌（颜色、字号、圆角、动效）在应用根部提供，外壳的顶栏、底栏、菜单和后续 v4 页面直接读取；
    // 011 T031 起所有页面都是 v4：MaterialTheme 也由 V4Theme 按 v4 颜色提供（随浅色 / 深色）。
    V4Theme(appearance = shellAppearance.appearance, darkTheme = shellAppearance.dark) {
    AppLocalization(language = appLanguage) {
        UpdateHost(controller = container.updateController) {
            Surface(modifier = Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.background) {
                val session = authState.session
                when {
                    // 外观偏好读出前不进入主界面，避免先按默认主题闪一下。
                    authState.isRestoringSession || (session != null && persistedAppearance == null) -> {
                        AuthSystemBars()
                        AuthRestoringScreen()
                    }
                    session == null -> {
                        AuthSystemBars()
                        AuthScreen(
                            viewModel = authViewModel,
                            onOpenDocument = settingsViewModel::loadDocument,
                            onSelectLanguage = settingsViewModel::setAppLanguage,
                        )
                    }
                    else ->
                        CompositionLocalProvider(
                            com.redcode.im.androidapp.feature.roomprofile.LocalRoomProfileServices provides container.roomProfileServices,
                        ) {
                        MainShell(
                            container = container,
                            authViewModel = authViewModel,
                            settingsViewModel = settingsViewModel,
                            currentUser = session.user,
                            accessToken = session.tokens.accessToken,
                            appearanceStore = appearanceStore,
                            notificationChat = notificationChat,
                            onNotificationChatConsumed = onNotificationChatConsumed,
                            notificationDestination = notificationDestination,
                            onNotificationDestinationConsumed = onNotificationDestinationConsumed,
                            pendingGroupInviteCode = pendingGroupInviteCode,
                            onPendingGroupInviteConsumed = onPendingGroupInviteConsumed,
                        )
                        pendingShare?.let { share ->
                            com.redcode.im.androidapp.feature.share.V4ShareTargetScreen(
                                payload = share,
                                chats = container.chatRepository.chats,
                                onCancel = onShareCancelled,
                                onConfirm = onShareTargetChosen,
                            )
                        }
                        }
                }
            }
        }
        // Keep the caller composed so closing a document preserves its navigation and form state.
        if (!authState.isRestoringSession && documentState.kind != null) {
            Dialog(
                onDismissRequest = settingsViewModel::dismissDocument,
                properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false),
            ) {
                // 登录前后同一个 v4 协议页。
                LegalDocumentScreen(
                    state = documentState,
                    onBack = settingsViewModel::dismissDocument,
                    onRetry = { documentState.kind?.let(settingsViewModel::loadDocument) },
                )
            }
        }
    }
    }
}

/** 登录前的 v4 整页（启动过渡、登录注册）：系统栏随 v4 主题。 */
@Composable
private fun AuthSystemBars() {
    val surface = V4Theme.colors.bg
    V4ShellSystemBarsEffect(
        icons = v4ShellSystemBarIcons(dark = V4Theme.colors.isDark, surface = V4ShellSurface.V4Page),
        statusBarColor = surface,
        navigationBarColor = surface,
    )
}

private data class ChatDetailRoutePayload(
    val summary: ChatSummary,
    val entryKey: String,
)

@Composable
private fun MainShell(
    container: AppContainer,
    authViewModel: AuthViewModel,
    settingsViewModel: SettingsViewModel,
    currentUser: AuthUser,
    accessToken: String,
    appearanceStore: V4AppearanceStore,
    notificationChat: ChatSummary? = null,
    onNotificationChatConsumed: () -> Unit = {},
    notificationDestination: NotificationDestination? = null,
    onNotificationDestinationConsumed: () -> Unit = {},
    pendingGroupInviteCode: String? = null,
    onPendingGroupInviteConsumed: () -> Unit = {},
) {
    val context = LocalContext.current
    val shellScope = rememberCoroutineScope()
    var selectedTab by remember { mutableStateOf(MainTab.Default) }
    var selectedChatRoute by remember { mutableStateOf<ChatDetailRoutePayload?>(null) }
    val selectedChat = selectedChatRoute?.summary
    var settledSubpageToken by remember { mutableStateOf<String?>(null) }
    var chatActionsOpen by remember { mutableStateOf(false) }
    var chatDetailAction by remember { mutableStateOf<ChatDetailAction?>(null) }
    var selectedSearchMessageId by remember { mutableStateOf<String?>(null) }
    var groupsOpen by remember { mutableStateOf(false) }
    var groupsInitialPage by remember { mutableStateOf(GroupLandingPage.Directory) }
    var groupsInitialRoomId by remember { mutableStateOf<String?>(null) }
    // 群组页当前 v4 页面的顶栏底色（null = v3 子页），决定状态栏 / 导航栏底色（011 T029）。
    var groupsSurfaceStyle by remember { mutableStateOf<com.redcode.im.androidapp.ui.v4.V4TopBarStyle?>(null) }
    // “设置”已是独立 Tab；settingsOpen 只用于从“我的 → 账号与安全”压入的账号页。
    var settingsOpen by remember { mutableStateOf(false) }
    var settingsInitialPage by remember { mutableStateOf(SettingsPage.Root) }
    var settingsTabSubpageOpen by remember { mutableStateOf(false) }
    var appearanceOpen by remember { mutableStateOf(false) }
    var plusMenuOpen by remember { mutableStateOf(false) }
    var newChatOpen by remember { mutableStateOf(false) }
    var chatArchiveOpen by remember { mutableStateOf(false) }
    var chatListEditing by remember { mutableStateOf(false) }
    var profileOpen by remember { mutableStateOf(false) }
    var contactsSubpageOpen by remember { mutableStateOf(false) }
    // 联系人 Tab 里当前 v4 子页的顶栏底色（null = Tab 根页或仍为 v3 的举报页）。
    var contactsSubpageStyle by remember { mutableStateOf<com.redcode.im.androidapp.ui.v4.V4TopBarStyle?>(null) }
    var contactsAddFriendRequest by remember { mutableStateOf(0) }
    var contactProfileRequest by remember { mutableStateOf<Contact?>(null) }
    var contactReportRequest by remember { mutableStateOf<Contact?>(null) }
    var scanOrigin by remember { mutableStateOf<ScanOrigin?>(null) }
    var qrLoginQrId by remember { mutableStateOf<String?>(null) }
    var scannedUserRoute by remember { mutableStateOf<ScannedUser?>(null) }
    var myQrCodeOpen by remember { mutableStateOf(false) }
    var favoritesOpen by remember { mutableStateOf(false) }
    var globalSearchOpen by remember { mutableStateOf(false) }
    var stickersOpen by remember { mutableStateOf(false) }
    var stickerStoreOpen by remember { mutableStateOf(false) }
    var stickerPackId by remember { mutableStateOf<String?>(null) }
    var appInForeground by remember { mutableStateOf(true) }
    val chatListViewModel =
        rememberOwnedViewModel {
            ChatListViewModel(
                chatRepository = container.chatRepository,
                roomRepository = container.roomRepository,
            )
        }
    val contactsViewModel =
        rememberOwnedViewModel {
            ContactsViewModel(
                contactsRepository = container.contactsRepository,
                groupDirectoryCountProvider = {
                    container.roomRepository.refreshGroupDirectory().size
                },
                settingsRepository = container.settingsRepository,
            )
        }
    val reportViewModel =
        rememberOwnedViewModel {
            ReportViewModel(
                container.reportRepository,
                contextProvider =
                    com.redcode.im.androidapp.feature.roomprofile.LocalReportContextProvider(
                        chatRepository = container.chatRepository,
                        isLocalOnlyRuntime = { container.isLocalOnlyMessageRuntime() },
                    ),
            )
        }
    val groupsViewModel = rememberOwnedViewModel { GroupManagementViewModel(container.roomRepository, container.contactsRepository) }
    val profileViewModel = rememberOwnedViewModel { ProfileViewModel(container.authRepository, container.profileSignatureRepository) }
    val passwordViewModel = rememberOwnedViewModel { PasswordViewModel(container.authRepository) }
    val feedbackViewModel =
        rememberOwnedViewModel { FeedbackViewModel(container.feedbackRepository, com.redcode.im.androidapp.data.feedback.AndroidFeedbackDiagnostics(context)) }
    val diagLogScope = rememberCoroutineScope()
    val diagnosticLogCoordinator =
        remember(container, currentUser.id) {
            container.diagnosticLogRequestRepository?.let { repo ->
                val diagnostics = com.redcode.im.androidapp.data.feedback.AndroidFeedbackDiagnostics(context)
                com.redcode.im.androidapp.data.feedback.DiagnosticLogRequestCoordinator(
                    repository = repo,
                    feedbackRepository = container.feedbackRepository,
                    scope = diagLogScope,
                    logBuilder = { days -> com.redcode.im.androidapp.data.feedback.buildAndroidDiagnosticLogForDays(days) },
                    clientInfoProvider = { diagnostics.clientInfo() },
                )
            }
        }
    val emptyDiagPrompt = remember { kotlinx.coroutines.flow.MutableStateFlow<com.redcode.im.androidapp.data.feedback.PendingDiagnosticLogItem?>(null) }
    val emptyDiagUploading = remember { kotlinx.coroutines.flow.MutableStateFlow(false) }
    val activeDiagnosticPrompt by (diagnosticLogCoordinator?.activePrompt ?: emptyDiagPrompt).collectAsStateWithLifecycle()
    val diagnosticUploading by (diagnosticLogCoordinator?.isUploading ?: emptyDiagUploading).collectAsStateWithLifecycle()
    val versionViewModel = rememberOwnedViewModel { VersionViewModel(container.updateController) }
    val deactivateViewModel = rememberOwnedViewModel { DeactivateViewModel(container.authRepository) }
    val scanViewModel =
        rememberOwnedViewModel(currentUser.id) {
            ScanViewModel(
                qrRepository = container.qrRepository,
                contactsRepository = container.contactsRepository,
                currentUserId = currentUser.id,
                userQrRepository = container.userQrRepository,
            )
        }
    val favoritesViewModel = rememberOwnedViewModel { FavoritesViewModel(container.chatRepository) }
    // 011 T047：全局搜索分段（聊天 / 联系人与群成员 / @用户名 / 消息）；本机数据在每次输入时读取当前值。
    val globalSearchSavedTitle = appString(R.string.favorite_chat)
    val currentGlobalSearchSavedTitle by rememberUpdatedState(globalSearchSavedTitle)
    val globalSearchViewModel =
        rememberOwnedViewModel {
            GlobalSearchViewModel(
                chatRepository = container.chatRepository,
                searchUsers = { keyword -> container.contactsRepository.search(keyword) },
                localData = {
                    com.redcode.im.androidapp.feature.chat.v4.GlobalSearchLocalData(
                        currentUserId = currentUser.id,
                        chats = chatListViewModel.chats.value,
                        friends = contactsViewModel.uiState.value.contacts,
                        groupMembers = chatListViewModel.groupMembers.value,
                        remarks = com.redcode.im.androidapp.core.model.FriendRemarks.current,
                        savedTitle = currentGlobalSearchSavedTitle,
                        memberProfilesRestricted = com.redcode.im.androidapp.core.model.GroupMemberProfilePrivacy.adminOnly,
                    )
                },
            )
        }
    remember(container) {
        val resolver = StickerUrlResolver { key, force -> container.emojiRepository.resolveStickerImageUrl(key, force) }
        StickerImageLoader.resolver = resolver
        StickerImageLoader.diskCache = container.emojiFileCache
        resolver
    }
    val myStickersViewModel = rememberOwnedViewModel { MyStickersViewModel(container.emojiRepository) }
    val stickerStoreViewModel = rememberOwnedViewModel { StickerStoreViewModel(container.emojiRepository) }
    val stickerPackDetailViewModel =
        stickerPackId?.let { packId ->
            rememberOwnedViewModel(packId) { StickerPackDetailViewModel(container.emojiRepository, packId) }
        }
    val voiceTranscriber =
        remember(context.applicationContext) {
            SherpaOnnxVoiceTranscriber(context.applicationContext)
        }
    val chatDetailEntries =
        remember(container.chatRepository, currentUser.id, currentUser.displayName) {
            ChatDetailRouteEntryStore(
                factory = { roomId ->
                    ChatDetailViewModel(
                        chatRepository = container.chatRepository,
                        roomId = roomId,
                        currentUserId = currentUser.id,
                        currentUserName = currentUser.displayName,
                        audioPlaybackController = AndroidAudioPlaybackController(),
                        chatPreferenceStore = container.userPreferenceStore,
                        emojiRepository = container.emojiRepository,
                        uploadPolicyRepository = container.uploadPolicyRepository,
                        roomRepository = container.roomRepository,
                        settingsRepository = container.settingsRepository,
                        voiceTranscriber = voiceTranscriber,
                        pollRepository = container.pollRepository,
                        translationRepository = container.translationRepository,
                        translationConsentStore = container.userPreferenceStore,
                        draftStore = container.chatDraftStore,
                        draftWriteAllowed = { container.authRepository.session.value?.user?.id == currentUser.id },
                        uploadScope = com.redcode.im.androidapp.data.upload.AppUploadScope.scope,
                        linkPreviewRepository = container.linkPreviewRepository,
                        typingSender = { typingRoomId, typing -> container.webSocketClient?.setTyping(typingRoomId, typing) == true },
                        userSettings = container.userSettingsController.state.map { it.settings },
                        typingEnabled = container.userPreferenceStore.privacy.map { it.typingStatus },
                        typingReconnects =
                            container.webSocketClient?.status
                                ?.filter { it == com.redcode.im.androidapp.realtime.WebSocketConnectionStatus.Authenticated }
                                ?.map { }
                                ?: kotlinx.coroutines.flow.emptyFlow(),
                    )
                },
                close = ChatDetailViewModel::close,
            )
        }
    val openChat: (ChatSummary) -> Unit = { summary ->
        val entry = chatDetailEntries.enter(summary.roomId)
        selectedChatRoute = ChatDetailRoutePayload(summary = summary, entryKey = entry.key)
    }
    // 群内资料卡「发消息」：复用通讯录私聊打开逻辑（POST /friends/{id}/chat，服务端不校验好友关系），关闭群页后进入私聊。
    val openGroupMemberDirectChat: com.redcode.im.androidapp.feature.rooms.GroupMemberDirectChatOpener = { target, onOpened, onFailed ->
        contactsViewModel.openPrivateChat(target.toContact(), onFailed = onFailed) { roomId ->
            onOpened()
            groupsInitialPage = GroupLandingPage.Directory
            groupsInitialRoomId = null
            groupsOpen = false
            chatActionsOpen = false
            selectedSearchMessageId = null
            openChat(
                ChatSummary(
                    roomId = roomId,
                    title = target.displayName,
                    roomType = ChatRoomType.Direct,
                    lastMessagePreview = AppText.string(R.string.chat_no_messages),
                    avatarUrl = target.avatarUrl,
                    avatarObjectKey = target.avatarObjectKey,
                    friendUserId = target.userId,
                    updatedAt = Instant.now(),
                ),
            )
        }
    }
    DisposableEffect(chatDetailEntries) {
        onDispose(chatDetailEntries::closeAll)
    }
    val loginDevicesViewModel = rememberOwnedViewModel { LoginDevicesViewModel(container.authRepository) }
    val loginHistoryViewModel = rememberOwnedViewModel { LoginHistoryViewModel(container.authRepository) }
    val blockedUsersViewModel = rememberOwnedViewModel { BlockedUsersViewModel(container.blockedRepository) }
    val chatSettingsViewModel =
        rememberOwnedViewModel {
            ChatSettingsViewModel(
                userPreferenceStore = container.userPreferenceStore,
                mediaCacheSize = container::mediaCacheSize,
                clearMediaCache = container::clearMediaCaches,
            )
        }
    val e2eeDeviceViewModel = rememberOwnedOptionalViewModel(currentUser.id, accessToken) {
        container.makeE2eeDeviceManagementViewModel(currentUser.id, accessToken)
    }
    val realtimeChats by chatListViewModel.chats.collectAsStateWithLifecycle()
    // 011 T046：会话列表 / 会话页的连接状态提示（断网立即“等待网络”，未鉴权超过 3 秒“连接中”）。
    val connectionBanner = com.redcode.im.androidapp.feature.chat.v4.rememberV4ConnectionBanner(container.webSocketClient?.status)
    // 011 T030：设置 / 我的 v4 页面所需的状态。
    val userSettingsState by container.userSettingsController.state.collectAsStateWithLifecycle()
    val v4Folders by chatListViewModel.folders.collectAsStateWithLifecycle()
    val v4FolderLimit by container.chatRepository.chatFolderLimit.collectAsStateWithLifecycle(initialValue = com.redcode.im.androidapp.data.chat.DEFAULT_CHAT_FOLDER_LIMIT)
    val v4FoldersSupported by container.chatRepository.chatV4ApiSupported.collectAsStateWithLifecycle(initialValue = null)
    val v4FolderData =
        com.redcode.im.androidapp.feature.settings.v4.V4FolderData(
            folders = v4Folders,
            limit = v4FolderLimit,
            supported = v4FoldersSupported,
            chats = realtimeChats,
            manager = container.chatFolderManager,
        )
    val v4DeviceCount = loginDevicesViewModel.uiState.collectAsStateWithLifecycle().value.activeDevices.size.takeIf { it > 0 }
    val v4BlockedCount = blockedUsersViewModel.uiState.collectAsStateWithLifecycle().value.users.size
    // WS 每次（重新）鉴权后重读服务端设置：断线期间其它设备的修改不会丢（与 iOS 重连重读一致）。
    LaunchedEffect(container.webSocketClient) {
        container.webSocketClient?.status?.collect { status ->
            if (status == com.redcode.im.androidapp.realtime.WebSocketConnectionStatus.Authenticated) {
                container.userSettingsController.load()
                // 014 T026：WS（重新）鉴权后重读权益（断线期间的开通 / 取消不会丢）。
                launch { container.entitlementsRepository.refresh() }
            }
        }
    }
    // 014 T026：登录后先用本账号缓存的权益（无缓存按未开通），再联网刷新；回到前台也刷新。
    LaunchedEffect(currentUser.id) {
        container.entitlementsRepository.restoreCached()
        container.entitlementsRepository.refresh()
    }
    LaunchedEffect(container.appForeground) {
        container.appForeground.collect { foreground ->
            if (foreground) container.entitlementsRepository.refresh()
        }
    }
    val v4AccountPage: @Composable (V4StAccountPage, (V4StAccountPage) -> Unit, () -> Unit) -> Unit =
        { page, open, back ->
            V4SettingsAccountPages(
                page = page,
                open = open,
                back = back,
                currentUser = currentUser,
                accessToken = accessToken,
                avatarCacheRepository = container.avatarCacheRepository,
                authViewModel = authViewModel,
                settingsViewModel = settingsViewModel,
                passwordViewModel = passwordViewModel,
                feedbackViewModel = feedbackViewModel,
                versionViewModel = versionViewModel,
                deactivateViewModel = deactivateViewModel,
                loginDevicesViewModel = loginDevicesViewModel,
                loginHistoryViewModel = loginHistoryViewModel,
                blockedUsersViewModel = blockedUsersViewModel,
                e2eeDeviceViewModel = e2eeDeviceViewModel,
            )
        }
    val contactsUiState by contactsViewModel.uiState.collectAsStateWithLifecycle()
    val scanUiState by scanViewModel.uiState.collectAsStateWithLifecycle()
    val groupMembers by chatListViewModel.groupMembers.collectAsStateWithLifecycle()
    val groupMemberCounts by chatListViewModel.groupMemberCounts.collectAsStateWithLifecycle()
    val settings by settingsViewModel.settings.collectAsStateWithLifecycle()
    val notifications by settingsViewModel.notifications.collectAsStateWithLifecycle(initialValue = NotificationPreferences())
    NotificationPermissionPrompt(appNotificationsEnabled = settings.notificationEnabled)
    val currentSettings by rememberUpdatedState(settings)
    val currentNotificationPreferences by rememberUpdatedState(notifications)
    val activeRoomId by rememberUpdatedState(selectedChat?.roomId)
    // 供 FCM Service 判断：应用在前台且正打开该会话时不重复弹通知。
    SideEffect { com.redcode.im.androidapp.feature.notifications.AppPresence.update(appInForeground, activeRoomId) }
    DisposableEffect(Unit) {
        onDispose { com.redcode.im.androidapp.feature.notifications.AppPresence.update(false, null) }
    }
    // 011 T050：打开 / 读完会话撤销其通知、角标数（快捷回复发送通道在进程级登记）。
    com.redcode.im.androidapp.feature.notifications.NotificationStateEffects(
        dispatcher = container.notificationDispatcher,
        chats = realtimeChats,
        appInForeground = appInForeground,
        activeRoomId = activeRoomId,
    )
    val currentUserId by rememberUpdatedState(currentUser.id)
    val pendingGroupInvitations by groupsViewModel.pendingInvitationCount.collectAsStateWithLifecycle()
    val tabBadgeCounts =
        mainTabBadgeCounts(
            chats = realtimeChats,
            incomingRequests = contactsUiState.incomingRequests,
            pendingGroupInvitations = pendingGroupInvitations,
        )
    val activeScanDepth = if (selectedChat != null) 2 else 1
    val stickerDepths =
        stickerRouteDepths(
            parentOpen = settingsOpen || selectedChat != null,
            stickersOpen = stickersOpen,
            storeOpen = stickerStoreOpen,
        )
    val mainRoute: SubpageRoute =
        when {
            stickerPackId != null ->
                SubpageRoute(
                    token = "sticker-pack:${stickerPackId}",
                    depth = stickerDepths.pack,
                    payload = stickerPackDetailViewModel,
                )
            stickerStoreOpen -> SubpageRoute("sticker-store", stickerDepths.store)
            stickersOpen -> SubpageRoute("stickers", stickerDepths.stickers)
            favoritesOpen -> SubpageRoute("favorites", 1)
            globalSearchOpen && contactProfileRequest != null ->
                SubpageRoute(
                    token = "contact-profile:${contactProfileRequest!!.userId}",
                    depth = 2,
                    payload = contactProfileRequest,
                )
            globalSearchOpen -> SubpageRoute("global-search", 1)
            qrLoginQrId != null && scanOrigin != null ->
                SubpageRoute(
                    token = "scan-qr-confirm:${qrLoginQrId}",
                    depth = activeScanDepth + 1,
                    payload = qrLoginQrId,
                )
            scannedUserRoute != null ->
                SubpageRoute(
                    token = "scan-user:${scannedUserRoute!!.contact.userId}",
                    depth = activeScanDepth + 1,
                    payload = scannedUserRoute,
                )
            scanOrigin != null ->
                SubpageRoute(
                    token = "scan:${scanOrigin!!.name}",
                    depth = activeScanDepth,
                    payload = scanOrigin,
                )
            myQrCodeOpen -> SubpageRoute("my-qr-code", 1)
            contactReportRequest != null ->
                SubpageRoute(
                    token = "contact-report:${contactReportRequest!!.userId}",
                    depth = if (selectedChat != null || scannedUserRoute != null) 3 else 2,
                    payload = contactReportRequest,
                )
            contactProfileRequest != null ->
                SubpageRoute(
                    token = "contact-profile:${contactProfileRequest!!.userId}",
                    depth =
                        when {
                            chatActionsOpen -> 3
                            selectedChat != null || groupsOpen -> 2
                            else -> 1
                        },
                    payload = contactProfileRequest,
                )
            selectedChat != null && !groupsOpen ->
                when {
                    chatActionsOpen ->
                        SubpageRoute(
                            token = "chat-actions:${selectedChat.roomId}",
                            depth = 2,
                            payload = selectedChat,
                        )
                    else ->
                        SubpageRoute(
                            token = "chat:${selectedChatRoute!!.entryKey}",
                            depth = 1,
                            payload = selectedChatRoute,
                        )
                }
            groupsOpen ->
                SubpageRoute(
                    token = "groups:$groupsInitialPage:${groupsInitialRoomId}",
                    depth = if (selectedChat != null && chatActionsOpen) 3 else if (selectedChat != null) 2 else 1,
                    payload = groupsInitialPage to groupsInitialRoomId,
                )
            settingsOpen ->
                SubpageRoute(
                    token = "settings:${settingsInitialPage}",
                    depth = 1,
                    payload = settingsInitialPage,
                )
            appearanceOpen -> SubpageRoute(APPEARANCE_ROUTE, 1)
            newChatOpen -> SubpageRoute(NEW_CHAT_ROUTE, 1)
            chatArchiveOpen -> SubpageRoute(CHAT_ARCHIVE_ROUTE, 1)
            profileOpen -> SubpageRoute("profile", 1)
            else -> SubpageRoute("tab:${selectedTab.name}", 0)
        }

    val subpageStack = remember { mutableStateListOf<SubpageRoute>() }
    LaunchedEffect(mainRoute) {
        if (mainRoute.depth > 0) {
            val existingIndex = subpageStack.indexOfFirst { it.token == mainRoute.token }
            if (existingIndex == -1) {
                subpageStack.add(mainRoute)
            } else {
                while (subpageStack.size > existingIndex + 1) {
                    subpageStack.removeAt(subpageStack.lastIndex)
                }
                subpageStack[existingIndex] = mainRoute
            }
        } else {
            subpageStack.clear()
        }
    }

    // 在线状态：会话列表/联系人页可见时批量轮询（私聊对象 + 好友，60s）；打开私聊时轮询对方（30s）。
    // 仓库自身按 App 前后台暂停，并对短时间内已查询的用户去重。
    val presenceRepository = container.presenceRepository
    val presenceFlow =
        remember(presenceRepository) {
            presenceRepository?.presence
                ?: kotlinx.coroutines.flow.MutableStateFlow(emptyMap<String, com.redcode.im.androidapp.data.presence.UserPresence>())
        }
    val presenceByUser by presenceFlow.collectAsStateWithLifecycle()
    val onlineUserIds =
        remember(presenceByUser) { presenceByUser.values.filter { it.online }.mapTo(mutableSetOf()) { it.userId } }
    val presenceListTargets =
        remember(realtimeChats, contactsUiState.contacts) {
            (
                realtimeChats.filter { it.roomType == ChatRoomType.Direct }.mapNotNull { it.friendUserId } +
                    contactsUiState.contacts.map { it.userId }
            ).toSet()
        }
    val latestPresenceListTargets by rememberUpdatedState(presenceListTargets)
    val presenceListVisible =
        mainRoute.depth == 0 &&
            (selectedTab == MainTab.Chats || (selectedTab == MainTab.Contacts && !contactsSubpageOpen))
    LaunchedEffect(presenceRepository, presenceListVisible, currentUser.id) {
        if (presenceRepository != null && presenceListVisible) {
            presenceRepository.poll(
                androidx.compose.runtime.snapshotFlow { latestPresenceListTargets },
                com.redcode.im.androidapp.data.presence.PresenceRepository.LIST_INTERVAL_MILLIS,
            )
        }
    }
    val directPeerId = selectedChat?.takeIf { it.roomType == ChatRoomType.Direct }?.friendUserId
    LaunchedEffect(presenceRepository, directPeerId, currentUser.id) {
        if (presenceRepository != null && directPeerId != null) {
            presenceRepository.poll(
                kotlinx.coroutines.flow.flowOf(listOf(directPeerId)),
                com.redcode.im.androidapp.data.presence.PresenceRepository.DIRECT_CHAT_INTERVAL_MILLIS,
            )
        }
    }

    val lifecycleOwner = LocalLifecycleOwner.current
    DisposableEffect(lifecycleOwner) {
        val observer =
            LifecycleEventObserver { _, event ->
                val foregroundEvent =
                    when (event) {
                        Lifecycle.Event.ON_RESUME -> AppForegroundEvent.Resume
                        Lifecycle.Event.ON_PAUSE -> AppForegroundEvent.Pause
                        Lifecycle.Event.ON_STOP -> AppForegroundEvent.Stop
                        else -> null
                    }
                foregroundEvent?.let {
                    appInForeground = AppForegroundTracker.next(appInForeground, it)
                    if (BuildConfig.DEBUG) android.util.Log.d("RedCodeNotifications", "Foreground event: $it")
                }
            }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose { lifecycleOwner.lifecycle.removeObserver(observer) }
    }
    LaunchedEffect(notificationChat?.roomId) {
        notificationChat?.let { chat ->
            selectedTab = MainTab.Chats
            plusMenuOpen = false
            qrLoginQrId = null
            scannedUserRoute = null
            scanOrigin = null
            scanViewModel.reset()
            selectedSearchMessageId = null
            openChat(chat)
            onNotificationChatConsumed()
        }
    }
    // 群邀请链接（扫码、消息里点链接、系统级唤起）→ 应用内加群页（011 FR-027）。
    val openGroupInvite: (String) -> Unit = { code ->
        plusMenuOpen = false
        qrLoginQrId = null
        scannedUserRoute = null
        scanOrigin = null
        scanViewModel.reset()
        contactProfileRequest = null
        chatActionsOpen = false
        groupsInitialPage = GroupLandingPage.JoinLink
        groupsInitialRoomId = code
        groupsOpen = true
    }
    LaunchedEffect(pendingGroupInviteCode) {
        pendingGroupInviteCode?.let { code ->
            openGroupInvite(code)
            onPendingGroupInviteConsumed()
        }
    }
    LaunchedEffect(notificationDestination) {
        when (notificationDestination) {
            NotificationDestination.GroupInvitations -> {
                selectedTab = MainTab.Contacts
                plusMenuOpen = false
                qrLoginQrId = null
                scannedUserRoute = null
                scanOrigin = null
                scanViewModel.reset()
                groupsInitialPage = GroupLandingPage.Invitations
                groupsInitialRoomId = null
                groupsOpen = true
                groupsViewModel.refreshInvitations()
                onNotificationDestinationConsumed()
            }
            null -> Unit
        }
    }
    // 启动时拉取一次，使角标不依赖先打开群页；之后由 group_invitation 事件触发刷新。
    LaunchedEffect(currentUser.id) {
        groupsViewModel.refreshInvitations()
    }
    LaunchedEffect(container, currentUser.id) {
        container.groupInvitationRefresh.collect { groupsViewModel.refreshInvitations() }
    }
    LaunchedEffect(diagnosticLogCoordinator, currentUser.id) {
        diagnosticLogCoordinator?.checkPending(force = true)
    }
    LaunchedEffect(diagnosticLogCoordinator, container.diagnosticLogRequestRefresh) {
        if (diagnosticLogCoordinator == null) return@LaunchedEffect
        container.diagnosticLogRequestRefresh.collect { diagnosticLogCoordinator.checkPending(force = true) }
    }
    LaunchedEffect(diagnosticLogCoordinator, appInForeground) {
        if (appInForeground) diagnosticLogCoordinator?.checkPending(force = false)
    }
    activeDiagnosticPrompt?.let { prompt ->
        val baseBody = appString(R.string.diag_req_body, prompt.days)
        val body =
            prompt.reason?.trim()?.takeIf { it.isNotEmpty() }?.let { reason ->
                "$baseBody\n${appString(R.string.diag_req_reason, reason)}"
            } ?: baseBody
        val approved = remember(prompt.id) { java.util.concurrent.atomic.AtomicBoolean(false) }
        V4OverlayHost(
            onDismissed = { if (!approved.get()) diagnosticLogCoordinator?.declineActivePrompt() },
        ) { visible, dismiss ->
            V4Alert(
                visible = visible,
                title = appString(R.string.diag_req_title),
                text = body,
                confirmLabel = appString(if (diagnosticUploading) R.string.diag_req_uploading else R.string.diag_req_confirm),
                cancelLabel = appString(R.string.diag_req_decline),
                onConfirm = {
                    approved.set(true)
                    diagnosticLogCoordinator?.approveActivePrompt()
                },
                onDismiss = dismiss,
            )
        }
    }
    LaunchedEffect(selectedChatRoute?.entryKey) {
        chatActionsOpen = false
    }

    BackHandler(
        enabled =
                qrLoginQrId != null ||
                scannedUserRoute != null ||
                scanOrigin != null ||
                myQrCodeOpen ||
                contactReportRequest != null ||
                contactProfileRequest != null ||
                selectedChat != null ||
                chatActionsOpen ||
                groupsOpen ||
                settingsOpen ||
                appearanceOpen ||
                newChatOpen ||
                chatArchiveOpen ||
                profileOpen ||
                favoritesOpen ||
                globalSearchOpen ||
                stickersOpen ||
                stickerStoreOpen ||
                stickerPackId != null,
    ) {
        when {
            qrLoginQrId != null -> {
                qrLoginQrId = null
                scanViewModel.reset()
            }
            contactReportRequest != null -> {
                reportViewModel.reset()
                contactReportRequest = null
            }
            scannedUserRoute != null -> {
                scannedUserRoute = null
                scanViewModel.reset()
            }
            scanOrigin != null -> {
                scanViewModel.reset()
                scanOrigin = null
            }
            myQrCodeOpen -> myQrCodeOpen = false
            contactProfileRequest != null -> contactProfileRequest = null
            chatActionsOpen -> chatActionsOpen = false
            selectedChat != null -> {
                selectedChatRoute = null
                selectedSearchMessageId = null
                chatListViewModel.refreshNow()
            }
            groupsOpen -> groupsOpen = false
            settingsOpen -> {
                settingsInitialPage = SettingsPage.Root
                settingsOpen = false
            }
            appearanceOpen -> appearanceOpen = false
            newChatOpen -> newChatOpen = false
            chatArchiveOpen -> chatArchiveOpen = false
            profileOpen -> profileOpen = false
            favoritesOpen -> favoritesOpen = false
            globalSearchOpen -> globalSearchOpen = false
            stickerPackId != null -> stickerPackId = null
            stickerStoreOpen -> stickerStoreOpen = false
            stickersOpen -> stickersOpen = false
        }
    }

    LaunchedEffect(accessToken) {
        container.webSocketClient?.connect(accessToken)
    }
    LaunchedEffect(realtimeChats) {
        container.webSocketClient?.ensureRoomsSubscribed(realtimeChats.map { it.roomId }, pruneMissing = true)
    }
    val invitationAlertGate = remember { GroupInvitationAlertGate() }
    container.webSocketClient?.let { client ->
        LaunchedEffect(client, currentUser.id) {
            com.redcode.im.androidapp.realtime.recoverChatOnReconnect(
                statuses = client.status,
                repository = container.chatRepository,
                activeRoomId = { activeRoomId },
            )
        }
        LaunchedEffect(client, currentUser.id) {
            client.status.collect { status ->
                if (status == com.redcode.im.androidapp.realtime.WebSocketConnectionStatus.Authenticated) {
                    container.pollRepository?.invalidate()
                    // WebSocket 鉴权成功（含断线重连）：可能错过了后台设置变更，缓存过期才刷新。
                    launch { container.settingsRepository.refreshGeneralSettingsIfStale() }
                }
            }
        }
        LaunchedEffect(client) {
            client.eventFlow.collect { event ->
                withContext(Dispatchers.Default) {
                    container.realtimeEventProcessor?.handle(event)
                }
                if (event.type == GroupInvitationPush.WS_EVENT_TYPE) {
                    GroupInvitationAlert.fromWebSocket(event.payload)?.let { alert ->
                        if (currentSettings.notificationEnabled && invitationAlertGate.accept(alert)) {
                            val body =
                                if (alert.inviterName.isBlank()) {
                                    AppText.string(R.string.group_invitation_notify_body_no_inviter, alert.roomName)
                                } else {
                                    AppText.string(R.string.group_invitation_notify_body, alert.inviterName, alert.roomName)
                                }
                            container.notificationDispatcher.showMessageNotification(
                                alert.toNotificationMessage(AppText.string(R.string.group_invitation_notify_title), body),
                            )
                        }
                    }
                }
                if (event.type == "message") {
                    if (BuildConfig.DEBUG) android.util.Log.d("RedCodeNotifications", "Message event received")
                    // Read the live flow and lifecycle state even when background recomposition is paused.
                    val knownChats = chatListViewModel.chats.value
                    val parsed = NotificationMessageParser.fromWebSocket(event.payload, knownChats)
                    if (parsed == null) {
                        com.redcode.im.androidapp.feature.notifications.NotificationDecisionLog.skip(
                            com.redcode.im.androidapp.feature.notifications.NotificationSkipReason.MalformedEvent,
                            roomId = null,
                            messageId = null,
                            type = null,
                            context = "source=ws",
                        )
                    }
                    parsed?.let { message ->
                        val chat = knownChats.firstOrNull { it.roomId == message.roomId }
                        val roomMode = chat?.let { if (it.isMuted) ChatNotificationMode.Muted else it.notificationMode }
                        val preview = currentNotificationPreferences.summaries
                        val diagnostics =
                            com.redcode.im.androidapp.feature.notifications.NotificationDecisionLog.context(
                                source = "ws",
                                mode = roomMode,
                                appInForeground = appInForeground,
                                activeRoomId = activeRoomId,
                                preview = preview,
                            )
                        // T040：决策与跳过原因写进本地诊断日志（总开关 / 自己发的 / 会话静音 / 仅提及 / 前台正在看该会话）。
                        val skip =
                            com.redcode.im.androidapp.feature.notifications.LiveNotificationDecider.decide(
                                message,
                                com.redcode.im.androidapp.feature.notifications.LiveNotificationInput(
                                    appInForeground = appInForeground,
                                    notificationsEnabled = currentSettings.notificationEnabled,
                                    activeRoomId = activeRoomId,
                                    currentUserId = currentUserId,
                                    roomMode = roomMode,
                                    isGroup = message.roomType == "group",
                                    mentionedUserIds =
                                        com.redcode.im.androidapp.feature.notifications.LiveNotificationDecider.mentionedUserIds(event.payload),
                                ),
                            )
                        if (skip != null) {
                            if (BuildConfig.DEBUG) android.util.Log.d("RedCodeNotifications", "Message notification suppressed by policy")
                            com.redcode.im.androidapp.feature.notifications.NotificationDecisionLog.skip(skip, message, diagnostics)
                            return@let
                        }
                        val displayText =
                            if (preview) message.text else AppText.string(R.string.g1_notification_new_message_generic)
                        container.notificationDispatcher.showMessageNotification(
                            message.copy(text = displayText, diagnostics = diagnostics),
                        )
                    }
                }
            }
        }
    }
    DisposableEffect(container.webSocketClient) {
        onDispose {
            if (BuildConfig.DEBUG) android.util.Log.d("RedCodeNotifications", "Main shell disposed")
            container.webSocketClient?.disconnect()
        }
    }

    // ---------- v4 导航外壳（011 T026；T031 起所有子页都是 v4 页面） ----------
    val v4Colors = V4Theme.colors
    val density = LocalDensity.current
    val navigationBarBottomPx = WindowInsets.navigationBars.getBottom(density)
    val navigationBarBottom = with(density) { navigationBarBottomPx.toDp() }
    val tabInsets =
        remember(navigationBarBottom) {
            V4ShellInsets(tabContentBottom = V4ShellTabContentSpacer + navigationBarBottom)
        }
    val glassState = rememberV4GlassState()
    // 当前系统栏下方显示的是什么：Tab 根页（v4 顶栏）还是 v4 整页（各页自己避让导航栏）。
    val tabRootVisible = mainRoute.depth == 0 && !contactsSubpageOpen && !settingsTabSubpageOpen
    val shellSurface = if (tabRootVisible) V4ShellSurface.TabRoot else V4ShellSurface.V4Page
    val v4PageTopColor =
        v4ShellPageTopColor(
            token = mainRoute.token,
            colors = v4Colors,
            groupsStyle = groupsSurfaceStyle,
            contactsStyle = contactsSubpageStyle.takeIf { mainRoute.depth == 0 && contactsSubpageOpen },
        )
    val statusAreaTarget =
        when (shellSurface) {
            V4ShellSurface.TabRoot -> v4ShellTopBarColor(selectedTab)
            else -> v4PageTopColor
        }
    // 进出子页面时状态栏区域底色随转场过渡；Tab 之间切换与主题切换直接换色。
    var settledSurface by remember { mutableStateOf(shellSurface) }
    val statusAreaColor by animateColorAsState(
        targetValue = statusAreaTarget,
        animationSpec = if (settledSurface == shellSurface) snap() else tween(230),
        label = "shellStatusArea",
    )
    SideEffect { settledSurface = shellSurface }
    // 扫一扫是黑底全屏页：系统栏用浅色图标。
    val scanVisible = !tabRootVisible && mainRoute.token.startsWith("scan:")
    V4ShellSystemBarsEffect(
        icons =
            v4ShellSystemBarIcons(
                dark = v4Colors.isDark || scanVisible,
                surface = shellSurface,
                tabBodyFollowsTheme = true,
            ),
        statusBarColor = statusAreaTarget,
        navigationBarColor = if (shellSurface == V4ShellSurface.TabRoot) v4ShellTopBarColor(selectedTab) else v4PageTopColor,
    )
    val openScan: (ScanOrigin) -> Unit = { origin ->
        scanViewModel.reset()
        scanOrigin = origin
    }
    val openCreateGroup: () -> Unit = {
        groupsInitialPage = GroupLandingPage.Create
        groupsOpen = true
    }
    val openAddFriend: () -> Unit = {
        contactsAddFriendRequest += 1
        selectedTab = MainTab.Contacts
    }
    val onPlusMenuAction: (V4PlusMenuAction) -> Unit = { action ->
        when (action) {
            // 新建聊天：v4 选人页（011 T027）。
            V4PlusMenuAction.NewChat -> newChatOpen = true
            V4PlusMenuAction.NewGroup -> openCreateGroup()
            V4PlusMenuAction.AddFriend -> openAddFriend()
            V4PlusMenuAction.Scan -> openScan(ScanOrigin.PlusMenu)
        }
    }

    // 底栏只在根页显示：放在主界面层里，进入子页时随下层页一起左移并被新页盖住（011 FR-012 补充）；
    // Tab 内部的二级页（联系人 / 设置子页、会话多选）没有经过主栈，底栏按同样方向滑出。
    val tabBarVisible =
        !(chatListEditing && selectedTab == MainTab.Chats) && !contactsSubpageOpen && !settingsTabSubpageOpen
    val onSelectTab: (MainTab) -> Unit = { tab ->
        selectedTab = tab
        selectedChatRoute = null
        selectedSearchMessageId = null
        chatListViewModel.refreshNow()
        groupsOpen = false
        settingsOpen = false
        appearanceOpen = false
        newChatOpen = false
        chatArchiveOpen = false
        profileOpen = false
        contactsSubpageOpen = false
        favoritesOpen = false
        globalSearchOpen = false
        stickersOpen = false
        stickerStoreOpen = false
        stickerPackId = null
        scanOrigin = null
        qrLoginQrId = null
        scannedUserRoute = null
        myQrCodeOpen = false
        scanViewModel.reset()
    }
    // Tab 根页左右滑切页只在真正的根页生效：无子页、无“+”菜单、键盘未弹出。
    val tabSwipeImeVisible = androidx.compose.foundation.layout.WindowInsets.ime.getBottom(LocalDensity.current) > 0
    val tabSwipeEnabled = tabRootVisible && !plusMenuOpen && !(chatListEditing && selectedTab == MainTab.Chats)
    // 底部主 Tab 跟手：位置用小数页号（1.5 = 联系人与设置正中间），点击、松手吸附都走同一个动画状态。
    val tabPos = rememberV4FollowPosition(selectedTab.ordinal.toFloat())
    val chatSwipeInfo = remember { V4ChatSwipeInfo() }
    val tabScope = rememberCoroutineScope()
    var tabPageWidthPx by remember { mutableStateOf(0f) }
    var tabShellOrigin by remember { mutableStateOf(Offset.Zero) }
    var tabDragStart by remember { mutableStateOf(0f) }
    var tabDragStartIndex by remember { mutableStateOf(0) }
    LaunchedEffect(selectedTab) {
        if (!tabPos.dragging) tabPos.settleTo(selectedTab.ordinal.toFloat())
    }
    val shellBottomBar: @Composable BoxScope.() -> Unit = {
        androidx.compose.animation.AnimatedVisibility(
            visible = tabBarVisible,
            modifier = Modifier.align(Alignment.BottomCenter),
            enter =
                androidx.compose.animation.slideInHorizontally(tween(SubpageTransition.DURATION_MILLIS)) { -it / 3 } +
                    androidx.compose.animation.fadeIn(tween(SubpageTransition.DURATION_MILLIS)),
            exit =
                androidx.compose.animation.slideOutHorizontally(tween(SubpageTransition.DURATION_MILLIS)) { -it / 3 } +
                    androidx.compose.animation.fadeOut(tween(SubpageTransition.DURATION_MILLIS / 2)),
        ) {
            val tabLabels = MainTab.entries.associateWith { appString(it.labelRes) }
            V4ShellBottomBar(
                selected = selectedTab,
                items =
                    v4ShellBottomBarItems(
                        label = { tabLabels.getValue(it) },
                        badgeCounts = tabBadgeCounts,
                        meName = currentUser.displayName,
                    ),
                onSelect = onSelectTab,
                glassState = glassState,
                position = { tabPos.value },
                avatar = { item ->
                    // “我的”Tab 用自己的头像作图标；没有头像图片时用 v4 首字母头像。
                    if (currentUser.avatarObjectKey.isNullOrBlank()) {
                        V4Avatar(item.avatarName.orEmpty(), size = 24.dp)
                    } else {
                        androidx.compose.material3.ProvideTextStyle(V4Theme.typography.tabLabel) {
                            CachedAvatarBadge(
                                kind = CachedAvatarKind.CurrentUser,
                                entityId = currentUser.id,
                                objectKey = currentUser.avatarObjectKey,
                                label = currentUser.displayName,
                                token = accessToken,
                                avatarCacheRepository = container.avatarCacheRepository,
                                size = 24.dp,
                                shape = CircleShape,
                            )
                        }
                    }
                },
            )
        }
    }

    Box(modifier = Modifier.fillMaxSize().semantics { testTagsAsResourceId = true }) {
        Scaffold(
            // 这里的底色只在状态栏区域可见：Tab 根页与 v4 顶栏一致，v3 子页面保持白色
            // （与 Android 14 及以下主题里设的白色系统栏一致，避免顶部出现灰带）。
            containerColor = statusAreaColor,
            // 只避让顶部（和横向）；底部各层自己处理：Tab 根页铺到屏幕底，内容从悬浮底栏下滚过，
            // v3 子页面见下方 contentModifier，聊天页自行处理导航栏与输入法。
            contentWindowInsets =
                if (selectedChat != null) {
                    WindowInsets.statusBars
                        .union(WindowInsets.displayCutout)
                        .only(WindowInsetsSides.Top + WindowInsetsSides.Horizontal)
                } else {
                    WindowInsets.systemBars
                        .union(WindowInsets.displayCutout)
                        .only(WindowInsetsSides.Top + WindowInsetsSides.Horizontal)
                },
        ) { padding ->
            Box(modifier = Modifier.padding(padding).consumeWindowInsets(padding)) {
                CompositionLocalProvider(
                    com.redcode.im.androidapp.feature.rooms.v4.LocalGroupInviteLinkOpener provides openGroupInvite,
                    com.redcode.im.androidapp.feature.settings.v4.LocalV4LinkPreviewSendEnabled provides userSettingsState.sendsLinkPreviews,
                ) {
                RedCodeSubpageStack(
                    stack = subpageStack.toList(),
                    modifier = Modifier.fillMaxSize(),
                    onTopRouteSettled = { settledSubpageToken = it?.token },
                    // 子页都是 v4 页面：自己铺到屏幕底并避让导航栏 / 输入法。
                    contentModifier = { Modifier },
                    baseContent = {
                        Box(Modifier.fillMaxSize()) {
                        CompositionLocalProvider(LocalV4ShellInsets provides tabInsets) {
                        Box(
                            modifier =
                                Modifier
                                    .fillMaxSize()
                                    // 悬浮玻璃底栏与“+”菜单从这里取样做背景模糊。
                                    .v4GlassSource(glassState)
                                    .clipToBounds()
                                    // 主 Tab 整页跟手：聊天 Tab 先看分组（分组还能走就归分组），到头继续往外滑才归这里。
                                    .onGloballyPositioned {
                                        tabPageWidthPx = it.size.width.toFloat()
                                        tabShellOrigin = it.positionInRoot()
                                    }
                                    .v4FollowSwipe(
                                        enabled = tabSwipeEnabled && !tabSwipeImeVisible,
                                        pageWidthPx = { tabPageWidthPx },
                                        ignoreDownAt = { p -> chatSwipeInfo.folderBarRect?.contains(p + tabShellOrigin) == true && tabPos.value < 0.5f },
                                        ownerFor = { direction ->
                                            v4TabFollowOwner(
                                                tabPosition = tabPos.value,
                                                direction = direction,
                                                folderPosition = chatSwipeInfo.folderPosition(),
                                                folderCount = chatSwipeInfo.folderCount,
                                                tabCount = MainTab.entries.size,
                                            )
                                        },
                                        onFollowStart = {
                                            // 吸附动画进行中再次按下：从当前位置接续，不跳。
                                            tabDragStart = tabPos.value
                                            tabDragStartIndex = tabPos.value.roundToInt().coerceIn(0, MainTab.entries.size - 1)
                                            tabPos.beginDrag()
                                        },
                                        onDrag = { dx ->
                                            tabScope.launch {
                                                tabPos.dragTo(v4FollowPosition(tabDragStart, dx, tabPageWidthPx, MainTab.entries.size))
                                            }
                                        },
                                        onFollowEnd = { dxPx, vx ->
                                            tabPos.endDrag()
                                            val widthDp = tabPageWidthPx / density.density
                                            val target =
                                                v4SettleTarget(
                                                    startIndex = tabDragStartIndex,
                                                    position = v4FollowPosition(tabDragStart, dxPx, tabPageWidthPx, MainTab.entries.size),
                                                    velocityDpPerSec = vx,
                                                    pageWidthDp = widthDp,
                                                    count = MainTab.entries.size,
                                                )
                                            tabPos.pendingVelocity = if (widthDp > 0f) -vx / widthDp else 0f
                                            if (target != selectedTab.ordinal) {
                                                onSelectTab(MainTab.entries[target])
                                            } else {
                                                tabScope.launch { tabPos.settleTo(target.toFloat()) }
                                            }
                                        },
                                        // 首 / 末主 Tab 继续往外滑：不动（不拉出空白页，也不回弹）。
                                        onRelease = { _, _, _ -> },
                                    ),
                        ) {
                            MainTabPane(active = selectedTab == MainTab.Chats, index = MainTab.Chats.ordinal, position = tabPos) {
                                ChatListScreen(
                                    viewModel = chatListViewModel,
                                    currentUserId = currentUser.id,
                                    accessToken = accessToken,
                                    avatarCacheRepository = container.avatarCacheRepository,
                                    onOpenChat = openChat,
                                    onCreateGroup = openCreateGroup,
                                    onOpenGlobalSearch = { globalSearchOpen = true },
                                    onOpenScan = { openScan(ScanOrigin.PlusMenu) },
                                    onAddFriend = openAddFriend,
                                    active = selectedTab == MainTab.Chats && appInForeground,
                                    onlineUserIds = onlineUserIds,
                                    onOpenPlusMenu = { plusMenuOpen = true },
                                    onOpenArchive = { chatArchiveOpen = true },
                                    onNewChat = { newChatOpen = true },
                                    onEditingChange = { chatListEditing = it },
                                    connectionBanner = connectionBanner,
                                    swipeEnabled = tabSwipeEnabled,
                                    swipeInfo = chatSwipeInfo,
                                )
                            }
                            MainTabPane(active = selectedTab == MainTab.Contacts, index = MainTab.Contacts.ordinal, position = tabPos) {
                                V4ContactsScreen(
                                    viewModel = contactsViewModel,
                                    blockedViewModel = blockedUsersViewModel,
                                    reportViewModel = reportViewModel,
                                    accessToken = accessToken,
                                    avatarCacheRepository = container.avatarCacheRepository,
                                    currentUserId = currentUser.id,
                                    currentAccount = currentUser.accountName,
                                    phoneRule = settings.accountPhoneRule.effectiveOrNull(),
                                    presenceByUser = presenceByUser,
                                    onOpenGroups = { groupsOpen = true },
                                    onOpenScan = { openScan(ScanOrigin.Contacts) },
                                    onOpenMyQr = { myQrCodeOpen = true },
                                    groupInvitationCount = pendingGroupInvitations,
                                    addFriendRequest = contactsAddFriendRequest,
                                    onSubpageChanged = { contactsSubpageOpen = it },
                                    onSubpageStyleChanged = { contactsSubpageStyle = it },
                                    onOpenPrivateChat = { contact, roomId, search ->
                                        selectedSearchMessageId = null
                                        openChat(
                                            realtimeChats.firstOrNull { it.roomId == roomId }
                                                ?: ChatSummary(
                                                    roomId = roomId,
                                                    title = contact.displayName,
                                                    roomType = ChatRoomType.Direct,
                                                    lastMessagePreview = AppText.string(R.string.chat_no_messages),
                                                    avatarUrl = contact.avatarUrl,
                                                    avatarObjectKey = contact.avatarObjectKey,
                                                    friendUserId = contact.userId,
                                                    updatedAt = Instant.now(),
                                                ),
                                        )
                                        if (search) chatDetailAction = ChatDetailAction.Search
                                    },
                                    directChatFor = { userId ->
                                        realtimeChats.firstOrNull { it.roomType == ChatRoomType.Direct && it.friendUserId == userId }
                                    },
                                    onToggleMute = { chat -> chatListViewModel.toggleMuted(chat) },
                                    active = selectedTab == MainTab.Contacts,
                                    backEnabled = mainRoute.depth == 0,
                                    directoryTopBar = {
                                        V4ShellTabTopBar(
                                            tab = MainTab.Contacts,
                                            navigation = {
                                                V4RoundButton(
                                                    onClick = { openScan(ScanOrigin.Contacts) },
                                                    icon = R.drawable.v4_ic_ct_scan,
                                                    contentDescription = appString(R.string.scan),
                                                    modifier = Modifier.testTag("contacts-scan"),
                                                )
                                            },
                                            actions = {
                                                V4RoundButton(
                                                    onClick = { contactsAddFriendRequest += 1 },
                                                    icon = R.drawable.v4_ic_user_plus,
                                                    contentDescription = appString(R.string.add_friend),
                                                    modifier = Modifier.testTag("contacts-add"),
                                                )
                                            },
                                        )
                                    },
                                )
                            }
                            MainTabPane(active = selectedTab == MainTab.Settings, index = MainTab.Settings.ordinal, position = tabPos) {
                                V4SettingsScreen(
                                    settingsViewModel = settingsViewModel,
                                    chatSettingsViewModel = chatSettingsViewModel,
                                    userSettings = container.userSettingsController,
                                    services = container.v4SettingsServices,
                                    folderData = v4FolderData,
                                    deviceCount = v4DeviceCount,
                                    blockedCount = v4BlockedCount,
                                    appearanceSummary = appString(V4Theme.appearance.themeMode.labelRes),
                                    onOpenAppearance = { appearanceOpen = true },
                                    onOpenFavorites = { favoritesOpen = true },
                                    onOpenMyStickers = { stickersOpen = true },
                                    onLogout = authViewModel::logout,
                                    accountPage = v4AccountPage,
                                    active = selectedTab == MainTab.Settings,
                                    backEnabled = mainRoute.depth == 0,
                                    rootTopBar = { V4ShellTabTopBar(tab = MainTab.Settings) },
                                    onSubpageChanged = { settingsTabSubpageOpen = it },
                                )
                            }
                            MainTabPane(active = selectedTab == MainTab.Mine, index = MainTab.Mine.ordinal, position = tabPos) {
                                V4MinePage(
                                    currentUser = currentUser,
                                    accessToken = accessToken,
                                    avatarCacheRepository = container.avatarCacheRepository,
                                    deviceCount = v4DeviceCount,
                                    bottomInset = tabInsets.tabContentBottom,
                                    onOpenProfile = { profileOpen = true },
                                    onOpenMyQr = { myQrCodeOpen = true },
                                    onOpenFavorites = { favoritesOpen = true },
                                    onOpenDevices = {
                                        settingsInitialPage = SettingsPage.LoginDevices
                                        settingsOpen = true
                                    },
                                    onOpenAccount = {
                                        settingsInitialPage = SettingsPage.Account
                                        settingsOpen = true
                                    },
                                    onOpenDocument = settingsViewModel::loadDocument,
                                    topBar = {
                                        V4ShellTabTopBar(
                                            tab = MainTab.Mine,
                                            navigation = {
                                                V4RoundButton(
                                                    onClick = { myQrCodeOpen = true },
                                                    icon = R.drawable.v4_ic_qr,
                                                    contentDescription = appString(R.string.show_my_qr_code),
                                                    modifier = Modifier.testTag("mine-my-qr-code"),
                                                )
                                            },
                                            actions = {
                                                V4RoundButton(
                                                    onClick = { profileOpen = true },
                                                    text = appString(R.string.edit),
                                                    modifier = Modifier.testTag("mine-edit-profile"),
                                                )
                                            },
                                        )
                                    },
                                )
                            }
                        }
                        }
                        shellBottomBar()
                        }
                    },
                ) { route ->
                when {
                    route.token == APPEARANCE_ROUTE ->
                        V4AppearanceScreen(
                            appearance = V4Theme.appearance,
                            onThemeMode = { mode -> shellScope.launch { appearanceStore.setV4ThemeMode(mode) } },
                            onAccent = { accentId -> shellScope.launch { appearanceStore.setV4Accent(accentId) } },
                            onFontScale = { scale -> shellScope.launch { appearanceStore.setV4FontScale(scale) } },
                            onBack = { appearanceOpen = false },
                            onBigEmojiAnimation = { enabled -> shellScope.launch { appearanceStore.setV4BigEmojiAnimation(enabled) } },
                            onLinkPreviewDisplay = { enabled -> shellScope.launch { appearanceStore.setV4LinkPreviewDisplay(enabled) } },
                            onWallpaper = { id -> shellScope.launch { appearanceStore.setV4Wallpaper(id) } },
                            linkPreviewSend = userSettingsState.settings?.linkPreviewEnabled?.takeIf { userSettingsState.showsServerSettings },
                            onLinkPreviewSend = { enabled ->
                                shellScope.launch {
                                    container.userSettingsController.update(com.redcode.im.androidapp.data.usersettings.UserSettingsPatch(linkPreviewEnabled = enabled))
                                }
                            },
                        )
                    route.token == NEW_CHAT_ROUTE ->
                        V4NewChatScreen(
                            contacts = contactsUiState.contacts,
                            onlineUserIds = onlineUserIds,
                            accessToken = accessToken,
                            avatarCacheRepository = container.avatarCacheRepository,
                            onOpenContact = { contact, onFailed ->
                                contactsViewModel.openPrivateChat(contact, onFailed = onFailed) { roomId ->
                                    newChatOpen = false
                                    selectedSearchMessageId = null
                                    openChat(
                                        realtimeChats.firstOrNull { it.roomId == roomId }
                                            ?: ChatSummary(
                                                roomId = roomId,
                                                title = contact.remark?.trim()?.takeIf { it.isNotEmpty() } ?: contact.displayName,
                                                roomType = ChatRoomType.Direct,
                                                lastMessagePreview = AppText.string(R.string.chat_no_messages),
                                                avatarUrl = contact.avatarUrl,
                                                avatarObjectKey = contact.avatarObjectKey,
                                                friendUserId = contact.userId,
                                                updatedAt = Instant.now(),
                                            ),
                                    )
                                }
                            },
                            onNewGroup = {
                                newChatOpen = false
                                openCreateGroup()
                            },
                            onAddFriend = {
                                newChatOpen = false
                                openAddFriend()
                            },
                            onScan = {
                                newChatOpen = false
                                openScan(ScanOrigin.PlusMenu)
                            },
                            onBack = { newChatOpen = false },
                        )
                    route.token == CHAT_ARCHIVE_ROUTE ->
                        V4ArchivedChatsScreen(
                            viewModel = chatListViewModel,
                            accessToken = accessToken,
                            avatarCacheRepository = container.avatarCacheRepository,
                            onOpenChat = { chat ->
                                selectedSearchMessageId = null
                                openChat(chat)
                            },
                            onBack = { chatArchiveOpen = false },
                        )
                    route.token.startsWith("sticker-pack:") -> {
                        val viewModel = route.payload as? StickerPackDetailViewModel
                        if (viewModel != null) {
                            StickerPackDetailScreen(
                                viewModel = viewModel,
                                onBack = { stickerPackId = null },
                            )
                        }
                    }
                    route.token == "sticker-store" ->
                        StickerStoreScreen(
                            viewModel = stickerStoreViewModel,
                            onBack = { stickerStoreOpen = false },
                            onOpenPack = { stickerPackId = it },
                        )
                    route.token == "stickers" ->
                        MyStickersScreen(
                            viewModel = myStickersViewModel,
                            onBack = { stickersOpen = false },
                            onOpenStore = { stickerStoreOpen = true },
                            onOpenPack = { stickerPackId = it },
                        )
                    route.token == "favorites" ->
                        FavoritesScreen(
                            viewModel = favoritesViewModel,
                            chats = realtimeChats,
                            onBack = { favoritesOpen = false },
                            onOpenFavorite = { favorite ->
                                selectedSearchMessageId = favorite.messageId
                                val matching = realtimeChats.firstOrNull { it.roomId == favorite.roomId }
                                openChat(
                                    matching
                                        ?: ChatSummary(
                                            roomId = favorite.roomId,
                                            title = favorite.content.ifBlank { AppText.string(R.string.g1_favorite_message) },
                                            roomType = ChatRoomType.Group,
                                            lastMessagePreview = favorite.content,
                                            updatedAt = favorite.favoritedAt,
                                        ),
                                )
                                favoritesOpen = false
                            },
                        )
                    route.token == "global-search" ->
                        GlobalSearchScreen(
                            viewModel = globalSearchViewModel,
                            chats = realtimeChats,
                            onBack = { globalSearchOpen = false },
                            onOpenChat = { summary, messageId ->
                                selectedSearchMessageId = messageId
                                globalSearchOpen = false
                                openChat(summary)
                            },
                            onOpenConversation = { summary ->
                                selectedSearchMessageId = null
                                globalSearchOpen = false
                                openChat(summary)
                            },
                            // 联系人 / 群成员 / @用户名：在搜索页之上打开资料，返回后仍在搜索页。
                            onOpenPerson = { contact -> contactProfileRequest = contact },
                            accessToken = accessToken,
                            avatarCacheRepository = container.avatarCacheRepository,
                        )
                    route.token.startsWith("contact-report:") -> {
                        val contact = route.payload as? Contact
                        if (contact != null) {
                            ContactReportScreen(
                                contact = contact,
                                viewModel = reportViewModel,
                                accessToken = accessToken,
                                avatarCacheRepository = container.avatarCacheRepository,
                                onBack = {
                                    reportViewModel.reset()
                                    contactReportRequest = null
                                },
                            )
                        }
                    }
                    route.token.startsWith(CONTACT_PROFILE_ROUTE_PREFIX) -> {
                        val contact = route.payload as? Contact
                        if (contact != null) {
                            V4UserProfileFlow(
                                contact = contact,
                                viewModel = contactsViewModel,
                                blockedViewModel = blockedUsersViewModel,
                                accessToken = accessToken,
                                avatarCacheRepository = container.avatarCacheRepository,
                                currentUserId = currentUser.id,
                                presence = presenceByUser[contact.userId],
                                directChat = realtimeChats.firstOrNull { it.roomType == ChatRoomType.Direct && it.friendUserId == contact.userId },
                                onBack = { contactProfileRequest = null },
                                onOpenPrivateChat = { target, search ->
                                    contactsViewModel.openPrivateChat(target) { roomId ->
                                        contactProfileRequest = null
                                        globalSearchOpen = false
                                        chatActionsOpen = false
                                        selectedSearchMessageId = null
                                        openChat(
                                            realtimeChats.firstOrNull { it.roomId == roomId }
                                                ?: ChatSummary(
                                                    roomId = roomId,
                                                    title = target.displayName,
                                                    roomType = ChatRoomType.Direct,
                                                    lastMessagePreview = AppText.string(R.string.chat_no_messages),
                                                    avatarUrl = target.avatarUrl,
                                                    avatarObjectKey = target.avatarObjectKey,
                                                    friendUserId = target.userId,
                                                    updatedAt = Instant.now(),
                                                ),
                                        )
                                        if (search) chatDetailAction = ChatDetailAction.Search
                                    }
                                },
                                onToggleMute = { chat -> chatListViewModel.toggleMuted(chat) },
                                onOpenReport = { target ->
                                    reportViewModel.reset()
                                    contactReportRequest = target
                                },
                                onDeleted = {
                                    contactProfileRequest = null
                                    globalSearchOpen = false
                                    chatActionsOpen = false
                                    selectedChatRoute = null
                                    selectedSearchMessageId = null
                                    chatListViewModel.refreshNow()
                                },
                                onContactUpdated = {},
                            )
                        }
                    }
                    route.token.startsWith("chat:") -> {
                        val payload = route.payloadAs<ChatDetailRoutePayload>()
                        val entry = payload?.entryKey?.let(chatDetailEntries::claim)
                        if (payload != null && entry != null) {
                            DisposableEffect(entry.key) {
                                onDispose {
                                    chatDetailEntries.dispose(entry.key)
                                }
                            }
                            key(entry.key) {
                                ChatDetailScreen(
                                    summary = payload.summary,
                                    viewModel = entry.value,
                                    isEntryTransitionSettled = settledSubpageToken == route.token,
                                    onBack = {
                                        selectedChatRoute = null
                                        chatListViewModel.refreshNow()
                                    },
                                    initialHighlightMessageId = selectedSearchMessageId,
                                    onHighlightConsumed = { selectedSearchMessageId = null },
                                    onOpenAnnouncement = {
                                        groupsInitialPage = GroupLandingPage.Announcement
                                        groupsInitialRoomId = payload.summary.roomId
                                        groupsOpen = true
                                    },
                                    onOpenConversationDetail = {
                                        // 群聊顶栏直接进 v4 群资料（011 T029）；私聊仍为会话详情。
                                        if (payload.summary.roomType == ChatRoomType.Group) {
                                            groupsInitialPage = GroupLandingPage.Settings
                                            groupsInitialRoomId = payload.summary.roomId
                                            groupsOpen = true
                                        } else {
                                            chatActionsOpen = true
                                        }
                                    },
                                    onOpenStickers = { stickersOpen = true },
                                    pendingAction = chatDetailAction,
                                    onActionConsumed = { chatDetailAction = null },
                                    accessToken = accessToken,
                                    avatarCacheRepository = container.avatarCacheRepository,
                                    peerPresence =
                                        payload.summary
                                            .takeIf { it.roomType == ChatRoomType.Direct }
                                            ?.friendUserId
                                            ?.let(presenceByUser::get),
                                    friendContacts = contactsUiState.contacts,
                                    onOpenGroupMemberDirectChat = openGroupMemberDirectChat,
                                    otherUnreadChatCount =
                                        realtimeChats.count { it.roomId != payload.summary.roomId && it.hasUnreadMark },
                                    onlineUserIds = onlineUserIds,
                                    groupMemberCount = groupMemberCounts[payload.summary.roomId],
                                    livePeerDeleted = realtimeChats.any { it.roomId == payload.summary.roomId && it.peerDeleted },
                                    connectionBanner = connectionBanner,
                                    onDeleteChat = {
                                        // 011 T049：对方已删除你 → 删除聊天（只删自己这边），关闭会话回到列表。
                                        chatListViewModel.deleteChats(listOf(payload.summary), leaveGroups = false)
                                        selectedChatRoute = null
                                        chatListViewModel.refreshNow()
                                    },
                                )
                            }
                        }
                    }
                    route.token.startsWith("chat-actions:") -> {
                        val routeSummary = route.payload as? ChatSummary
                        val liveChat =
                            routeSummary?.let { summary ->
                                realtimeChats.firstOrNull { it.roomId == summary.roomId } ?: summary
                            }
                        if (liveChat != null) {
                            val friendId = liveChat.friendUserId.takeIf { liveChat.roomType == ChatRoomType.Direct }
                            val knownContact = contactsUiState.contacts.firstOrNull { it.userId == friendId }
                            var fetchedContact by remember(friendId) { mutableStateOf<Contact?>(null) }
                            var contactLoading by remember(friendId) { mutableStateOf(false) }
                            var contactFailed by remember(friendId) { mutableStateOf(false) }
                            var contactRetry by remember(friendId) { mutableStateOf(0) }
                            LaunchedEffect(friendId, knownContact, contactRetry) {
                                if (!friendId.isNullOrBlank() && knownContact == null) {
                                    contactLoading = true
                                    contactFailed = false
                                    try {
                                        fetchedContact = container.contactsRepository.fetchUser(friendId)
                                        contactFailed = fetchedContact == null
                                    } catch (error: kotlinx.coroutines.CancellationException) {
                                        throw error
                                    } catch (_: Exception) {
                                        fetchedContact = null
                                        contactFailed = true
                                    } finally {
                                        contactLoading = false
                                    }
                                }
                            }
                            val directContact = knownContact ?: fetchedContact
                            val detailViewModel = selectedChatRoute?.entryKey?.let(chatDetailEntries::get)
                                ?.takeIf { it.roomId == liveChat.roomId }?.value
                            val detailState = detailViewModel?.uiState?.collectAsStateWithLifecycle()?.value
                            LaunchedEffect(detailViewModel) { detailViewModel?.refreshClearHistoryPermission() }
                            ChatConversationDetailScreen(
                                summary = liveChat,
                                canClearHistory = detailState?.canClearHistory == true,
                                onBack = { chatActionsOpen = false },
                                onOpenSearch = {
                                    chatActionsOpen = false
                                    chatDetailAction = ChatDetailAction.Search
                                },
                                onOpenChatSettings = {
                                    chatActionsOpen = false
                                    chatDetailAction = ChatDetailAction.Settings
                                },
                                onClearHistory = {
                                    chatActionsOpen = false
                                    chatDetailAction = ChatDetailAction.ClearHistory
                                },
                                muted = liveChat.isMuted,
                                pinned = liveChat.isPinned,
                                onToggleMuted = { enabled ->
                                    chatListViewModel.setChatMuted(liveChat, muted = enabled)
                                },
                                onTogglePinned = { enabled ->
                                    chatListViewModel.setChatPinned(liveChat, pinned = enabled)
                                },
                                contact = directContact,
                                contactLoading = contactLoading,
                                contactFailed = contactFailed,
                                onRetryContact = { contactRetry++ },
                                onOpenContactProfile = directContact?.let { contact ->
                                    { contactProfileRequest = contact }
                                },
                                onOpenGroupSettings = {
                                    groupsInitialPage = GroupLandingPage.Settings
                                    groupsInitialRoomId = liveChat.roomId
                                    groupsOpen = true
                                },
                                onOpenAnnouncement = {
                                    groupsInitialPage = GroupLandingPage.Announcement
                                    groupsInitialRoomId = liveChat.roomId
                                    groupsOpen = true
                                },
                                currentUserId = currentUser.id,
                                accessToken = accessToken,
                                avatarCacheRepository = container.avatarCacheRepository,
                                groupMembers = groupMembers[liveChat.roomId].orEmpty(),
                                memberCount = groupMemberCounts[liveChat.roomId],
                            )
                        }
                    }
                    route.token.startsWith("groups:") -> {
                        val (initialPage, initialRoomId) =
                            route.payloadAs<Pair<GroupLandingPage, String?>>()
                                ?: (GroupLandingPage.Directory to null)
                        // 群资料里的会话操作（搜索 / 查看置顶消息 / 清空聊天记录）：关闭群资料、打开该群聊天并执行动作。
                        fun openGroupChatWithAction(room: com.redcode.im.androidapp.core.model.RoomInfo, action: ChatDetailAction) {
                            groupsInitialPage = GroupLandingPage.Directory
                            groupsInitialRoomId = null
                            groupsOpen = false
                            if (selectedChat?.roomId != room.id) {
                                selectedSearchMessageId = null
                                openChat(
                                    realtimeChats.firstOrNull { it.roomId == room.id }
                                        ?: ChatSummary(
                                            roomId = room.id,
                                            title = room.name,
                                            roomType = ChatRoomType.Group,
                                            lastMessagePreview = AppText.string(R.string.chat_no_messages),
                                            avatarUrl = room.avatarUrl,
                                            avatarObjectKey = room.avatarObjectKey,
                                            updatedAt = room.updatedAt ?: Instant.now(),
                                        ),
                                )
                            }
                            chatDetailAction = action
                        }
                        key(route.token) {
                            com.redcode.im.androidapp.feature.rooms.v4.V4GroupsScreen(
                                viewModel = groupsViewModel,
                                reportViewModel = reportViewModel,
                                inviteLinkRepository = container.groupInviteLinkRepository,
                                roomRepository = container.roomRepository,
                                currentUserId = currentUser.id,
                                accessToken = accessToken,
                                avatarCacheRepository = container.avatarCacheRepository,
                                onBack = {
                                    groupsInitialPage = GroupLandingPage.Directory
                                    groupsInitialRoomId = null
                                    groupsOpen = false
                                },
                                onOpenGroupChat = { room ->
                                    groupsInitialPage = GroupLandingPage.Directory
                                    groupsInitialRoomId = null
                                    groupsOpen = false
                                    selectedSearchMessageId = null
                                    openChat(
                                        ChatSummary(
                                            roomId = room.id,
                                            title = room.name,
                                            roomType = ChatRoomType.Group,
                                            lastMessagePreview = AppText.string(R.string.chat_no_messages),
                                            avatarUrl = room.avatarUrl,
                                            avatarObjectKey = room.avatarObjectKey,
                                            updatedAt = room.updatedAt ?: Instant.now(),
                                        ),
                                    )
                                },
                                initialPage = initialPage,
                                initialArg = initialRoomId,
                                onOpenGroupMemberDirectChat = openGroupMemberDirectChat,
                                bridge =
                                    com.redcode.im.androidapp.feature.rooms.v4.V4GroupsChatBridge(
                                        chatFor = { roomId -> realtimeChats.firstOrNull { it.roomId == roomId } },
                                        onToggleMute = { chat -> chatListViewModel.setChatMuted(chat, muted = !chat.isMuted) },
                                        onTogglePin = { chat -> chatListViewModel.setChatPinned(chat, pinned = !chat.isPinned) },
                                        onOpenChatSearch = { room -> openGroupChatWithAction(room, ChatDetailAction.Search) },
                                        onOpenPinnedMessages = { room -> openGroupChatWithAction(room, ChatDetailAction.PinnedMessages) },
                                        onClearHistory = { room -> openGroupChatWithAction(room, ChatDetailAction.ClearHistory) },
                                        serverStoresMessages = {
                                            container.settingsRepository.settings.value?.messageRuntime?.serverStorageMode == "persist"
                                        },
                                        onLeftGroup = { roomId ->
                                            groupsInitialPage = GroupLandingPage.Directory
                                            groupsInitialRoomId = null
                                            groupsOpen = false
                                            if (selectedChat?.roomId == roomId) selectedChatRoute = null
                                            chatListViewModel.refreshNow()
                                        },
                                    ),
                                onSurfaceStyleChanged = { groupsSurfaceStyle = it },
                            )
                        }
                    }
                    route.token.startsWith("settings:") -> {
                        V4SettingsScreen(
                            settingsViewModel = settingsViewModel,
                            chatSettingsViewModel = chatSettingsViewModel,
                            userSettings = container.userSettingsController,
                            services = container.v4SettingsServices,
                            folderData = v4FolderData,
                            deviceCount = v4DeviceCount,
                            blockedCount = v4BlockedCount,
                            appearanceSummary = appString(V4Theme.appearance.themeMode.labelRes),
                            onOpenAppearance = { appearanceOpen = true },
                            onOpenFavorites = { favoritesOpen = true },
                            onOpenMyStickers = { stickersOpen = true },
                            onLogout = authViewModel::logout,
                            accountPage = v4AccountPage,
                            initialAccountPage = (route.payload as? SettingsPage).toV4AccountPage(),
                            onExit = {
                                settingsInitialPage = SettingsPage.Root
                                settingsOpen = false
                            },
                        )
                    }
                    route.token == "profile" ->
                        ProfileScreen(
                            viewModel = profileViewModel,
                            accessToken = accessToken,
                            avatarCacheRepository = container.avatarCacheRepository,
                            onBack = { profileOpen = false },
                        )
                    route.token == "my-qr-code" ->
                        UserQrCodeScreen(
                            currentUser = currentUser,
                            accessToken = accessToken,
                            avatarCacheRepository = container.avatarCacheRepository,
                            onBack = { myQrCodeOpen = false },
                            userQrRepository = container.userQrRepository,
                            qrTokenUpdates = container.qrTokenUpdates,
                        )
                    route.token.startsWith("scan-user:") -> {
                        val scannedUser = route.payload as? ScannedUser
                        if (scannedUser != null) {
                            ContactProfileScreen(
                                contact = scannedUser.contact,
                                viewModel = contactsViewModel,
                                accessToken = accessToken,
                                avatarCacheRepository = container.avatarCacheRepository,
                                onBack = {
                                    scannedUserRoute = null
                                    scanViewModel.reset()
                                },
                                onOpenPrivateChat = {
                                    contactsViewModel.openPrivateChat(scannedUser.contact) { roomId ->
                                        scannedUserRoute = null
                                        scanOrigin = null
                                        openChat(
                                            ChatSummary(
                                                roomId = roomId,
                                                title = scannedUser.contact.displayName,
                                                roomType = ChatRoomType.Direct,
                                                lastMessagePreview = AppText.string(R.string.chat_no_messages),
                                                avatarUrl = scannedUser.contact.avatarUrl,
                                                avatarObjectKey = scannedUser.contact.avatarObjectKey,
                                                friendUserId = scannedUser.contact.userId,
                                                updatedAt = Instant.now(),
                                            ),
                                        )
                                    }
                                },
                                onOpenReport = {
                                    reportViewModel.reset()
                                    contactReportRequest = scannedUser.contact
                                },
                                onDeleted = {},
                                onContactUpdated = {},
                                isFriend = scannedUser.isFriend,
                                isSendingFriendRequest = scanUiState.isSendingFriendRequest,
                                friendRequestSent = scanUiState.friendRequestSent,
                                friendRequestError = scanUiState.friendRequestError,
                                onSendFriendRequest = scanViewModel::sendFriendRequest,
                                currentUserId = currentUser.id,
                            )
                        }
                    }
                    route.token.startsWith("scan:") ->
                        ScanScreen(
                            viewModel = scanViewModel,
                            onBack = {
                                scanViewModel.reset()
                                scanOrigin = null
                            },
                            onOpenQrConfirm = { qrId ->
                                qrLoginQrId = qrId
                            },
                            onOpenUserProfile = { scannedUser ->
                                scannedUserRoute = scannedUser
                            },
                            onOpenGroupInvite = openGroupInvite,
                            onOpenMyQr = {
                                scanViewModel.reset()
                                scanOrigin = null
                                myQrCodeOpen = true
                            },
                        )
                    route.token.startsWith("scan-qr-confirm:") ->
                        (route.payload as? String)?.let { qrId ->
                            QrLoginConfirmScreen(
                                viewModel =
                                    rememberOwnedViewModel(qrId) {
                                        QrLoginConfirmViewModel(
                                            qrRepository = container.qrRepository,
                                            qrId = qrId,
                                        )
                                },
                                onBack = {
                                    qrLoginQrId = null
                                    scanViewModel.reset()
                                },
                            )
                        } ?: Unit
                    else -> Unit
                }
            }
                }
        }
        }
        V4PlusMenu(
            visible = plusMenuOpen && tabRootVisible && selectedTab == MainTab.Chats,
            onDismiss = { plusMenuOpen = false },
            onAction = onPlusMenuAction,
            glassState = glassState,
        )
    }
}

@Composable
private fun MainTabPane(
    active: Boolean,
    index: Int,
    position: V4FollowPositionState,
    content: @Composable () -> Unit,
) {
    // 四个主 Tab 页始终保活（不重复加载）；位置只在绘制阶段读：落在 [当前页, 相邻页] 范围内才画出来，
    // 其余隐藏。每页按 (页号 - 位置) 个页宽平移，所以停在一半时当前页与相邻页各露一半。
    val shown by remember(index) { derivedStateOf { index in v4VisiblePages(position.value, MainTab.entries.size) } }
    Box(
        modifier =
            Modifier
                .fillMaxSize()
                .zIndex(if (active) 1f else 0f)
                .graphicsLayer {
                    alpha = if (shown) 1f else 0f
                    translationX = (index - position.value) * size.width
                }
                .semantics { if (!active) hideFromAccessibility() },
    ) {
        content()
    }
}

/** 从“我的”直达的设置子页映射到 v4 设置栈的落点。 */
internal fun SettingsPage?.toV4AccountPage(): V4StAccountPage? =
    when (this) {
        null, SettingsPage.Root, SettingsPage.Chat, SettingsPage.Language -> null
        SettingsPage.Account -> V4StAccountPage.Account
        SettingsPage.LoginDevices -> V4StAccountPage.LoginDevices
        SettingsPage.LoginHistory -> V4StAccountPage.LoginHistory
        SettingsPage.BlockedUsers -> V4StAccountPage.BlockedUsers
        SettingsPage.E2eeDevices -> V4StAccountPage.E2eeDevices
        SettingsPage.Password -> V4StAccountPage.Password
        SettingsPage.Deactivate -> V4StAccountPage.Deactivate
        SettingsPage.Feedback -> V4StAccountPage.Feedback
        SettingsPage.Version -> V4StAccountPage.Version
    }

/** v4 设置栈里的账号类子页（011 T030 第 7 项：v4 外观，复用现有 ViewModel）。 */
@Composable
internal fun V4SettingsAccountPages(
    page: V4StAccountPage,
    open: (V4StAccountPage) -> Unit,
    back: () -> Unit,
    currentUser: AuthUser,
    accessToken: String,
    avatarCacheRepository: com.redcode.im.androidapp.data.media.AvatarCacheRepository?,
    authViewModel: AuthViewModel,
    settingsViewModel: SettingsViewModel,
    passwordViewModel: PasswordViewModel,
    feedbackViewModel: FeedbackViewModel,
    versionViewModel: VersionViewModel,
    deactivateViewModel: DeactivateViewModel,
    loginDevicesViewModel: LoginDevicesViewModel,
    loginHistoryViewModel: LoginHistoryViewModel,
    blockedUsersViewModel: BlockedUsersViewModel,
    e2eeDeviceViewModel: com.redcode.im.androidapp.feature.settings.E2eeDeviceManagementViewModel?,
) {
    val e2ee = e2eeDeviceViewModel?.uiState?.collectAsStateWithLifecycle()?.value
    LaunchedEffect(e2eeDeviceViewModel, page) {
        if (page == V4StAccountPage.Account) e2eeDeviceViewModel?.refresh()
        if (page == V4StAccountPage.BlockedUsers) blockedUsersViewModel.refresh()
        if (page == V4StAccountPage.LoginDevices) loginDevicesViewModel.refresh()
    }
    when (page) {
        V4StAccountPage.Account ->
            com.redcode.im.androidapp.feature.settings.v4.V4AccountSecurityPage(
                currentUser = currentUser,
                showE2eeDevices = e2ee?.isE2eeRuntime == true,
                e2eeDeviceSummary = if (e2ee != null) com.redcode.im.androidapp.feature.settings.v4.v4AcctE2eeSummary(e2ee).text() else "",
                onBack = back,
                onOpenLoginDevices = { open(V4StAccountPage.LoginDevices) },
                onOpenE2eeDevices = { open(V4StAccountPage.E2eeDevices) },
                onOpenLoginHistory = { open(V4StAccountPage.LoginHistory) },
                onOpenPassword = { open(V4StAccountPage.Password) },
                onOpenBlockedUsers = { open(V4StAccountPage.BlockedUsers) },
                onOpenDeactivate = { open(V4StAccountPage.Deactivate) },
            )
        V4StAccountPage.LoginDevices ->
            com.redcode.im.androidapp.feature.settings.v4.V4LoginDevicesPage(
                viewModel = loginDevicesViewModel,
                onBack = back,
                onOpenLoginHistory = { open(V4StAccountPage.LoginHistory) },
            )
        V4StAccountPage.LoginHistory ->
            com.redcode.im.androidapp.feature.settings.v4.V4LoginHistoryPage(
                viewModel = loginHistoryViewModel,
                onBack = back,
                onOpenPassword = { open(V4StAccountPage.Password) },
            )
        V4StAccountPage.BlockedUsers ->
            com.redcode.im.androidapp.feature.contacts.v4.V4BlockedScreen(
                viewModel = blockedUsersViewModel,
                accessToken = accessToken,
                avatarCacheRepository = avatarCacheRepository,
                onBack = back,
                onOpenProfile = {},
            )
        V4StAccountPage.E2eeDevices ->
            com.redcode.im.androidapp.feature.settings.v4.V4E2eeDevicesPage(uiState = e2ee, viewModel = e2eeDeviceViewModel, onBack = back)
        V4StAccountPage.Password ->
            com.redcode.im.androidapp.feature.settings.v4.V4PasswordPage(viewModel = passwordViewModel, onBack = back)
        V4StAccountPage.Deactivate ->
            com.redcode.im.androidapp.feature.settings.v4.V4DeactivatePage(viewModel = deactivateViewModel, onBack = back, onComplete = authViewModel::logout)
        V4StAccountPage.Feedback ->
            com.redcode.im.androidapp.feature.settings.v4.V4FeedbackPage(viewModel = feedbackViewModel, onBack = back)
        V4StAccountPage.Version ->
            com.redcode.im.androidapp.feature.settings.v4.V4VersionPage(
                viewModel = versionViewModel,
                onBack = back,
                onOpenUserAgreement = { settingsViewModel.loadDocument(SettingsDocumentKind.UserAgreement) },
                onOpenPrivacyPolicy = { settingsViewModel.loadDocument(SettingsDocumentKind.PrivacyPolicy) },
            )
    }
}

enum class SettingsPage {
    Root,
    Account,
    LoginDevices,
    LoginHistory,
    BlockedUsers,
    E2eeDevices,
    Password,
    Deactivate,
    Feedback,
    Version,
    Chat,
    Language,
}

/** 权限被拒后的页内提示（011 T031 起为 v4 外观；系统不再弹框时先进入 v4 权限引导页）。 */
@Composable
fun PermissionRecoveryBanner(
    prompt: PermissionRecoveryPrompt,
    testTagPrefix: String,
    onAction: () -> Unit,
    onDismiss: () -> Unit,
    kind: com.redcode.im.androidapp.feature.system.V4PermissionKind = com.redcode.im.androidapp.feature.system.V4PermissionKind.Microphone,
) {
    com.redcode.im.androidapp.feature.system.V4PermissionRecoveryBanner(
        prompt = prompt,
        kind = kind,
        testTagPrefix = testTagPrefix,
        onAction = onAction,
        onDismiss = onDismiss,
    )
}

/** 贴纸相关子页的栈深度。 */
internal data class StickerRouteDepths(val stickers: Int, val store: Int, val pack: Int)

/**
 * 贴纸子页（我的贴纸 → 商店 → 贴纸包详情）叠在打开它的页面之上：从设置或聊天页（输入框贴纸面板“添加贴纸”）
 * 进入时比父页深一级。深度相同会被子页栈当成“同级换页”，把聊天页移出组合并释放聊天页实例，
 * 返回时聊天页一片空白（011 T032 O2 复验时发现）。
 */
internal fun stickerRouteDepths(parentOpen: Boolean, stickersOpen: Boolean, storeOpen: Boolean): StickerRouteDepths {
    val base = if (parentOpen) 1 else 0
    val stickers = base + 1
    val store = if (stickersOpen) stickers + 1 else base + 1
    val pack = if (storeOpen) store + 1 else if (stickersOpen) stickers + 1 else base + 1
    return StickerRouteDepths(stickers = stickers, store = store, pack = pack)
}
