package com.redcode.im.androidapp.di

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.auth.AuthRepository
import com.redcode.im.androidapp.data.auth.AuthSessionStore
import com.redcode.im.androidapp.data.auth.HttpAuthRemoteDataSource
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.data.auth.InMemoryAuthSessionStore
import com.redcode.im.androidapp.data.auth.RemoteAuthRepository
import com.redcode.im.androidapp.data.blocked.BlockedRepository
import com.redcode.im.androidapp.data.blocked.HttpBlockedRemoteDataSource
import com.redcode.im.androidapp.data.blocked.InMemoryBlockedRepository
import com.redcode.im.androidapp.data.blocked.RemoteBlockedRepository
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.HttpChatRemoteDataSource
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.chat.RemoteChatRepository
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.data.contacts.HttpFriendRemoteDataSource
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.contacts.RemoteContactsRepository
import com.redcode.im.androidapp.data.emoji.EmojiRepository
import com.redcode.im.androidapp.data.emoji.HttpEmojiRemoteDataSource
import com.redcode.im.androidapp.data.emoji.InMemoryEmojiRepository
import com.redcode.im.androidapp.data.emoji.RemoteEmojiRepository
import com.redcode.im.androidapp.data.feedback.FeedbackRepository
import com.redcode.im.androidapp.data.feedback.HttpFeedbackRemoteDataSource
import com.redcode.im.androidapp.data.feedback.InMemoryFeedbackRepository
import com.redcode.im.androidapp.data.feedback.RemoteFeedbackRepository
import com.redcode.im.androidapp.data.media.FileResourceCache
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.data.media.HttpAvatarRemoteDataSource
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.data.preferences.UserPreferenceStore
import com.redcode.im.androidapp.data.reports.HttpReportRemoteDataSource
import com.redcode.im.androidapp.data.reports.InMemoryReportRepository
import com.redcode.im.androidapp.data.reports.RemoteReportRepository
import com.redcode.im.androidapp.data.reports.ReportRepository
import com.redcode.im.androidapp.data.rooms.HttpRoomRemoteDataSource
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.rooms.E2eeAwareRoomRepository
import com.redcode.im.androidapp.data.rooms.RemoteRoomRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.data.qr.HttpQRRemoteDataSource
import com.redcode.im.androidapp.data.qr.InMemoryQRRepository
import com.redcode.im.androidapp.data.qr.QRRepository
import com.redcode.im.androidapp.data.qr.RemoteQRRepository
import com.redcode.im.androidapp.data.settings.GeneralSettingsCacheStore
import com.redcode.im.androidapp.data.settings.InMemoryGeneralSettingsCacheStore
import com.redcode.im.androidapp.data.settings.InMemorySettingsRepository
import com.redcode.im.androidapp.data.settings.RemoteSettingsRepository
import com.redcode.im.androidapp.data.settings.SettingsRepository
import com.redcode.im.androidapp.data.translation.HttpTranslationRemoteDataSource
import com.redcode.im.androidapp.data.translation.RemoteTranslationRepository
import com.redcode.im.androidapp.data.translation.TranslationRepository
import com.redcode.im.androidapp.data.uploads.HttpUploadPolicyRemoteDataSource
import com.redcode.im.androidapp.data.uploads.InMemoryUploadPolicyRepository
import com.redcode.im.androidapp.data.uploads.RemoteUploadPolicyRepository
import com.redcode.im.androidapp.data.uploads.UploadPolicyRepository
import com.redcode.im.androidapp.data.version.HttpVersionRemoteDataSource
import com.redcode.im.androidapp.data.version.InMemoryVersionRepository
import com.redcode.im.androidapp.data.version.RemoteVersionRepository
import com.redcode.im.androidapp.data.version.VersionRepository
import com.redcode.im.androidapp.e2ee.E2eeCommandClient
import com.redcode.im.androidapp.e2ee.E2eeCommandSessionCore
import com.redcode.im.androidapp.e2ee.E2eeDeviceLifecycle
import com.redcode.im.androidapp.e2ee.E2eeDeviceManager
import com.redcode.im.androidapp.e2ee.E2eeDirectMessageCoordinator
import com.redcode.im.androidapp.e2ee.E2eeIncomingMessageResolver
import com.redcode.im.androidapp.e2ee.E2eeAttachmentMessageRouter
import com.redcode.im.androidapp.e2ee.E2eeOutgoingTextRouter
import com.redcode.im.androidapp.e2ee.E2eeSecureStateStore
import com.redcode.im.androidapp.e2ee.E2eeSessionLifecycle
import com.redcode.im.androidapp.e2ee.E2eeRoomEventCoordinator
import com.redcode.im.androidapp.e2ee.E2eeRoomEventHandling
import com.redcode.im.androidapp.e2ee.PlaintextE2eeRoomEventHandler
import com.redcode.im.androidapp.e2ee.HttpE2eeMlsApi
import com.redcode.im.androidapp.e2ee.IncomingChatMessageResolver
import com.redcode.im.androidapp.e2ee.OutgoingTextMessageRouter
import com.redcode.im.androidapp.e2ee.PlaintextIncomingMessageResolver
import com.redcode.im.androidapp.e2ee.PlaintextOutgoingTextMessageRouter
import com.redcode.im.androidapp.e2ee.AttachmentMessageRouter
import com.redcode.im.androidapp.e2ee.PlaintextAttachmentMessageRouter
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.persistence.CachedRemoteRoomRepository
import com.redcode.im.androidapp.persistence.CachedRemoteChatRepository
import com.redcode.im.androidapp.persistence.CachedRemoteContactsRepository
import com.redcode.im.androidapp.persistence.RoomChatRepository
import com.redcode.im.androidapp.persistence.RoomContactsRepository
import com.redcode.im.androidapp.persistence.RoomGroupRepository
import com.redcode.im.androidapp.realtime.RedCodeWebSocketClient
import com.redcode.im.androidapp.realtime.RealtimeEventProcessor
import com.redcode.im.androidapp.realtime.RoomRealtimeChatCache
import com.redcode.im.androidapp.feature.notifications.AppNotificationDispatcher
import com.redcode.im.androidapp.feature.notifications.InMemoryNotificationDispatcher
import com.redcode.im.androidapp.feature.settings.E2eeDeviceManagementViewModel
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import com.redcode.im.androidapp.core.model.friendRemarkMap

