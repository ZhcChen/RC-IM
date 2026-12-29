package com.redcode.im.androidapp.core.logging

import android.Manifest
import android.app.ActivityManager
import android.app.NotificationManager
import android.app.usage.UsageStatsManager
import android.content.Context
import android.content.pm.PackageManager
import android.net.ConnectivityManager
import android.os.Build
import android.os.PowerManager
import androidx.core.app.NotificationManagerCompat
import androidx.core.content.ContextCompat

/**
 * 系统层面会挡住“新消息提醒”的状态快照：通知权限 / 总开关 / 消息渠道 / 勿扰，以及电池优化、后台限制、
 * 待机分组、省电与流量节省。全部是枚举或布尔值，不含任何账号或内容。null 表示该系统版本没有这一项或读取失败。
 */
data class SystemLimitsSnapshot(
    val sdkInt: Int,
    /** Android 13+ 的 `POST_NOTIFICATIONS` 运行时权限；更低版本为 null（不需要）。 */
    val postNotificationsGranted: Boolean?,
    /** `NotificationManagerCompat.areNotificationsEnabled()`（应用级总开关）。 */
    val notificationsEnabled: Boolean?,
    /** 消息渠道重要性（`NotificationManager.IMPORTANCE_*`）；渠道不存在为 -1，Android 8 以下为 null。 */
    val messageChannelImportance: Int?,
    val messageChannelGroupBlocked: Boolean?,
    /** `NotificationManager.getCurrentInterruptionFilter()`（勿扰）。 */
    val interruptionFilter: Int?,
    val ignoringBatteryOptimizations: Boolean?,
    val backgroundRestricted: Boolean?,
    /** `UsageStatsManager.getAppStandbyBucket()`。 */
    val standbyBucket: Int?,
    val powerSaveMode: Boolean?,
    /** `ConnectivityManager.getRestrictBackgroundStatus()`（流量节省）。 */
    val dataSaverStatus: Int?,
) {
    /** 写进日志 `[notify] system ...` 的部分。 */
    fun notificationLine(): String =
        "system post_notifications=${permission(postNotificationsGranted)} " +
            "app_notifications=${onOff(notificationsEnabled)} " +
            "channel=$MESSAGE_CHANNEL_ID importance=${importanceName(messageChannelImportance)} " +
            "channel_group_blocked=${flag(messageChannelGroupBlocked)} " +
            "dnd=${interruptionFilterName(interruptionFilter)}"

    /** 写进日志 `[power] limits ...` 的部分。 */
    fun powerLine(): String =
        "limits battery_optimization=${batteryOptimization(ignoringBatteryOptimizations)} " +
            "background_restricted=${flag(backgroundRestricted)} " +
            "standby_bucket=${standbyBucketName(standbyBucket)} " +
            "power_save=${flag(powerSaveMode)} " +
            "data_saver=${dataSaverName(dataSaverStatus)}"

    /** 会让后台提醒失效的项（用于一眼判断）；空表示没有发现限制。 */
    fun blockers(): List<String> =
        buildList {
            if (postNotificationsGranted == false) add("post-notifications-denied")
            if (notificationsEnabled == false) add("app-notifications-off")
            if (messageChannelImportance == 0) add("message-channel-off")
            if (messageChannelGroupBlocked == true) add("channel-group-blocked")
            if (backgroundRestricted == true) add("background-restricted")
            if (standbyBucket != null && standbyBucket >= 45) add("standby-bucket-restricted")
            if (ignoringBatteryOptimizations == false) add("battery-optimized")
        }

    companion object {
        const val MESSAGE_CHANNEL_ID = "redcode_messages"

        fun permission(value: Boolean?): String =
            when (value) {
                null -> "not-required"
                true -> "granted"
                false -> "denied"
            }

        fun onOff(value: Boolean?): String =
            when (value) {
                null -> "unknown"
                true -> "on"
                false -> "off"
            }

        fun flag(value: Boolean?): String = value?.toString() ?: "unknown"

        fun batteryOptimization(ignoring: Boolean?): String =
            when (ignoring) {
                null -> "unknown"
                true -> "exempt"
                false -> "optimized"
            }

        fun importanceName(value: Int?): String =
            when (value) {
                null -> "n/a"
                -1 -> "missing"
                0 -> "none"
                1 -> "min"
                2 -> "low"
                3 -> "default"
                4 -> "high"
                5 -> "max"
                else -> "unknown($value)"
            }

        fun interruptionFilterName(value: Int?): String =
            when (value) {
                null -> "unknown"
                1 -> "off"
                2 -> "priority"
                3 -> "none"
                4 -> "alarms"
                else -> "unknown($value)"
            }

        fun standbyBucketName(value: Int?): String =
            when (value) {
                null -> "n/a"
                5 -> "exempted"
                10 -> "active"
                20 -> "working_set"
                30 -> "frequent"
                40 -> "rare"
                45 -> "restricted"
                50 -> "never"
                else -> "unknown($value)"
            }

        fun dataSaverName(value: Int?): String =
            when (value) {
                null -> "unknown"
                1 -> "disabled"
                2 -> "whitelisted"
                3 -> "enabled"
                else -> "unknown($value)"
            }

        /** 读取当前系统状态；每一项独立容错。 */
        fun read(context: Context): SystemLimitsSnapshot {
            val app = context.applicationContext
            val sdk = Build.VERSION.SDK_INT
            val notificationManager = app.getSystemService(NotificationManager::class.java)
            val channel =
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                    runCatching { notificationManager?.getNotificationChannel(MESSAGE_CHANNEL_ID) }.getOrNull()
                } else {
                    null
                }
            val groupBlocked =
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                    runCatching {
                        channel?.group?.let { notificationManager?.getNotificationChannelGroup(it)?.isBlocked } ?: false
                    }.getOrNull()
                } else {
                    null
                }
            val power = app.getSystemService(PowerManager::class.java)
            return SystemLimitsSnapshot(
                sdkInt = sdk,
                postNotificationsGranted =
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                        ContextCompat.checkSelfPermission(app, Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED
                    } else {
                        null
                    },
                notificationsEnabled = runCatching { NotificationManagerCompat.from(app).areNotificationsEnabled() }.getOrNull(),
                messageChannelImportance = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) channel?.importance ?: -1 else null,
                messageChannelGroupBlocked = groupBlocked,
                interruptionFilter = runCatching { notificationManager?.currentInterruptionFilter }.getOrNull(),
                ignoringBatteryOptimizations = runCatching { power?.isIgnoringBatteryOptimizations(app.packageName) }.getOrNull(),
                backgroundRestricted =
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                        runCatching { app.getSystemService(ActivityManager::class.java)?.isBackgroundRestricted }.getOrNull()
                    } else {
                        null
                    },
                standbyBucket =
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                        runCatching { app.getSystemService(UsageStatsManager::class.java)?.appStandbyBucket }.getOrNull()
                    } else {
                        null
                    },
                powerSaveMode = runCatching { power?.isPowerSaveMode }.getOrNull(),
                dataSaverStatus = runCatching { app.getSystemService(ConnectivityManager::class.java)?.restrictBackgroundStatus }.getOrNull(),
            )
        }

        /** 读取并写两行日志：`[notify] system ...` 与 `[power] limits ...`；[trigger] 是 `launch` / `foreground` / `export`。 */
        fun log(context: Context, trigger: String): SystemLimitsSnapshot? =
            runCatching { read(context) }
                .onSuccess { snapshot ->
                    val blockers = snapshot.blockers().ifEmpty { listOf("none") }.joinToString(",")
                    AppLog.i("notify", "${snapshot.notificationLine()} trigger=$trigger")
                    AppLog.i("power", "${snapshot.powerLine()} trigger=$trigger blockers=$blockers")
                }.onFailure { AppLog.w("power", "limits read failed trigger=$trigger", it) }
                .getOrNull()
    }
}
