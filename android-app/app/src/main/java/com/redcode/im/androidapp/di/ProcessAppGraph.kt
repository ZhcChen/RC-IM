package com.redcode.im.androidapp.di

import android.app.Application
import android.os.Build
import androidx.room.Room
import com.redcode.im.androidapp.BuildConfig
import com.redcode.im.androidapp.RedCodeApplication
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.logging.AppLog
import com.redcode.im.androidapp.data.auth.AndroidKeystoreKeyValueStore
import com.redcode.im.androidapp.data.auth.SerializedAuthSessionStore
import com.redcode.im.androidapp.data.media.FileResourceCache
import com.redcode.im.androidapp.data.preferences.DataStoreUserPreferenceStore
import com.redcode.im.androidapp.data.settings.SharedPreferencesGeneralSettingsCacheStore
import com.redcode.im.androidapp.e2ee.E2eeSecureStateStore
import com.redcode.im.androidapp.e2ee.E2eeSessionStatus
import com.redcode.im.androidapp.e2ee.KeystoreE2eeStateCipher
import com.redcode.im.androidapp.e2ee.RoomE2eeStateBlobStore
import com.redcode.im.androidapp.feature.notifications.AndroidNotificationDispatcher
import com.redcode.im.androidapp.feature.notifications.NotificationReplyBridge
import com.redcode.im.androidapp.feature.share.PendingShareStore
import com.redcode.im.androidapp.persistence.REDCODE_DATABASE_MIGRATIONS
import com.redcode.im.androidapp.persistence.RedCodeDatabase
import com.redcode.im.androidapp.persistence.RoomChatRepository
import com.redcode.im.androidapp.persistence.RoomContactsRepository
import com.redcode.im.androidapp.persistence.RoomGroupRepository
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * 进程级应用图（审查 #4）：数据库与 [AppContainer] 跟随进程而不是 Activity。
 * - 界面（MainActivity，含配置变化重建）复用同一份，不再每次 onCreate 新建一套数据库与仓库；
 * - 通知快捷回复在 Activity 已销毁、进程只剩 FCM Service 或锁屏时也能走同一发送接口（按需建立本图）。
 */