class AppContainer(
    val environment: RedCodeEnvironment,
    useRemoteAuth: Boolean = false,
    useRemoteSettings: Boolean = useRemoteAuth,
    useRemoteChat: Boolean = useRemoteAuth,
    useRemoteContacts: Boolean = useRemoteAuth,
    useRemoteRooms: Boolean = useRemoteAuth,
    useRemoteFeedback: Boolean = useRemoteAuth,
    useRemoteVersion: Boolean = useRemoteAuth,
    useRemoteReports: Boolean = useRemoteAuth,
    useRemoteQR: Boolean = useRemoteAuth,
    useRemoteUploadPolicy: Boolean = useRemoteAuth,
    updateRuntime: com.redcode.im.androidapp.update.UpdateRuntime? = null,
    authRepositoryOverride: AuthRepository? = null,
    authSessionStore: AuthSessionStore = InMemoryAuthSessionStore(),
    uploadPolicyRepositoryOverride: UploadPolicyRepository? = null,
    notificationDispatcherOverride: AppNotificationDispatcher? = null,
    webSocketClientOverride: RedCodeWebSocketClient? = null,
    /** 进程前后台（在线状态上报与轮询门控）；默认取 Application 安装的进程级监视器。 */
    val appForeground: kotlinx.coroutines.flow.StateFlow<Boolean> =
        com.redcode.im.androidapp.core.lifecycle.ProcessForegroundMonitor.process.foreground,
    /** 默认网络恢复/切换触发（实时连接立即重连）；默认取 Application 安装的进程级监听。 */
    private val networkReconnectTriggers: kotlinx.coroutines.flow.Flow<com.redcode.im.androidapp.realtime.WebSocketReconnectTrigger> =
        com.redcode.im.androidapp.realtime.RealtimeNetworkMonitor.triggers,
    val pushRegistrar: com.redcode.im.androidapp.data.push.PushTokenRegistrar? = null,
    private val localChatRepository: RoomChatRepository? = null,
    private val localContactsRepository: RoomContactsRepository? = null,
    private val localRoomRepository: RoomGroupRepository? = null,
    val attachmentFileCache: FileResourceCache? = null,
    val avatarFileCache: FileResourceCache? = null,
    val emojiFileCache: FileResourceCache? = null,
    private val pastedAttachmentDirectory: java.io.File? = null,
    private val asrModelsDirectory: java.io.File? = null,
    private val legacyAsrModelsDirectory: java.io.File? = null,
    private val asrTranscriptCacheFile: java.io.File? = null,
    e2eeSecureStateStore: E2eeSecureStateStore? = null,
    e2eeDeviceLabel: String = "Android",
    e2eeSessionLifecycleOverride: E2eeSessionLifecycle? = null,
    chatRepositoryOverride: ChatRepository? = null,
    val userPreferenceStore: UserPreferenceStore = InMemoryUserPreferenceStore(),
    /** 会话输入草稿（按账号 + 会话落盘；退出登录清空）。 */
    val chatDraftStore: com.redcode.im.androidapp.data.chat.ChatDraftStore =
        com.redcode.im.androidapp.data.chat.InMemoryChatDraftStore(),
    generalSettingsCacheStore: GeneralSettingsCacheStore = InMemoryGeneralSettingsCacheStore(),
    entitlementsCacheStore: com.redcode.im.androidapp.data.entitlements.EntitlementsCacheStore =
        com.redcode.im.androidapp.data.entitlements.InMemoryEntitlementsCacheStore(),
    val authRepository: AuthRepository =
        authRepositoryOverride
            ?: if (useRemoteAuth) {
                RemoteAuthRepository.http(
                    environment,
                    authSessionStore,
                    deviceName = listOfNotNull(android.os.Build.MANUFACTURER, android.os.Build.MODEL)
                        .map(String::trim)
                        .filter { it.isNotBlank() && !it.equals("unknown", ignoreCase = true) }
                        .distinct()
                        .joinToString(" ")
                        .takeIf(String::isNotBlank),
                    platform = "android",
                )
            } else {
                InMemoryAuthRepository()
            },
    private val authenticatedApiClient: APIClient = APIClient(environment, refreshAccessToken = { token, deletedHint -> authRepository.refreshAccessToken(token, deletedHint) }),
    val notificationDispatcher: AppNotificationDispatcher =
        notificationDispatcherOverride ?: InMemoryNotificationDispatcher(),
    roomRepositoryOverride: RoomRepository? = null,
    contactsRepositoryOverride: ContactsRepository? = null,
    val settingsRepository: SettingsRepository =
        if (useRemoteSettings) {
            RemoteSettingsRepository(authenticatedApiClient, generalSettingsCacheStore)
        } else {
            InMemorySettingsRepository()
        },
    val feedbackRepository: FeedbackRepository =
        if (useRemoteFeedback) {
            RemoteFeedbackRepository(
                remoteDataSource = HttpFeedbackRemoteDataSource(authenticatedApiClient),
                session = authRepository.session,
            )
        } else {
            InMemoryFeedbackRepository()
        },
    val reportRepository: ReportRepository =
        if (useRemoteReports) {
            RemoteReportRepository(
                remoteDataSource = HttpReportRemoteDataSource(authenticatedApiClient),
                session = authRepository.session,
            )
        } else {
            InMemoryReportRepository()
        },
    val versionRepository: VersionRepository =
        if (useRemoteVersion) {
            RemoteVersionRepository(
                HttpVersionRemoteDataSource(
                    authenticatedApiClient,
                    updateRuntime?.distribution?.versionChannel ?: com.redcode.im.androidapp.data.version.VersionAPIEndpoint.DEFAULT_CHANNEL,
                ),
            )
        } else {
            InMemoryVersionRepository()
        },
    val uploadPolicyRepository: UploadPolicyRepository =
        uploadPolicyRepositoryOverride
            ?: if (useRemoteUploadPolicy) {
                RemoteUploadPolicyRepository(
                    remoteDataSource = HttpUploadPolicyRemoteDataSource(authenticatedApiClient) { authRepository.session.value?.tokens?.accessToken },
                )
            } else {
                InMemoryUploadPolicyRepository()
            },
    val blockedRepository: BlockedRepository =
        if (useRemoteAuth) {
            RemoteBlockedRepository(
                remoteDataSource = HttpBlockedRemoteDataSource(authenticatedApiClient),
                sessionStore = authSessionStore,
            )
        } else {
            InMemoryBlockedRepository()
        },
    val emojiRepository: EmojiRepository =
        if (useRemoteChat && emojiFileCache != null) {
            RemoteEmojiRepository(
                remoteDataSource = HttpEmojiRemoteDataSource(authenticatedApiClient),
                session = authRepository.session,
                cache = emojiFileCache,
            )
        } else {
            InMemoryEmojiRepository()
        },
    /** 011 FR-022：链接预览（封面缓存与附件共用缓存目录，key 前缀 `link_previews/`）。 */
    val linkPreviewRepository: com.redcode.im.androidapp.data.linkpreview.LinkPreviewRepository =
        if (useRemoteChat) {
            com.redcode.im.androidapp.data.linkpreview.HttpLinkPreviewRepository(
                apiClient = authenticatedApiClient,
                session = authRepository.session,
                cache = attachmentFileCache,
            )
        } else {
            com.redcode.im.androidapp.data.linkpreview.UnavailableLinkPreviewRepository
        },
    /** 011 FR-027：群邀请链接（v4 新接口；v3 服务端 404/405 时由界面降级隐藏入口）。 */
    val groupInviteLinkRepository: com.redcode.im.androidapp.data.rooms.GroupInviteLinkRepository =
        if (useRemoteChat) {
            com.redcode.im.androidapp.data.rooms.HttpGroupInviteLinkRepository(
                apiClient = authenticatedApiClient,
                session = authRepository.session,
            )
        } else {
            com.redcode.im.androidapp.data.rooms.UnavailableGroupInviteLinkRepository
        },
    val qrRepository: QRRepository =
        if (useRemoteQR) {
            RemoteQRRepository(
                remoteDataSource = HttpQRRemoteDataSource(authenticatedApiClient),
                session = authRepository.session,
            )
        } else {
            InMemoryQRRepository()
        },
    val avatarCacheRepository: AvatarCacheRepository? =
        avatarFileCache?.let { cache ->
            AvatarCacheRepository(
                remoteDataSource = HttpAvatarRemoteDataSource(authenticatedApiClient),
                cache = cache,
            )
        },
    val webSocketClient: RedCodeWebSocketClient? =
        webSocketClientOverride
            ?: if (useRemoteChat) {
                com.redcode.im.androidapp.realtime.RealtimeAuthBridge(authRepository).let { bridge ->
                    val bridgeScope =
                        kotlinx.coroutines.CoroutineScope(kotlinx.coroutines.SupervisorJob() + kotlinx.coroutines.Dispatchers.Default)
                    RedCodeWebSocketClient(
                        environment,
                        heartbeatTimeoutMillis = RedCodeWebSocketClient.DEFAULT_HEARTBEAT_TIMEOUT_MILLIS,
                        tokenRefresher = bridge::refresh,
                        onAuthenticationHalted = { token -> bridgeScope.launch { bridge.endSessionIfCurrent(token) } },
                    )
                }
            } else {
                null
            },
) {
    /** 自动更新控制器：登录前后共用（版本接口公开）；未提供 [updateRuntime] 或未启用远端版本时永远“已是最新”。 */
    val updateController: com.redcode.im.androidapp.update.UpdateController =
        run {
            val scope = kotlinx.coroutines.CoroutineScope(kotlinx.coroutines.SupervisorJob() + kotlinx.coroutines.Dispatchers.Default)
            if (updateRuntime != null && useRemoteVersion) {
                com.redcode.im.androidapp.update.UpdateController(
                    scope = scope,
                    source =
                        com.redcode.im.androidapp.update.RepositoryUpdateSource(
                            HttpVersionRemoteDataSource(authenticatedApiClient, updateRuntime.distribution.versionChannel),
                            updateRuntime.versionName,
                        ),
                    downloader = updateRuntime.downloader,
                    installer = updateRuntime.installer,
                    files = updateRuntime.files,
                    preferences = updateRuntime.preferences,
                    currentVersionCode = updateRuntime.versionCode,
                    currentVersionName = updateRuntime.versionName,
                    upgradeSignal = com.redcode.im.androidapp.network.ClientUpgradeSignal.shared,
                    distribution = updateRuntime.distribution,
                    storeLauncher = updateRuntime.storeLauncher,
                )
            } else {
                com.redcode.im.androidapp.update.UpdateController.disabled(scope)
            }
        }

    val contactsRepository: ContactsRepository =
        contactsRepositoryOverride
            ?: if (useRemoteContacts && localContactsRepository != null) {
                CachedRemoteContactsRepository(
                    remoteDataSource = HttpFriendRemoteDataSource(authenticatedApiClient),
                    session = authRepository.session,
                    localRepository = localContactsRepository,
                    retryScope = kotlinx.coroutines.CoroutineScope(kotlinx.coroutines.SupervisorJob() + kotlinx.coroutines.Dispatchers.Default),
                )
            } else if (useRemoteContacts) {
                RemoteContactsRepository(
                    remoteDataSource = HttpFriendRemoteDataSource(authenticatedApiClient),
                    session = authRepository.session,
                )
            } else {
                InMemoryContactsRepository()
            }

    private val e2eeGraph =
        e2eeSecureStateStore?.let { secureState ->
            val api = HttpE2eeMlsApi(authenticatedApiClient)
            val command = E2eeCommandClient()
            val deviceLifecycle = E2eeDeviceLifecycle(secureState, api, command)
            E2eeGraph(
                sessionLifecycle =
                    e2eeSessionLifecycleOverride
                        ?: E2eeSessionLifecycle(settingsRepository, deviceLifecycle, secureState, e2eeDeviceLabel),
                coordinator = E2eeDirectMessageCoordinator(secureState, deviceLifecycle, api, E2eeCommandSessionCore(command)),
                deviceManager = E2eeDeviceManager(secureState, api),
            )
        }

    private val incomingMessageResolver: IncomingChatMessageResolver =
        e2eeGraph?.let { graph ->
            E2eeIncomingMessageResolver(
                session = authRepository.session,
                e2eeStatus = graph.sessionLifecycle.status,
                decryptor = graph.coordinator,
                deviceLabel = e2eeDeviceLabel,
            )
        } ?: PlaintextIncomingMessageResolver

    private val outgoingTextRouter: OutgoingTextMessageRouter =
        e2eeGraph?.let { graph ->
            E2eeOutgoingTextRouter(
                session = authRepository.session,
                e2eeStatus = graph.sessionLifecycle.status,
                sender = graph.coordinator,
                deviceLabel = e2eeDeviceLabel,
            )
        } ?: PlaintextOutgoingTextMessageRouter

    private val attachmentMessageRouter: AttachmentMessageRouter =
        e2eeGraph?.let { graph ->
            E2eeAttachmentMessageRouter(
                session = authRepository.session,
                e2eeStatus = graph.sessionLifecycle.status,
                coordinator = graph.coordinator,
                deviceLabel = e2eeDeviceLabel,
            )
        } ?: PlaintextAttachmentMessageRouter

    private val e2eeRoomEvents: E2eeRoomEventHandling =
        e2eeGraph?.let { graph ->
            E2eeRoomEventCoordinator(
                session = authRepository.session,
                status = graph.sessionLifecycle.status,
                coordinator = graph.coordinator,
            )
        } ?: PlaintextE2eeRoomEventHandler

    private val baseRoomRepository: RoomRepository =
        roomRepositoryOverride
            ?: if (useRemoteRooms && localRoomRepository != null) {
                CachedRemoteRoomRepository(
                    remoteDataSource = HttpRoomRemoteDataSource(authenticatedApiClient),
                    session = authRepository.session,
                    localRepository = localRoomRepository,
                )
            } else if (useRemoteRooms) {
                RemoteRoomRepository(
                    remoteDataSource = HttpRoomRemoteDataSource(authenticatedApiClient),
                    session = authRepository.session,
                )
            } else {
                InMemoryRoomRepository()
            }

    val roomRepository: RoomRepository =
        e2eeGraph?.let { E2eeAwareRoomRepository(baseRoomRepository, e2eeRoomEvents) }
            ?: baseRoomRepository

    private val chatRemoteDataSource = HttpChatRemoteDataSource(authenticatedApiClient)

    /** 明文附件流式上传：<=8MiB 单次 PUT，更大走服务端 multipart（3 路并发、可续传）。 */
    private val streamingAttachmentUploader =
        com.redcode.im.androidapp.data.upload.StreamingAttachmentUploader(
            chat = chatRemoteDataSource,
            multipart = chatRemoteDataSource,
            engine = com.redcode.im.androidapp.data.upload.MultipartUploadEngine(chatRemoteDataSource),
        )

    val chatRepository: ChatRepository =
        chatRepositoryOverride
            ?: if (useRemoteChat && localChatRepository != null) {
                CachedRemoteChatRepository(
                    remoteDataSource = chatRemoteDataSource,
                    streamingUploader = streamingAttachmentUploader,
                    uploadProgressHub = com.redcode.im.androidapp.data.upload.UploadProgressHub.shared,
                    session = authRepository.session,
                    localRepository = localChatRepository,
                    attachmentFileCache = attachmentFileCache,
                    incomingResolver = incomingMessageResolver,
                    outgoingRouter = outgoingTextRouter,
                    attachmentRouter = attachmentMessageRouter,
                    plaintextThumbnailMode = {
                        val runtime = settingsRepository.refreshGeneralSettings().messageRuntime.requireSupported()
                        runtime.serverStorageMode == "persist" && runtime.contentAuditMode == "plaintext"
                    },
                    deletionApi = com.redcode.im.androidapp.data.chat.HttpMessageDeletionApi(authenticatedApiClient),
                )
            } else if (useRemoteChat) {
                RemoteChatRepository(
                    remoteDataSource = chatRemoteDataSource,
                    streamingUploader = streamingAttachmentUploader,
                    uploadProgressHub = com.redcode.im.androidapp.data.upload.UploadProgressHub.shared,
                    session = authRepository.session,
                    attachmentFileCache = attachmentFileCache,
                    incomingResolver = incomingMessageResolver,
                    outgoingRouter = outgoingTextRouter,
                    attachmentRouter = attachmentMessageRouter,
                    plaintextThumbnailMode = {
                        val runtime = settingsRepository.refreshGeneralSettings().messageRuntime.requireSupported()
                        runtime.serverStorageMode == "persist" && runtime.contentAuditMode == "plaintext"
                    },
                )
            } else {
                InMemoryChatRepository()
            }

    /** 在线状态查询与缓存；仅真实后端提供，内存/离线环境为 null 即不显示在线状态。 */
    val presenceRepository: com.redcode.im.androidapp.data.presence.PresenceRepository? =
        if (useRemoteChat) {
            com.redcode.im.androidapp.data.presence.PresenceRepository(
                remoteDataSource = com.redcode.im.androidapp.data.presence.HttpPresenceRemoteDataSource(authenticatedApiClient),
                session = authRepository.session,
                appForeground = appForeground,
            )
        } else {
            null
        }

    init {
        // WebSocket 在后台仍保持连接：前后台变化转发给客户端上报 presence。
        webSocketClient?.let { client ->
            kotlinx.coroutines.CoroutineScope(kotlinx.coroutines.SupervisorJob() + kotlinx.coroutines.Dispatchers.Default).launch {
                appForeground.collect { client.setAppForeground(it) }
            }
            // 默认网络恢复/切换：连接已断开时立即重连（回到前台的立即重连在 setAppForeground 内）。
            kotlinx.coroutines.CoroutineScope(kotlinx.coroutines.SupervisorJob() + kotlinx.coroutines.Dispatchers.Default).launch {
                networkReconnectTriggers.collect { client.reconnectNow(it) }
            }
        }
        // 好友备注镜像（V23-30）：群聊发送者名、引用、搜索、通知等按 备注 > 昵称 > 账号 显示，
        // 联系人列表任何变化（刷新、改备注、删好友、退出登录清空）都同步过去。
        kotlinx.coroutines.CoroutineScope(kotlinx.coroutines.SupervisorJob() + kotlinx.coroutines.Dispatchers.Default).launch {
            contactsRepository.contacts.collect { contacts ->
                com.redcode.im.androidapp.core.model.FriendRemarks.update(contacts.friendRemarkMap())
            }
        }
    }

    val pollRepository: com.redcode.im.androidapp.data.polls.PollRepository? =
        if (useRemoteChat) com.redcode.im.androidapp.data.polls.HttpPollRepository(authenticatedApiClient, authRepository.session) else null

    /** 服务端翻译（AI 模型）；仅在真实后端下提供，内存/离线环境为 null 即不显示翻译入口。 */
    val translationRepository: TranslationRepository? =
        if (useRemoteChat) {
            RemoteTranslationRepository(HttpTranslationRemoteDataSource(authenticatedApiClient), authRepository.session)
        } else {
            null
        }

    /** 收到 `group_invitation` 事件时发出信号，主界面据此刷新「收到的群邀请」。 */
    val groupInvitationRefresh =
        kotlinx.coroutines.flow.MutableSharedFlow<Unit>(
            extraBufferCapacity = 1,
            onBufferOverflow = kotlinx.coroutines.channels.BufferOverflow.DROP_OLDEST,
        )

    /** 011 T030：用户级服务端设置（隐私 / 通知 / 已读 / 发送链接预览）；v3 服务端由控制器识别为不支持。 */
    val userSettingsController: com.redcode.im.androidapp.feature.settings.v4.V4UserSettingsController =
        com.redcode.im.androidapp.feature.settings.v4.V4UserSettingsController(
            repository =
                if (useRemoteChat) {
                    com.redcode.im.androidapp.data.usersettings.HttpUserSettingsRepository(authenticatedApiClient, authRepository.session)
                } else {
                    null
                },
            onRoomNotificationsReset = { chatRepository.refreshChats() },
        )

    /** 019 T045：`user_settings_update` 缺 019 字段时补拉设置、权益收窄后重拉会话列表。 */
    private val backgroundRefreshScope =
        kotlinx.coroutines.CoroutineScope(kotlinx.coroutines.SupervisorJob() + kotlinx.coroutines.Dispatchers.IO)

    /** 019 FR-034：隐私例外名单（手机号可见 / 手机号查找 / 拉我进群）；进入隐私页时重新读取。 */
    val privacyExceptionsController: com.redcode.im.androidapp.feature.settings.v4.V4PrivacyExceptionsController by lazy {
        com.redcode.im.androidapp.feature.settings.v4.V4PrivacyExceptionsController(
            repository =
                if (useRemoteChat) {
                    com.redcode.im.androidapp.data.usersettings.HttpPrivacyExceptionsRepository(authenticatedApiClient, authRepository.session)
                } else {
                    null
                },
            selfUserId = { authRepository.session.value?.user?.id },
        )
    }

    /** 019：设置页额外依赖（例外名单、联系人、附件缓存分类统计与清理）。 */
    val v4SettingsServices: com.redcode.im.androidapp.feature.settings.v4.V4SettingsServices by lazy {
        com.redcode.im.androidapp.feature.settings.v4.V4SettingsServices(
            privacyExceptions = privacyExceptionsController,
            contacts = contactsRepository.contacts,
            fetchUser = { id -> runCatching { contactsRepository.fetchUser(id) }.getOrNull() },
            storageBreakdown = attachmentFileCache?.let { cache -> { storageBreakdown(cache) } },
            clearStorage = { category -> clearStorageCategory(category) },
            subscription =
                com.redcode.im.androidapp.feature.settings.v4.V4SubscriptionController(
                    remote =
                        if (useRemoteChat) {
                            com.redcode.im.androidapp.data.entitlements.HttpRedeemCodeRemote(authenticatedApiClient, authRepository.session)
                        } else {
                            null
                        },
                    // 兑换中文特供版套餐后自动切简体中文：直接写同一个偏好存储（设置页语言选择的持久化路径），界面与 X-App-Lang 随之刷新。
                    currentLanguage = { userPreferenceStore.appLanguage.first() },
                    applyLanguage = { language -> userPreferenceStore.setAppLanguage(language) },
                    refreshEntitlements = { entitlementsRepository.refresh() },
                ),
        )
    }

    /** TinyASR 端侧语音转文字模型管理器与本地转写结果缓存。 */
    val tinyAsrModelManager: com.redcode.im.androidapp.feature.chat.TinyAsrModelManager? by lazy {
        asrModelsDirectory?.let { dir ->
            com.redcode.im.androidapp.feature.chat.TinyAsrModelManager(
                modelsDir = dir,
                legacySherpaDir = legacyAsrModelsDirectory,
                apiClient = authenticatedApiClient,
            )
        }
    }

    val voiceTranscriber: com.redcode.im.androidapp.feature.chat.VoiceTranscriber by lazy {
        tinyAsrModelManager?.let { manager ->
            com.redcode.im.androidapp.feature.chat.TinyAsrVoiceTranscriber(manager)
        } ?: com.redcode.im.androidapp.feature.chat.UnavailableVoiceTranscriber
    }

    val voiceTranscriptCacheStore: com.redcode.im.androidapp.feature.chat.VoiceTranscriptCacheStore by lazy {
        asrTranscriptCacheFile?.let { file ->
            com.redcode.im.androidapp.feature.chat.FileVoiceTranscriptCacheStore(file)
        } ?: com.redcode.im.androidapp.feature.chat.InMemoryVoiceTranscriptCacheStore()
    }

    /** 附件缓存按类别统计；头像、表情缓存计入“其他”，离线语音模型单独统计。 */
    private suspend fun storageBreakdown(cache: FileResourceCache): Map<com.redcode.im.androidapp.data.media.StorageCategory, Long> {
        val sizes = cache.categorySizes().toMutableMap()
        val extra = listOfNotNull(avatarFileCache, emojiFileCache).sumOf { runCatching { it.totalSize() }.getOrDefault(0L) }
        val other = com.redcode.im.androidapp.data.media.StorageCategory.Other
        sizes[other] = (sizes[other] ?: 0L) + extra
        val asrBytes = tinyAsrModelManager?.let { runCatching { it.cacheSizeBytes() }.getOrDefault(0L) } ?: 0L
        sizes[com.redcode.im.androidapp.data.media.StorageCategory.AsrModel] = asrBytes
        return sizes
    }

    private suspend fun clearStorageCategory(category: com.redcode.im.androidapp.data.media.StorageCategory) {
        if (category == com.redcode.im.androidapp.data.media.StorageCategory.AsrModel) {
            tinyAsrModelManager?.let { runCatching { it.clearCache() } }
            runCatching { voiceTranscriptCacheStore.clear() }
            return
        }
        attachmentFileCache?.clearCategory(category)
        if (category == com.redcode.im.androidapp.data.media.StorageCategory.Other) {
            listOfNotNull(avatarFileCache, emojiFileCache).forEach { runCatching { it.clear() } }
        }
    }

    /** 011 T030：会话分组管理（新建 / 编辑 / 删除 / 排序），结果合并回会话列表的分组。 */
    val chatFolderManager: com.redcode.im.androidapp.feature.settings.v4.V4ChatFolderManager by lazy {
        com.redcode.im.androidapp.feature.settings.v4.V4ChatFolderManager(
            repository =
                if (useRemoteChat) {
                    com.redcode.im.androidapp.data.chat.HttpChatFolderManagementRepository(authenticatedApiClient, authRepository.session)
                } else {
                    null
                },
            chatRepository = chatRepository,
        )
    }

    /**
     * 014 T026 / 019 FR-011：账号权益（撤回原文保留、对方清空保留、自动翻译等中文特供能力）。
     * 权益从开通变为未开通时擦除本地缓存中保留的已撤回原文（FR-012）。
     */
    val entitlementsRepository: com.redcode.im.androidapp.data.entitlements.EntitlementsRepository =
        com.redcode.im.androidapp.data.entitlements.EntitlementsRepository(
            remote =
                if (useRemoteChat) {
                    com.redcode.im.androidapp.data.entitlements.HttpEntitlementsRemote(authenticatedApiClient, authRepository.session)
                } else {
                    null
                },
            cache = entitlementsCacheStore,
            currentUserId = { authRepository.session.value?.user?.id },
            scope = kotlinx.coroutines.CoroutineScope(kotlinx.coroutines.SupervisorJob() + kotlinx.coroutines.Dispatchers.IO),
            // 019 T045：只要当前未开通任一项就幂等擦除（冷启动读缓存时也执行），连同已下载的附件文件；失败由仓库记日志并重试。
            enforceRetention = { current, narrowed ->
                val wiped = localChatRepository?.wipeUnentitledRetainedContent(current).orEmpty()
                if (wiped.isNotEmpty()) {
                    val cache = attachmentFileCache
                    if (cache != null) {
                        com.redcode.im.androidapp.persistence.retainedAttachmentCacheKeys(wiped).forEach { key -> cache.remove(key) }
                    }
                    com.redcode.im.androidapp.core.logging.AppLog.i("entitlements", "retention wiped messages=${wiped.size}")
                }
                // 服务端 `/chats` 末条对“对方清空”保留行按正常消息给出原文（T043 约定）：权益收窄或擦除了本地行后重拉会话列表，
                // 末条预览以服务端当前口径为准（离线时失败无妨，本地已按擦除结果改为占位）。
                if (narrowed || wiped.isNotEmpty()) {
                    backgroundRefreshScope.launch { runCatching { chatRepository.refreshChats() } }
                }
            },
        )

    /** 019 FR-021 / FR-030 / FR-022 / FR-023：资料页媒体分段、按会话翻译、个人简介、二维码令牌。 */
    val roomMediaRepository: com.redcode.im.androidapp.data.roommedia.RoomMediaRepository =
        if (useRemoteChat) {
            com.redcode.im.androidapp.data.roommedia.HttpRoomMediaRepository(authenticatedApiClient, authRepository.session)
        } else {
            com.redcode.im.androidapp.data.roommedia.UnavailableRoomMediaRepository
        }
    val roomTranslationPreferenceRepository: com.redcode.im.androidapp.data.roomprefs.RoomTranslationPreferenceRepository =
        if (useRemoteChat) {
            com.redcode.im.androidapp.data.roomprefs.HttpRoomTranslationPreferenceRepository(authenticatedApiClient, authRepository.session)
        } else {
            com.redcode.im.androidapp.data.roomprefs.UnavailableRoomTranslationPreferenceRepository
        }
    val profileSignatureRepository: com.redcode.im.androidapp.data.profile.ProfileSignatureRepository =
        if (useRemoteAuth) {
            com.redcode.im.androidapp.data.profile.HttpProfileSignatureRepository(authenticatedApiClient, authRepository.session)
        } else {
            com.redcode.im.androidapp.data.profile.InMemoryProfileSignatureRepository()
        }
    val userQrRepository: com.redcode.im.androidapp.data.qr.UserQrRepository? =
        if (useRemoteQR) com.redcode.im.androidapp.data.qr.HttpUserQrRepository(authenticatedApiClient, authRepository.session) else null

    /** E2EE 或 relay_only 运行时（服务端拿不到明文）：举报上下文由客户端组装，媒体分段只看本地。 */
    suspend fun isLocalOnlyMessageRuntime(): Boolean =
        runCatching {
            val runtime = settingsRepository.refreshGeneralSettingsIfStale().messageRuntime
            runtime.isE2ee || runtime.serverStorageMode == "relay_only"
        }.getOrDefault(false)

    val roomProfileServices: com.redcode.im.androidapp.feature.roomprofile.RoomProfileServices =
        com.redcode.im.androidapp.feature.roomprofile.RoomProfileServices(
            chatRepository = chatRepository,
            mediaRepository = roomMediaRepository,
            translationPreferences = roomTranslationPreferenceRepository,
            isLocalOnlyRuntime = { isLocalOnlyMessageRuntime() },
        )

    /** 019 FR-023：本人二维码令牌在其它设备被重置（WS `user_qr_token_update`），“我的二维码”页据此刷新。 */
    val qrTokenUpdates =
        kotlinx.coroutines.flow.MutableSharedFlow<kotlinx.serialization.json.JsonObject>(
            extraBufferCapacity = 4,
            onBufferOverflow = kotlinx.coroutines.channels.BufferOverflow.DROP_OLDEST,
        )

    /** 管理后台下发诊断日志上报请求信号。 */
    val diagnosticLogRequestRefresh =
        kotlinx.coroutines.flow.MutableSharedFlow<Unit>(
            extraBufferCapacity = 4,
            onBufferOverflow = kotlinx.coroutines.channels.BufferOverflow.DROP_OLDEST,
        )

    val diagnosticLogRequestRepository: com.redcode.im.androidapp.data.feedback.DiagnosticLogRequestRepository? =
        if (useRemoteFeedback) {
            com.redcode.im.androidapp.data.feedback.RemoteDiagnosticLogRequestRepository(
                apiClient = authenticatedApiClient,
                session = authRepository.session,
            )
        } else {
            null
        }

    val realtimeEventProcessor: RealtimeEventProcessor? =
        if (useRemoteChat && localChatRepository != null) {
            RealtimeEventProcessor(
                chatCache =
                    RoomRealtimeChatCache(
                        chatRepository = chatRepository,
                        localRepository = localChatRepository,
                        reconcileScope =
                            kotlinx.coroutines.CoroutineScope(kotlinx.coroutines.SupervisorJob() + kotlinx.coroutines.Dispatchers.IO),
                    ),
                contactsRepository = contactsRepository,
                currentUserIdProvider = { authRepository.session.value?.user?.id },
                incomingResolver = incomingMessageResolver,
                roomEvents = e2eeRoomEvents,
                refreshRoomMembers = { roomId -> roomRepository.refreshMembers(roomId) },
                refreshPolls = { pollRepository?.invalidate() },
                refreshGroupInvitations = { groupInvitationRefresh.tryEmit(Unit) },
                applyUserSettings = { payload ->
                    // 019 T045：事件没带 019 字段时本地不覆盖，补一次 GET 以服务端为准。
                    if (userSettingsController.applyEvent(payload)) {
                        backgroundRefreshScope.launch { runCatching { userSettingsController.load() } }
                    }
                },
                applyEntitlements = { payload -> entitlementsRepository.applyEvent(payload) },
                applyQrTokenUpdate = { payload -> qrTokenUpdates.tryEmit(payload) },
                onDiagnosticLogRequest = { diagnosticLogRequestRefresh.tryEmit(Unit) },
                onUserBanned = {
                    authRepository.endSession(com.redcode.im.androidapp.data.auth.SessionEndReason.Banned)
                },
                refreshGroupRoom = { roomId -> roomRepository.getRoom(roomId) },
                refreshGroupSettings = { roomId -> roomRepository.fetchGroupSettings(roomId) },
                peerSignals = { peerUserId -> com.redcode.im.androidapp.realtime.PeerRealtimeSignals.emitFriendshipDeleted(peerUserId) },
                typingSignals = com.redcode.im.androidapp.realtime.TypingSignals::emit,
                groupSignals = { signal ->
                    com.redcode.im.androidapp.realtime.GroupRealtimeSignals.emit(signal)
                    // 本人被移出：按服务端重读“我的群组”，打开中的群资料随房间列表更新（不再请求该群详情，服务端会拒绝）。
                    if (signal.kind == com.redcode.im.androidapp.realtime.GroupRealtimeSignal.Kind.RemovedSelf) {
                        backgroundRefreshScope.launch { runCatching { roomRepository.refreshRooms() } }
                    }
                },
            )
        } else {
            null
        }

    val e2eeSessionLifecycle: E2eeSessionLifecycle? = e2eeSessionLifecycleOverride ?: e2eeGraph?.sessionLifecycle
    val e2eeDirectMessageCoordinator: E2eeDirectMessageCoordinator? = e2eeGraph?.coordinator
    val e2eeDeviceManager: E2eeDeviceManager? = e2eeGraph?.deviceManager

    fun makeE2eeDeviceManagementViewModel(accountId: String, token: String): E2eeDeviceManagementViewModel? =
        e2eeGraph?.let { graph ->
            E2eeDeviceManagementViewModel(
                accountId = accountId,
                token = token,
                devices = graph.deviceManager,
                lifecycle = graph.sessionLifecycle,
                rooms = roomRepository,
                roomEvents = e2eeRoomEvents,
            )
        }

    suspend fun prepareE2eeSession(accountId: String, token: String) {
        e2eeSessionLifecycle?.onAuthenticated(accountId, token)
    }

    suspend fun refreshE2eeSession() {
        e2eeSessionLifecycle?.onForeground()
    }

    suspend fun clearLocalSessionState() {
        val steps: List<Pair<String, suspend () -> Unit>> =
            listOf(
                "websocket" to { webSocketClient?.disconnect() },
                "presence" to { presenceRepository?.clear() },
                "chat" to {
                    chatRepository.clearLocalState()
                    kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) {
                        pastedAttachmentDirectory?.let { directory ->
                            check(!directory.exists() || directory.deleteRecursively()) { "清理粘贴附件失败" }
                        }
                    }
                },
                "contacts" to { contactsRepository.clearLocalState() },
                "rooms" to { roomRepository.clearLocalState() },
                "mediaCaches" to { clearMediaCaches() },
                "emoji" to { emojiRepository.clearLocalState() },
                "e2ee" to { e2eeSessionLifecycle?.onLogout() },
                "chatDrafts" to { chatDraftStore.clearAll() },
                "userSettings" to { userSettingsController.clear() },
                "privacyExceptions" to { privacyExceptionsController.clear() },
                "entitlements" to { entitlementsRepository.clear() },
            )
        val failures =
            steps.mapNotNull { (name, cleanup) ->
                runCatching { cleanup() }.exceptionOrNull()?.let { name to it }
            }
        if (failures.isNotEmpty()) {
            // 记录是哪一步失败，便于排查；调用方只记日志，不会把文案展示给用户。
            failures.forEach { (name, error) ->
                runCatching { android.util.Log.w("RedCodeLogout", "本地会话清理失败：$name", error) }
            }
            throw IllegalStateException("本地会话清理部分失败：${failures.joinToString { it.first }}", failures.first().second)
        }
    }

    suspend fun mediaCacheSize(): Long =
        listOfNotNull(attachmentFileCache, avatarFileCache, emojiFileCache)
            .sumOf { cache ->
                runCatching { cache.totalSize() }.getOrDefault(0L)
            }

    suspend fun clearMediaCaches() {
        listOfNotNull(attachmentFileCache, avatarFileCache, emojiFileCache)
            .forEach { cache ->
                cache.clear()
            }
    }

    private data class E2eeGraph(
        val sessionLifecycle: E2eeSessionLifecycle,
        val coordinator: E2eeDirectMessageCoordinator,
        val deviceManager: E2eeDeviceManager,
    )
}
