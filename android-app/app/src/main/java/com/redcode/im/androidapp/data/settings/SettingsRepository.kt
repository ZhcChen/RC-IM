package com.redcode.im.androidapp.data.settings

import com.redcode.im.androidapp.core.model.AppSettings
import com.redcode.im.androidapp.core.model.DocumentContent
import com.redcode.im.androidapp.core.model.SettingsDocumentKind
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.flow.StateFlow

/** 客户端可见全局设置的默认新鲜度窗口：窗口内的按需刷新直接复用缓存。 */
const val GENERAL_SETTINGS_MAX_AGE_MILLIS: Long = 60_000

interface SettingsRepository {
    /** 全局设置的唯一缓存来源；界面应观察它，而不是各自保存副本。 */
    val settings: StateFlow<AppSettings>

    /** 强制刷新 `GET /settings/general`；失败时向调用方抛出。 */
    suspend fun refreshGeneralSettings(): AppSettings = settings.value

    /**
     * 缓存超过 [maxAgeMillis] 才发起刷新，并发调用合并为一次请求。
     * 失败时保留最后已知值且不抛出（[CancellationException] 除外）。
     */
    suspend fun refreshGeneralSettingsIfStale(maxAgeMillis: Long = GENERAL_SETTINGS_MAX_AGE_MILLIS): AppSettings =
        try {
            refreshGeneralSettings()
        } catch (error: CancellationException) {
            throw error
        } catch (_: Exception) {
            settings.value
        }

    /** 服务端已明确拒绝撤回（403）时，立即把共享缓存与本地持久化值置为“不允许撤回”。 */
    suspend fun markFriendRequestWithdrawDisabled() {}

    suspend fun setNotificationEnabled(enabled: Boolean)

    suspend fun fetchDocument(kind: SettingsDocumentKind): DocumentContent
}