class ProcessAppGraph private constructor(
    val container: AppContainer,
    val localChatRepository: RoomChatRepository,
) {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)

    private fun watchSessionEnd() {
        scope.watchSessionEnd(container)
    }

    companion object {
        fun create(application: Application): ProcessAppGraph {
            val context = application.applicationContext
            val database =
                Room.databaseBuilder(context, RedCodeDatabase::class.java, "redcode-im.db")
                    .addMigrations(*REDCODE_DATABASE_MIGRATIONS)
                    .build()
            val localChatRepository = RoomChatRepository(database.chatDao())
            val container =
                AppContainer(
                    environment =
                        RedCodeEnvironment(
                            apiBaseUrl = BuildConfig.REDCODE_API_BASE_URL,
                            wsUrl = BuildConfig.REDCODE_WS_URL,
                        ),
                    useRemoteAuth = BuildConfig.REDCODE_USE_REMOTE_AUTH,
                    updateRuntime =
                        com.redcode.im.androidapp.update.UpdateRuntime.android(
                            context = context,
                            versionCode = BuildConfig.VERSION_CODE.toLong(),
                            versionName = BuildConfig.VERSION_NAME,
                            distribution =
                                com.redcode.im.androidapp.update.UpdateDistribution
                                    .fromBuildValue(BuildConfig.REDCODE_DISTRIBUTION),
                        ),
                    authSessionStore = SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)),
                    localChatRepository = localChatRepository,
                    localContactsRepository = RoomContactsRepository(database.contactDao()),
                    localRoomRepository = RoomGroupRepository(database.roomDao()),
                    attachmentFileCache = FileResourceCache(context.cacheDir.resolve("redcode-media/attachments")),
                    avatarFileCache = FileResourceCache(context.cacheDir.resolve("redcode-media/avatars")),
                    emojiFileCache = FileResourceCache(context.cacheDir.resolve("redcode-media/emoji")),
                    pastedAttachmentDirectory = context.noBackupFilesDir.resolve("redcode-pasted-pending"),
                    asrModelsDirectory = context.filesDir.resolve("asr-models"),
                    legacyAsrModelsDirectory = context.filesDir.resolve("models"),
                    asrTranscriptCacheFile = context.filesDir.resolve("asr-transcripts/cache.json"),
                    e2eeSecureStateStore =
                        E2eeSecureStateStore(
                            cipher = KeystoreE2eeStateCipher(),
                            blobs = RoomE2eeStateBlobStore(database.e2eeStateDao(), database.e2eeBlobDao()),
                        ),
                    e2eeDeviceLabel = "Android ${Build.MODEL}",
                    userPreferenceStore = DataStoreUserPreferenceStore(context),
                    chatDraftStore = com.redcode.im.androidapp.data.chat.DataStoreChatDraftStore(context),
                    generalSettingsCacheStore = SharedPreferencesGeneralSettingsCacheStore(context),
                    entitlementsCacheStore =
                        com.redcode.im.androidapp.data.entitlements.SharedPreferencesEntitlementsCacheStore(context),
                    pushRegistrar = (application as? RedCodeApplication)?.pushRuntime?.registrar,
                    notificationDispatcherOverride = AndroidNotificationDispatcher(context = context, isEnabledProvider = { true }),
                )
            return ProcessAppGraph(container, localChatRepository).also { it.watchSessionEnd() }
        }

        /**
         * 进程级快捷回复发送通道：按需取进程图（首次在主线程建立），等待启动恢复（避免把正在发送的消息标成中断），
         * E2EE 会话尚未准备时先准备，再走会话仓库的同一发送接口（本地消息 id 派生幂等键，重试不重复）。
         */
        fun replySender(application: RedCodeApplication): NotificationReplyBridge.Sender =
            NotificationReplyBridge.Sender { roomId, text ->
                val graph = withContext(Dispatchers.Main) { application.processGraph }
                application.startupRecovery.awaitRecovery { graph.localChatRepository.recoverInterruptedMessages() }
                val container = graph.container
                val session = container.authRepository.session.value
                if (session == null) {
                    AppLog.w("notify", "quick reply without session")
                    return@Sender false
                }
                val lifecycle = container.e2eeSessionLifecycle
                if (lifecycle != null && lifecycle.status.value == E2eeSessionStatus.SignedOut) {
                    try {
                        container.prepareE2eeSession(session.user.id, session.tokens.accessToken)
                    } catch (error: CancellationException) {
                        throw error
                    } catch (error: Exception) {
                        AppLog.w("notify", "quick reply e2ee prepare failed", error)
                    }
                }
                container.chatRepository.sendText(
                    roomId = roomId,
                    senderId = session.user.id,
                    senderName = session.user.displayName,
                    text = text,
                )
                true
            }
    }
}

/** 会话结束或换号时清理通知（纯逻辑）：之前有账号，且现在没有或换成了别的账号。 */
object SessionNotificationCleanup {
    fun shouldClear(
        previousUserId: String?,
        currentUserId: String?,
    ): Boolean = previousUserId != null && previousUserId != currentUserId
}

/**
 * 会话结束（含封禁 / 撤销 / 删号等被动退出）或换号时清掉系统通知与待发送分享（审查 #12）：
 * 旧账号的通知预览不留在通知栏，旧通知上的“回复”也不会以新账号身份发出。
 * 同时清掉刚离开账号的全部输入草稿（与 iOS 一致：未登录即清）；其他账号的草稿按键前缀隔离，不受影响。
 */
internal fun CoroutineScope.watchSessionEnd(container: AppContainer) {
    launch {
        var previous: String? = container.authRepository.session.value?.user?.id
        container.authRepository.session.collect { session ->
            val current = session?.user?.id
            if (SessionNotificationCleanup.shouldClear(previous, current)) {
                AppLog.i("notify", "session ended or switched: clearing notifications")
                runCatching { container.notificationDispatcher.clearAll() }
                PendingShareStore.clear()
            }
            val left = previous
            if (left != null && left != current) {
                runCatching { container.chatDraftStore.clearAccount(left) }
            }
            previous = current
        }
    }
}
