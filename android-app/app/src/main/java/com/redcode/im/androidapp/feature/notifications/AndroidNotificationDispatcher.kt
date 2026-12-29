package com.redcode.im.androidapp.feature.notifications

import android.annotation.SuppressLint
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.Manifest
import android.os.Build
import androidx.core.app.NotificationCompat
import androidx.core.app.NotificationManagerCompat
import androidx.core.app.Person
import androidx.core.app.RemoteInput
import androidx.core.content.ContextCompat
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.brand.BrandAssets
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeChatPreview

class AndroidNotificationDispatcher(
    private val context: Context,
    private val isEnabledProvider: () -> Boolean = { true },
    private val deduper: RecentMessageDeduper = RecentMessageDeduper.shared,
    private val history: ConversationNotificationHistory = ConversationNotificationHistory.shared,
    private val presenceProvider: () -> PushPresence = { AppPresence.snapshot() },
) : AppNotificationDispatcher {
    init {
        NotificationAlertStore.install(context)
    }

    override fun ensureChannels() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) return
        val manager = context.getSystemService(NotificationManager::class.java) ?: return
        // 011 T050：声音 / 振动按组合各一个渠道（渠道创建后应用改不了声音与振动）；主渠道沿用原 id，用户已有的系统设置不丢。
        // 审查 #17：其它组合渠道首次创建时继承用户对主渠道的系统设置（重要性 / 锁屏可见性 / 自定义铃声）。
        val main = runCatching { manager.getNotificationChannel(MessageAlertChannel.SoundVibrate.id) }.getOrNull()
        MessageAlertChannel.entries.forEach { alert ->
            val inherit = alert != MessageAlertChannel.SoundVibrate && main != null &&
                runCatching { manager.getNotificationChannel(alert.id) }.getOrNull() == null
            val importance =
                if (inherit) MessageAlertChannelSeed.importanceFor(main?.importance) else NotificationManager.IMPORTANCE_HIGH
            val channel =
                NotificationChannel(alert.id, AppText.string(alert.nameRes()), importance).apply {
                    description = AppText.string(R.string.g1_notification_channel_description)
                    enableVibration(alert.vibrate)
                    if (!alert.vibrate) vibrationPattern = null
                    if (!alert.sound) {
                        setSound(null, null)
                    } else if (inherit) {
                        main?.sound?.let { setSound(it, main.audioAttributes) }
                    }
                    if (inherit) main?.lockscreenVisibility?.let { lockscreenVisibility = it }
                }
            manager.createNotificationChannel(channel)
        }
    }

    override fun showMessageNotification(message: NotificationMessage) {
        val manager = NotificationManagerCompat.from(context)
        val blockReason =
            notificationBlockReason(
                appEnabled = isEnabledProvider(),
                systemEnabled = manager.areNotificationsEnabled(),
                sdk = Build.VERSION.SDK_INT,
                runtimePermissionGranted =
                    Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU ||
                        ContextCompat.checkSelfPermission(context, Manifest.permission.POST_NOTIFICATIONS) ==
                        PackageManager.PERMISSION_GRANTED,
            )
        // 不再静默丢弃：原因变化时记一条日志，并让设置页能显示“通知未开启”。
        if (NotificationDeliveryDiagnostics.report(blockReason)) {
            android.util.Log.w("RedCodeNotifications", "Notification delivery blocked state changed: ${blockReason ?: "none"}")
        }
        if (blockReason != null) {
            NotificationDecisionLog.skip(blockReason.skipReason(), message, message.diagnostics.orEmpty())
            return
        }
        // 011 T050：正在使用应用时可关闭横幅、或让横幅静音（设置 → 通知 → 应用内提醒）。
        val alertMode =
            NotificationAlertPolicy.decide(NotificationAlertStore.current(), presenceProvider().appInForeground)
                ?: run {
                    NotificationDecisionLog.skip(NotificationSkipReason.InAppBannerOff, message, message.diagnostics.orEmpty())
                    return
                }
        // WebSocket 与 FCM 可能先后送达同一条消息，按 message_id 只提醒一次。
        if (!deduper.firstSeen(message.messageId)) {
            NotificationDecisionLog.skip(NotificationSkipReason.Duplicate, message, message.diagnostics.orEmpty())
            return
        }
        val conversation = message.roomId.isNotBlank() && !message.isGroupInvitation
        val notificationId =
            if (message.isGroupInvitation) {
                // 独立 id 空间，避免覆盖同一个群的消息通知。
                (GroupInvitationAlert.DEDUPE_PREFIX + message.messageId.orEmpty().ifBlank { message.roomId }).hashCode()
            } else if (conversation) {
                MessageNotificationIds.forRoom(message.roomId)
            } else {
                message.messageId.orEmpty().hashCode()
            }
        val title = message.chatName.ifBlank { AppText.string(R.string.g1_notification_new_message) }
        val body = localizeChatPreview(message.text).orEmpty()
        val sender = message.displaySenderName()
        val builder =
            baseBuilder(alertMode, notificationId, NotificationIntents.messageIntent(context, message))
                .setContentTitle(title)
                .setContentText(
                    // localizeChatPreview 同时处理系统提示与正文里夹带的附件占位（如 `mira esto [图片]`），
                    // 只用 localizeSystemMessage 会把中文占位原样带进通知。
                    sender.takeIf { it.isNotBlank() }
                        ?.let { AppText.string(R.string.g1_notification_sender_text, it, body) }
                        ?: body,
                )
        if (conversation) {
            restoreHistoryFromSystem(message.roomId)
            builder.setDeleteIntent(deleteIntent(message.roomId, notificationId))
            val lines =
                history.append(
                    message.roomId,
                    ConversationNotificationLine(
                        senderName = sender.takeIf { it.isNotBlank() } ?: title,
                        text = body,
                        timestampMillis = System.currentTimeMillis(),
                    ),
                )
            builder
                .setStyle(messagingStyle(title, isGroup = message.roomType.equals("group", ignoreCase = true), lines))
                .setGroup(MessageNotificationIds.GROUP_KEY)
                .setCategory(NotificationCompat.CATEGORY_MESSAGE)
            if (!message.isSystemMessage) {
                builder.addAction(replyAction(message, notificationId))
            }
        }
        val importance = channelImportance(alertMode.channel)
        runCatching {
            manager.notify(notificationId, builder.build())
            if (conversation) postSummary(manager, alertMode)
        }.onSuccess {
            if (com.redcode.im.androidapp.BuildConfig.DEBUG) android.util.Log.d("RedCodeNotifications", "Notification submitted")
            if (importance == "none") {
                // 渠道被用户在系统设置里关掉：notify 不报错，但系统不会显示。
                NotificationDecisionLog.skip(NotificationSkipReason.ChannelOff, message, message.diagnostics.orEmpty())
            } else {
                NotificationDecisionLog.shown(message, importance)
            }
        }.onFailure { error ->
            android.util.Log.w("RedCodeNotifications", "Notification submission failed: ${error.javaClass.simpleName}")
            com.redcode.im.androidapp.core.logging.AppLog.w(
                "notify",
                "show failed ${NotificationDecisionLog.ids(message)} ${message.diagnostics.orEmpty()}".trimEnd(),
                error,
            )
        }
    }

    /**
     * 快捷回复结果：系统要求回复后更新通知（否则一直转圈）。[NotificationReplyState.Sending] 先把回复作为预览行显示并标“发送中”
     * （不写入历史，避免结果回来后重复）；[NotificationReplyState.Sent] 才把“我”的回复追加进历史；失败 / 不可用显示失败提示。
     */
    // POST_NOTIFICATIONS 已在 showMessageNotification 经 notificationBlockReason 显式检查；API 33+ 无权限时系统静默丢弃、不抛异常。
    @SuppressLint("MissingPermission")
    fun showReplyResult(
        roomId: String,
        roomType: String,
        chatName: String,
        replyText: String?,
        state: NotificationReplyState,
    ) {
        val manager = NotificationManagerCompat.from(context)
        val notificationId = MessageNotificationIds.forRoom(roomId)
        val now = System.currentTimeMillis()
        val lines =
            when {
                replyText == null -> history.lines(roomId)
                state == NotificationReplyState.Sent -> history.append(roomId, ConversationNotificationLine(null, replyText, now))
                state == NotificationReplyState.Sending -> history.lines(roomId) + ConversationNotificationLine(null, replyText, now)
                else -> history.lines(roomId)
            }
        val failed = replyText != null && (state == NotificationReplyState.Failed || state == NotificationReplyState.Unavailable)
        val title = chatName.ifBlank { AppText.string(R.string.g1_notification_new_message) }
        val target =
            NotificationMessage(roomId = roomId, roomType = roomType, chatName = chatName, senderName = "", text = "")
        val mode = NotificationAlertMode(MessageAlertChannel.of(sound = true, vibrate = true), silent = true)
        val builder =
            baseBuilder(mode, notificationId, NotificationIntents.messageIntent(context, target))
                .setContentTitle(title)
                .setGroup(MessageNotificationIds.GROUP_KEY)
                .setOnlyAlertOnce(true)
                .setDeleteIntent(deleteIntent(roomId, notificationId))
        if (failed) {
            builder.setContentText(AppText.string(R.string.v4_t050_notification_reply_failed))
            builder.setStyle(NotificationCompat.BigTextStyle().bigText(AppText.string(R.string.v4_t050_notification_reply_failed)))
        } else {
            builder.setStyle(messagingStyle(title, roomType.equals("group", ignoreCase = true), lines))
            if (replyText != null && state == NotificationReplyState.Sending) {
                builder.setSubText(AppText.string(R.string.v4_reads_private_sending))
            }
        }
        builder.addAction(replyAction(target, notificationId))
        runCatching { manager.notify(notificationId, builder.build()) }
    }

    override fun cancelRoom(roomId: String) {
        if (roomId.isBlank()) return
        val hadNotification = history.remove(roomId)
        val manager = NotificationManagerCompat.from(context)
        val notificationId = MessageNotificationIds.forRoom(roomId)
        runCatching {
            manager.cancel(notificationId)
            // 撤销摘要会连带撤销同组所有子通知：以系统里仍在显示的通知为准（进程重启后内存历史为空），
            // 只有本组除了本会话再没有其它子通知时才撤摘要。
            if (ConversationNotificationGroup.shouldCancelSummary(activeGroupChildIds(), notificationId, history.activeRoomIds())) {
                manager.cancel(MessageNotificationIds.SUMMARY_ID)
            }
        }
        if (hadNotification) com.redcode.im.androidapp.core.logging.AppLog.i("notify", "withdrawn room=${com.redcode.im.androidapp.core.logging.logId(roomId)}")
    }

    /**
     * 015 FR-024：部分已读后撤回通知里已读的旧行（剩余未读的最新几条保留），静默重发同一 id 的通知，不再响铃；
     * 通知已被划掉 / 点开（系统里不在了）时只裁剪历史，不重新弹出。
     */
    // POST_NOTIFICATIONS 已在 showMessageNotification 经 notificationBlockReason 显式检查；API 33+ 无权限时系统静默丢弃、不抛异常。
    @SuppressLint("MissingPermission")
    override fun trimRoomToUnread(roomId: String, unreadCount: Int) {
        if (roomId.isBlank()) return
        if (unreadCount <= 0) {
            cancelRoom(roomId)
            return
        }
        restoreHistoryFromSystem(roomId)
        val kept = history.trimToUnread(roomId, unreadCount) ?: return
        if (kept.isEmpty()) {
            cancelRoom(roomId)
            return
        }
        val notificationId = MessageNotificationIds.forRoom(roomId)
        runCatching {
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M) return
            val active =
                context.getSystemService(NotificationManager::class.java)
                    ?.activeNotifications
                    ?.firstOrNull { it.id == notificationId && it.notification.group == MessageNotificationIds.GROUP_KEY }
                    ?.notification
                    ?: return
            val previous = NotificationCompat.MessagingStyle.extractMessagingStyleFromNotification(active)
            val title =
                previous?.conversationTitle?.toString()
                    ?: active.extras?.getCharSequence(NotificationCompat.EXTRA_TITLE)?.toString().orEmpty()
            val builder =
                NotificationCompat.Builder(context, active)
                    .setStyle(messagingStyle(title, isGroup = previous?.isGroupConversation == true, kept))
                    .setOnlyAlertOnce(true)
                    .setSilent(true)
                    .setNumber(NotificationAlertStore.roomTracker.badgeCount)
            NotificationManagerCompat.from(context).notify(notificationId, builder.build())
            com.redcode.im.androidapp.core.logging.AppLog.i(
                "notify",
                "trimmed room=${com.redcode.im.androidapp.core.logging.logId(roomId)} lines=${kept.size} unread=$unreadCount",
            )
        }
    }

    /** 用户在通知栏划掉会话通知：清掉该会话的历史，下一条消息不再带上已划掉的旧行。 */
    fun onConversationDismissed(roomId: String) {
        if (roomId.isBlank()) return
        history.remove(roomId)
    }

    /** 系统中本应用消息组仍在显示的子通知 id；查询不到（API 23 以下或系统异常）返回 null。 */
    private fun activeGroupChildIds(): Set<Int>? {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M) return null
        return runCatching {
            context.getSystemService(NotificationManager::class.java)
                ?.activeNotifications
                ?.filter { it.notification.group == MessageNotificationIds.GROUP_KEY && it.id != MessageNotificationIds.SUMMARY_ID }
                ?.map { it.id }
                ?.toSet()
        }.getOrNull()
    }

    /** 进程重启后内存历史为空：从系统里仍显示的该会话通知恢复 MessagingStyle 历史，避免新消息把旧行冲掉。 */
    private fun restoreHistoryFromSystem(roomId: String) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M || history.lines(roomId).isNotEmpty()) return
        val notificationId = MessageNotificationIds.forRoom(roomId)
        runCatching {
            val active =
                context.getSystemService(NotificationManager::class.java)
                    ?.activeNotifications
                    ?.firstOrNull { it.id == notificationId && it.notification.group == MessageNotificationIds.GROUP_KEY }
                    ?: return
            val style = NotificationCompat.MessagingStyle.extractMessagingStyleFromNotification(active.notification) ?: return
            val restored =
                style.messages.map { message ->
                    ConversationNotificationLine(
                        senderName = message.person?.name?.toString(),
                        text = message.text?.toString().orEmpty(),
                        timestampMillis = message.timestamp,
                    )
                }
            history.restore(roomId, restored)
        }
    }

    private fun deleteIntent(
        roomId: String,
        notificationId: Int,
    ): PendingIntent =
        PendingIntent.getBroadcast(
            context,
            notificationId,
            NotificationReplyReceiver.dismissIntent(context, roomId),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
        )

    private fun baseBuilder(
        mode: NotificationAlertMode,
        requestCode: Int,
        intent: Intent,
    ): NotificationCompat.Builder {
        val contentIntent =
            PendingIntent.getActivity(
                context,
                requestCode,
                intent,
                PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
            )
        val builder =
            NotificationCompat.Builder(context, mode.channel.id)
                .setSmallIcon(BrandAssets.notificationIcon)
                .setAutoCancel(true)
                .setContentIntent(contentIntent)
                .setPriority(NotificationCompat.PRIORITY_HIGH)
                .setNumber(NotificationAlertStore.roomTracker.badgeCount)
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) {
            var defaults = NotificationCompat.DEFAULT_LIGHTS
            if (mode.channel.sound) defaults = defaults or NotificationCompat.DEFAULT_SOUND
            if (mode.channel.vibrate) defaults = defaults or NotificationCompat.DEFAULT_VIBRATE
            builder.setDefaults(defaults)
        }
        if (mode.silent) builder.setSilent(true)
        return builder
    }

    private fun messagingStyle(
        title: String,
        isGroup: Boolean,
        lines: List<ConversationNotificationLine>,
    ): NotificationCompat.MessagingStyle {
        val me = Person.Builder().setName(AppText.string(R.string.v4_t050_notification_me)).build()
        val style = NotificationCompat.MessagingStyle(me)
        if (isGroup) {
            style.setConversationTitle(title)
            style.setGroupConversation(true)
        }
        lines.forEach { line ->
            val person = line.senderName?.let { Person.Builder().setName(it).build() }
            style.addMessage(NotificationCompat.MessagingStyle.Message(line.text, line.timestampMillis, person))
        }
        return style
    }

    private fun replyAction(
        message: NotificationMessage,
        notificationId: Int,
    ): NotificationCompat.Action {
        val remoteInput =
            RemoteInput.Builder(NotificationReplyReceiver.KEY_REPLY_TEXT)
                .setLabel(AppText.string(R.string.v4_t050_notification_reply_hint))
                .build()
        // RemoteInput 需要系统往 Intent 里填回复内容，Android 12+ 必须用 FLAG_MUTABLE（目标组件是本应用显式接收器）。
        val flags =
            PendingIntent.FLAG_UPDATE_CURRENT or
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) PendingIntent.FLAG_MUTABLE else 0
        val pending =
            PendingIntent.getBroadcast(
                context,
                notificationId,
                NotificationReplyReceiver.intent(context, message.roomId, message.roomType, message.chatName),
                flags,
            )
        return NotificationCompat.Action.Builder(
            BrandAssets.notificationIcon,
            AppText.string(R.string.v4_t050_notification_reply),
            pending,
        )
            .addRemoteInput(remoteInput)
            .setAllowGeneratedReplies(false)
            .setSemanticAction(NotificationCompat.Action.SEMANTIC_ACTION_REPLY)
            .setShowsUserInterface(false)
            // 锁屏上回复须先解锁（API 31+ 生效）：拿到设备的人不能不解锁就以本人身份发消息。
            .setAuthenticationRequired(true)
            .build()
    }

    /** 同组摘要：多个会话时系统折叠为一组（Android 7+），摘要本身不再响铃。 */
    // POST_NOTIFICATIONS 已在 showMessageNotification 经 notificationBlockReason 显式检查；API 33+ 无权限时系统静默丢弃、不抛异常。
    @SuppressLint("MissingPermission")
    private fun postSummary(
        manager: NotificationManagerCompat,
        mode: NotificationAlertMode,
    ) {
        val roomCount = ConversationNotificationGroup.summaryCount(activeGroupChildIds(), history.activeRoomIds())
        if (roomCount == 0) return
        val summary =
            NotificationCompat.Builder(context, mode.channel.id)
                .setSmallIcon(BrandAssets.notificationIcon)
                .setContentTitle(AppText.string(R.string.g1_notification_new_message))
                .setStyle(NotificationCompat.InboxStyle().setSummaryText(AppText.string(R.string.v4_t050_notification_summary, roomCount)))
                .setGroup(MessageNotificationIds.GROUP_KEY)
                .setGroupSummary(true)
                .setGroupAlertBehavior(NotificationCompat.GROUP_ALERT_CHILDREN)
                .setAutoCancel(true)
                .setNumber(NotificationAlertStore.roomTracker.badgeCount)
                .setContentIntent(
                    PendingIntent.getActivity(
                        context,
                        MessageNotificationIds.SUMMARY_ID,
                        Intent(context, com.redcode.im.androidapp.MainActivity::class.java).apply {
                            flags = Intent.FLAG_ACTIVITY_CLEAR_TOP or Intent.FLAG_ACTIVITY_SINGLE_TOP
                        },
                        PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
                    ),
                )
                .build()
        manager.notify(MessageNotificationIds.SUMMARY_ID, summary)
    }

    private fun channelImportance(channel: MessageAlertChannel): String {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) return "n/a"
        val importance =
            runCatching {
                context.getSystemService(NotificationManager::class.java)?.getNotificationChannel(channel.id)?.importance ?: -1
            }.getOrDefault(-1)
        return com.redcode.im.androidapp.core.logging.SystemLimitsSnapshot.importanceName(importance)
    }

    override fun clearAll() {
        history.clear()
        NotificationManagerCompat.from(context).cancelAll()
    }
}

private fun MessageAlertChannel.nameRes(): Int =
    when (this) {
        MessageAlertChannel.SoundVibrate -> R.string.g1_notification_new_message
        MessageAlertChannel.SoundOnly -> R.string.v4_t050_channel_sound_only
        MessageAlertChannel.VibrateOnly -> R.string.v4_t050_channel_vibrate_only
        MessageAlertChannel.Silent -> R.string.v4_t050_channel_silent
    }
