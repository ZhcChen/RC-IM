package com.redcode.im.androidapp.data.settings

import com.redcode.im.androidapp.core.model.AppSettings
import com.redcode.im.androidapp.core.model.DocumentContent
import com.redcode.im.androidapp.core.model.GeneralSettings
import com.redcode.im.androidapp.core.model.GroupMemberProfilePrivacy
import com.redcode.im.androidapp.core.model.SettingsDocumentKind
import com.redcode.im.androidapp.network.APIClient
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock

class RemoteSettingsRepository(
    private val apiClient: APIClient,
    private val cacheStore: GeneralSettingsCacheStore = InMemoryGeneralSettingsCacheStore(),
    /** 单调时钟（毫秒），仅用于判断缓存新鲜度。 */
    private val clock: () -> Long = { System.nanoTime() / 1_000_000 },
) : SettingsRepository {
    private val state =
        MutableStateFlow(
            AppSettings(
                friendRequestWithdrawEnabled = cacheStore.loadFriendRequestWithdrawEnabled() ?: true,
                groupMemberProfileAdminOnly = cacheStore.loadGroupMemberProfileAdminOnly() ?: false,
            ),
        )
    override val settings = state.asStateFlow()

    init {
        // 冷启动：网络返回前先用最后已知值，避免开关开启时首屏仍按旧口径回落显示账号。
        GroupMemberProfilePrivacy.update(state.value.groupMemberProfileAdminOnly)
    }

    /** 串行化 general 刷新：等待中的按需刷新若发现期间已有成功刷新，就直接复用结果，不再重复请求。 */
    private val refreshMutex = Mutex()

    /** 最近一次成功刷新完成的时间（[clock] 刻度）；冷启动为 null，即视为过期。 */
    @Volatile
    var lastRefreshedAt: Long? = null
        private set

    override suspend fun refreshGeneralSettings(): AppSettings =
        refreshMutex.withLock { fetchGeneralSettings() }

    override suspend fun refreshGeneralSettingsIfStale(maxAgeMillis: Long): AppSettings {
        val requestedAt = clock()
        return try {
            refreshMutex.withLock {
                val last = lastRefreshedAt
                val fresh = last != null && (last >= requestedAt || clock() - last < maxAgeMillis)
                if (fresh) state.value else fetchGeneralSettings()
            }
        } catch (error: CancellationException) {
            throw error
        } catch (error: Exception) {
            // 网络/解析失败：保留最后已知值（含已持久化的关闭状态），不打断调用方。
            runCatching { android.util.Log.w(TAG, "refresh /settings/general failed: ${error.message}") }
            state.value
        }
    }

    override suspend fun markFriendRequestWithdrawDisabled() {
        state.update { it.copy(friendRequestWithdrawEnabled = false) }
        cacheStore.saveFriendRequestWithdrawEnabled(false)
    }

    private suspend fun fetchGeneralSettings(): AppSettings {
        val general = apiClient.get<GeneralSettings>(SettingsAPIEndpoint.general())
        state.update {
            it.copy(
                appName = general.appName,
                messageRuntime = general.messageRuntime,
                friendRequestWithdrawEnabled = general.friendRequestWithdrawEnabled,
                // 服务端未返回即视为规则未生效，需清掉旧值。
                accountPhoneRule = general.accountPhoneRule,
                groupMemberProfileAdminOnly = general.groupMemberProfileAdminOnly,
                asrEnabled = general.asrEnabled,
            )
        }
        GroupMemberProfilePrivacy.update(general.groupMemberProfileAdminOnly)
        cacheStore.saveFriendRequestWithdrawEnabled(general.friendRequestWithdrawEnabled)
        cacheStore.saveGroupMemberProfileAdminOnly(general.groupMemberProfileAdminOnly)
        lastRefreshedAt = clock()
        return state.value
    }

    override suspend fun setNotificationEnabled(enabled: Boolean) {
        state.update { it.copy(notificationEnabled = enabled) }
    }

    override suspend fun fetchDocument(kind: SettingsDocumentKind): DocumentContent =
        apiClient.get(SettingsAPIEndpoint.document(kind, java.util.Locale.getDefault().language))

    private companion object {
        const val TAG = "RedCodeSettings"
    }
}
