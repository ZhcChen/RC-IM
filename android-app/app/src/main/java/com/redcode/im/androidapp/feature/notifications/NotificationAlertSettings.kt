package com.redcode.im.androidapp.feature.notifications

import android.content.Context
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.core.model.ChatSummary
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

// 011 T050 通知设置（设计 settings.js「声音与振动 / 应用内提醒 / 未读角标」）：本机偏好，只影响本设备的提醒方式。
// 存在 SharedPreferences：通知派发器在无界面的 FCM Service 里也要同步读取。

/** 本机提醒方式；默认与改造前行为一致（有声音、有振动、前台也提醒、角标计入静音会话）。 */
data class NotificationAlertPreferences(
    val sound: Boolean = true,
    val vibrate: Boolean = true,
    /** 正在使用应用（前台）时，非当前会话的新消息是否弹出横幅。 */
    val inAppBanner: Boolean = true,
    /** 前台横幅是否响铃 / 振动（关闭时静默显示）。 */
    val inAppSound: Boolean = true,
    /** 角标（通知计数）是否包含已静音会话的未读数。 */
    val badgeIncludesMuted: Boolean = true,
)

/** 系统通知渠道：Android 8+ 的声音与振动绑定在渠道上，创建后应用无法再改，所以按组合各建一个渠道。 */
enum class MessageAlertChannel(val id: String, val sound: Boolean, val vibrate: Boolean) {
    SoundVibrate("redcode_messages", sound = true, vibrate = true),
    SoundOnly("redcode_messages_sound", sound = true, vibrate = false),
    VibrateOnly("redcode_messages_vibrate", sound = false, vibrate = true),
    Silent("redcode_messages_silent", sound = false, vibrate = false),
    ;

    companion object {
        fun of(sound: Boolean, vibrate: Boolean): MessageAlertChannel =
            entries.first { it.sound == sound && it.vibrate == vibrate }
    }
}

/**
 * 审查 #17：新建“仅声音 / 仅振动 / 静音”渠道时继承用户在系统设置里对主渠道的重要性（含关闭）；
 * 主渠道还不存在或取不到时按 IMPORTANCE_HIGH（4）。已存在的渠道不改（系统也不允许应用改回用户的设置）。
 */
object MessageAlertChannelSeed {
    const val IMPORTANCE_HIGH = 4
    const val IMPORTANCE_UNSPECIFIED = -1000

    fun importanceFor(mainChannelImportance: Int?): Int =
        mainChannelImportance?.takeIf { it != IMPORTANCE_UNSPECIFIED } ?: IMPORTANCE_HIGH
}

/** 一条通知最终的提醒方式。 */
data class NotificationAlertMode(
    val channel: MessageAlertChannel,
    /** true 时本条不响铃不振动（前台关闭了应用内提示音）。 */
    val silent: Boolean,
)

object NotificationAlertPolicy {
    /**
     * 返回 null 表示应用在前台且关闭了“应用内横幅提醒”，本条不显示。
     * 系统消息与群邀请同样遵守（它们在前台也只是横幅）。
     */
    fun decide(
        preferences: NotificationAlertPreferences,
        appInForeground: Boolean,
    ): NotificationAlertMode? {
        if (appInForeground && !preferences.inAppBanner) return null
        val channel = MessageAlertChannel.of(preferences.sound, preferences.vibrate)
        val silent = appInForeground && !preferences.inAppSound
        return NotificationAlertMode(channel, silent)
    }
}

/** 一次会话列表变化里的已读结果：[read] 整条撤销，[partiallyRead] 为会话 id → 剩余未读数。 */
data class NotificationReadChanges(
    val read: Set<String>,
    val partiallyRead: Map<String, Int>,
)

/**
 * 会话通知的未读跟踪：算角标数，并找出“刚被读完”的会话（未读从 >0 变 0，含他端已读同步），
 * 由派发器撤销该会话的系统通知。只看变化，避免会话列表滞后时误撤刚弹出的通知。
 */
class NotificationRoomTracker {
    private var previousUnread: Map<String, Int> = emptyMap()

