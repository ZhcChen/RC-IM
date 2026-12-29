package com.redcode.im.androidapp.feature.permissions

import android.content.Context

/** 7 天冷却：用户拒绝/忽略后，同一版本内最多每 7 天提示一次。 */
internal const val NotificationPromptCooldownMillis: Long = 7L * 24 * 60 * 60 * 1000

/** 上一次提示的记录。`lastPromptAtMillis == 0` 表示从未提示过。 */
data class NotificationPromptRecord(
    val lastPromptAtMillis: Long = 0L,
    val lastPromptVersionCode: Int = 0,
)

enum class NotificationPromptDecision {
    /** 不打扰：已授权、App 内已关闭通知、或仍在冷却期。 */
    None,

    /** 首次进入主界面：直接拉起系统的 POST_NOTIFICATIONS 对话框（Android 13+）。 */
    RequestRuntimePermission,

    /** 已被拒绝（或 Android 12 及以下系统层关闭）：显示引导，去系统通知设置开启。 */
    ShowSettingsGuide,
}

/**
 * 登录后通知权限提示策略（纯函数，可单测）。
 *
 * - 已允许通知，或用户在 App 内主动关闭了消息通知：不提示。
 * - 从未提示过：Android 13+ 且还没请求过运行时权限 -> 直接请求；否则 -> 引导去系统设置。
 * - 之后：只有“版本变了”或“距上次提示满 7 天”才再提示（引导，不会再弹系统对话框）。
 *   系统时钟回拨（now < last）视为仍在冷却，避免被改时间后反复弹。
 */
fun decideNotificationPrompt(
    sdk: Int,
    notificationsAllowed: Boolean,
    appNotificationsEnabled: Boolean,
    runtimeRequestedBefore: Boolean,
    record: NotificationPromptRecord,
    nowMillis: Long,
    versionCode: Int,
    cooldownMillis: Long = NotificationPromptCooldownMillis,
): NotificationPromptDecision {
    if (notificationsAllowed || !appNotificationsEnabled) return NotificationPromptDecision.None
    val neverPrompted = record.lastPromptAtMillis <= 0L
    if (neverPrompted) {
        return if (sdk >= 33 && !runtimeRequestedBefore) {
            NotificationPromptDecision.RequestRuntimePermission
        } else {
            NotificationPromptDecision.ShowSettingsGuide
        }
    }
    val newVersion = versionCode > record.lastPromptVersionCode
    val elapsed = nowMillis - record.lastPromptAtMillis
    val cooledDown = elapsed >= cooldownMillis
    return if (newVersion || cooledDown) NotificationPromptDecision.ShowSettingsGuide else NotificationPromptDecision.None
}

interface NotificationPromptStore {
    fun read(): NotificationPromptRecord
    fun write(record: NotificationPromptRecord)
}

class SharedPreferencesNotificationPromptStore(context: Context) : NotificationPromptStore {
    private val preferences = context.applicationContext.getSharedPreferences("notification_prompt", Context.MODE_PRIVATE)

    override fun read(): NotificationPromptRecord =
        NotificationPromptRecord(
            lastPromptAtMillis = preferences.getLong("last_prompt_at", 0L),
            lastPromptVersionCode = preferences.getInt("last_prompt_version", 0),
        )

    override fun write(record: NotificationPromptRecord) {
        preferences.edit()
            .putLong("last_prompt_at", record.lastPromptAtMillis)
            .putInt("last_prompt_version", record.lastPromptVersionCode)
            .apply()
    }
}
