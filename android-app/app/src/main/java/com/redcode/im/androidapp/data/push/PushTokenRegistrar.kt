package com.redcode.im.androidapp.data.push

import com.redcode.im.androidapp.core.logging.AppLog
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withTimeoutOrNull

/** 登记/注销所需的最小会话信息。 */
data class PushSession(
    val userId: String,
    val accessToken: String,
)

enum class PushSyncResult {
    /** 构建不带推送配置（FirebaseApp 未初始化）。 */
    Unavailable,
    NoSession,
    Registered,
    AlreadyRegistered,
    Unregistered,

    /** 关闭通知且本来就没有登记。 */
    NothingToDo,
    Failed,
}

/**
 * 推送令牌登记状态机。所有失败只返回 [PushSyncResult.Failed] 并记日志，从不向调用方抛出
 * （CancellationException 除外），以免影响登录、退出等主流程。
 */
class PushTokenRegistrar(
    private val api: PushDeviceApi,
    private val tokenProvider: PushTokenProvider,
    private val store: PushStateStore,
    private val clock: () -> Long = System::currentTimeMillis,
    private val log: (String, Throwable?) -> Unit = { _, _ -> },
) {
    private val mutex = Mutex()

    /** 按“已登录且用户开启通知”的期望状态对齐服务端登记；登录成功、开关切换、回到前台时调用。 */
    suspend fun sync(session: PushSession?, notificationsEnabled: Boolean): PushSyncResult {
        if (!tokenProvider.isAvailable) return PushSyncResult.Unavailable.also { AppLog.w("push", "sync result=$it (no firebase config)") }
        if (session == null) return PushSyncResult.NoSession
        return mutex.withLock {
            store.notificationsEnabled = notificationsEnabled
            guarded("sync") {
                if (notificationsEnabled) registerCurrent(session) else unregisterRecorded(session)
            }
        }.also { AppLog.i("push", "sync result=$it notifications_enabled=$notificationsEnabled user=${session.userId}") }
    }

    /** FCM 下发了新令牌。无会话或用户已关闭通知时只丢弃旧登记，等下次登录/开启时再登记。 */
    suspend fun onNewToken(token: String, session: PushSession?): PushSyncResult {
        if (!tokenProvider.isAvailable) return PushSyncResult.Unavailable
        return mutex.withLock {
            if (session == null || !store.notificationsEnabled || token.isBlank()) {
                store.clearRegistration()
                return@withLock PushSyncResult.NoSession
            }
            guarded("onNewToken") { register(session, token) }
        }
    }

    /**
     * 退出登录前调用（必须早于清除本地会话，注销需要访问令牌）：注销服务端设备并作废 FCM 令牌。
     * 每一步独立容错且整体有超时，绝不阻塞或打断退出。
     */
    suspend fun unregisterForLogout(session: PushSession?, timeoutMillis: Long = LOGOUT_TIMEOUT_MILLIS) {
        if (!tokenProvider.isAvailable) return
        val finished =
            withTimeoutOrNull(timeoutMillis) {
                mutex.withLock {
                    if (session != null && store.registration() != null) {
                        try {
                            api.unregister(session.accessToken, store.deviceId())
                        } catch (error: CancellationException) {
                            throw error
                        } catch (error: Exception) {
                            log("退出登录：注销推送设备失败", error)
                        }
                    }
                    try {
                        tokenProvider.deleteToken()
                    } catch (error: CancellationException) {
                        throw error
                    } catch (error: Exception) {
                        log("退出登录：作废 FCM 令牌失败", error)
                    }
                    store.clearRegistration()
                    true
                }
            }
        AppLog.i("push", "logout unregister finished=${finished != null}")
        if (finished == null) {
            log("退出登录：推送注销超时，已跳过", null)
            store.clearRegistration()
        }
    }

    private suspend fun registerCurrent(session: PushSession): PushSyncResult {
        val token =
            tokenProvider.fetchToken() ?: run {
                AppLog.w("push", "fcm token unavailable (fetch returned empty)")
                return PushSyncResult.Failed
            }
        // 只记长度，不记令牌本身。
        AppLog.i("push", "fcm token fetched length=${token.length}")
        val existing = store.registration()
        if (existing != null && existing.userId == session.userId && existing.deviceToken == token &&
            clock() - existing.registeredAtMillis < REFRESH_INTERVAL_MILLIS
        ) {
            return PushSyncResult.AlreadyRegistered
        }
        return register(session, token)
    }

    private suspend fun register(session: PushSession, token: String): PushSyncResult {
        api.register(session.accessToken, store.deviceId(), token)
        AppLog.i("push", "device registered with server provider=fcm")
        store.saveRegistration(PushRegistration(session.userId, token, clock()))
        return PushSyncResult.Registered
    }

    private suspend fun unregisterRecorded(session: PushSession): PushSyncResult {
        if (store.registration() == null) return PushSyncResult.NothingToDo
        api.unregister(session.accessToken, store.deviceId())
        store.clearRegistration()
        return PushSyncResult.Unregistered
    }

    private suspend fun guarded(stage: String, block: suspend () -> PushSyncResult): PushSyncResult =
        try {
            block()
        } catch (error: CancellationException) {
            throw error
        } catch (error: Exception) {
            log("推送登记失败：$stage", error)
            AppLog.w("push", "register failed stage=$stage", error)
            PushSyncResult.Failed
        }

    companion object {
        const val LOGOUT_TIMEOUT_MILLIS = 4_000L

        /** 超过该时长则重新登记一次，刷新服务端 last_seen_at 并恢复可能被服务端停用的设备。 */
        const val REFRESH_INTERVAL_MILLIS = 7L * 24 * 60 * 60 * 1000
    }
}