    @Volatile var badgeCount: Int = 0
        private set

    /** 返回本次应撤销通知的会话 id。 */
    fun update(
        chats: List<ChatSummary>,
        includeMuted: Boolean,
    ): Set<String> = updateReads(chats, includeMuted).read

    /**
     * 015 FR-024：同时给出“读完”（未读 >0 → 0，整条撤销）与“部分已读”（未读减少但仍 >0，含他端已读同步
     * 用 `unread_count` 覆盖后的减少）的会话；部分已读按剩余未读数裁掉通知里已读的旧行。
     */
    @Synchronized
    fun updateReads(
        chats: List<ChatSummary>,
        includeMuted: Boolean,
    ): NotificationReadChanges {
        badgeCount = badgeCount(chats, includeMuted).coerceAtMost(MAX_LAUNCHER_BADGE)
        val current = chats.associate { it.roomId to it.unreadCount }
        val read =
            current.filter { (roomId, unread) -> unread == 0 && (previousUnread[roomId] ?: 0) > 0 }.keys
        val partiallyRead =
            current.filter { (roomId, unread) -> unread > 0 && unread < (previousUnread[roomId] ?: 0) }
        previousUnread = current
        return NotificationReadChanges(read = read, partiallyRead = partiallyRead)
    }

    companion object {
        /** 桌面图标角标上限：超过 99 只显示 99（写进通知 `setNumber`）。 */
        const val MAX_LAUNCHER_BADGE = 99

        fun badgeCount(
            chats: List<ChatSummary>,
            includeMuted: Boolean,
        ): Int =
            chats
                .filter { includeMuted || !(it.isMuted || it.notificationMode == ChatNotificationMode.Muted) }
                .sumOf { it.unreadCount.coerceAtLeast(0) }
    }
}

/** 进程级的通知提醒偏好（SharedPreferences）+ 界面可订阅的状态。 */
object NotificationAlertStore {
    private const val FILE = "redcode_notification_alerts"
    private const val KEY_SOUND = "sound"
    private const val KEY_VIBRATE = "vibrate"
    private const val KEY_IN_APP_BANNER = "in_app_banner"
    private const val KEY_IN_APP_SOUND = "in_app_sound"
    private const val KEY_BADGE_MUTED = "badge_includes_muted"

    private val state = MutableStateFlow(NotificationAlertPreferences())
    val preferences: StateFlow<NotificationAlertPreferences> = state.asStateFlow()

    @Volatile private var prefs: android.content.SharedPreferences? = null

    val roomTracker = NotificationRoomTracker()

    fun install(context: Context) {
        if (prefs != null) return
        synchronized(this) {
            if (prefs != null) return
            val sp = context.applicationContext.getSharedPreferences(FILE, Context.MODE_PRIVATE)
            prefs = sp
            state.value =
                NotificationAlertPreferences(
                    sound = sp.getBoolean(KEY_SOUND, true),
                    vibrate = sp.getBoolean(KEY_VIBRATE, true),
                    inAppBanner = sp.getBoolean(KEY_IN_APP_BANNER, true),
                    inAppSound = sp.getBoolean(KEY_IN_APP_SOUND, true),
                    badgeIncludesMuted = sp.getBoolean(KEY_BADGE_MUTED, true),
                )
        }
    }

    fun current(): NotificationAlertPreferences = state.value

    fun update(transform: (NotificationAlertPreferences) -> NotificationAlertPreferences) {
        val next = transform(state.value)
        state.value = next
        prefs?.edit()
            ?.putBoolean(KEY_SOUND, next.sound)
            ?.putBoolean(KEY_VIBRATE, next.vibrate)
            ?.putBoolean(KEY_IN_APP_BANNER, next.inAppBanner)
            ?.putBoolean(KEY_IN_APP_SOUND, next.inAppSound)
            ?.putBoolean(KEY_BADGE_MUTED, next.badgeIncludesMuted)
            ?.apply()
    }

    /** “重置所有通知设置”时一并恢复本机提醒方式。 */
    fun reset() = update { NotificationAlertPreferences() }
}
