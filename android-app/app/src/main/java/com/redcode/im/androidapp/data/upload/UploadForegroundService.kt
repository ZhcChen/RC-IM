package com.redcode.im.androidapp.data.upload

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import androidx.core.app.NotificationCompat
import com.redcode.im.androidapp.MainActivity
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.logging.AppLog
import com.redcode.im.androidapp.ui.brand.BrandAssets
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/**
 * 附件上传保活前台服务（dataSync）：有上传在进行时常驻，让进程在切后台、锁屏后不被系统优先回收，
 * 并在通知栏显示汇总进度；上传全部结束后自行停止。进程仍被杀死时，本地气泡保持“未发送”，
 * 用户点重试即可（分片会话支持续传）。
 */
class UploadForegroundService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private var observer: Job? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        ensureChannel(this)
        val hub = UploadProgressHub.shared
        if (!startAsForeground(buildNotification(this, hub.all.value, hub.activeUploads.value))) {
            stopSelf(startId)
            return START_NOT_STICKY
        }
        if (observer?.isActive != true) {
            observer =
                scope.launch {
                    combine(hub.all, hub.activeUploads) { progress, active -> progress to active }
                        .collectLatest { (progress, active) ->
                            if (active == 0) {
                                // 给“刚好完成又立刻开始下一条”留一点缓冲，避免通知闪断。
                                delay(STOP_GRACE_MS)
                                if (hub.activeUploads.value == 0) {
                                    stopForegroundCompat()
                                    stopSelf()
                                }
                                return@collectLatest
                            }
                            getSystemService(NotificationManager::class.java)
                                ?.notify(NOTIFICATION_ID, buildNotification(this@UploadForegroundService, progress, active))
                            delay(NOTIFY_INTERVAL_MS)
                        }
                }
        }
        return START_NOT_STICKY
    }

    private fun startAsForeground(notification: Notification): Boolean =
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                startForeground(NOTIFICATION_ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC)
            } else {
                startForeground(NOTIFICATION_ID, notification)
            }
            true
        } catch (error: RuntimeException) {
            // Android 12+ 后台启动限制 / Android 14+ 类型限制 / SecurityException 兜底，避免直接崩溃。
            AppLog.w("upload", "startForeground rejected", error)
            false
        }

    override fun onTimeout(startId: Int, fgsType: Int) {
        // Android 15+ dataSync 前台服务达到 6 小时配额时必须主动停止，否则系统抛 ForegroundServiceDidNotStopInTimeException。
        AppLog.w("upload", "foreground service timeout startId=$startId fgsType=$fgsType")
        observer?.cancel()
        observer = null
        stopForegroundCompat()
        stopSelf(startId)
    }

    @Suppress("DEPRECATION")
    private fun stopForegroundCompat() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
            stopForeground(STOP_FOREGROUND_REMOVE)
        } else {
            stopForeground(true)
        }
    }

    override fun onDestroy() {
        scope.cancel()
        super.onDestroy()
    }

    companion object {
        const val CHANNEL_ID = "redcode_uploads"
        private const val NOTIFICATION_ID = 7421
        private const val STOP_GRACE_MS = 1_500L
        private const val NOTIFY_INTERVAL_MS = 1_000L

        /** 注册到 [UploadProgressHub]：0→N 时拉起服务（服务自己在 N→0 时停止）。 */
        fun install(context: Context, hub: UploadProgressHub = UploadProgressHub.shared) {
            val appContext = context.applicationContext
            hub.setActiveListener { active ->
                if (active) start(appContext)
            }
        }

        fun start(context: Context) {
            runCatching {
                val intent = Intent(context, UploadForegroundService::class.java)
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                    context.startForegroundService(intent)
                } else {
                    context.startService(intent)
                }
            }
        }

        private fun ensureChannel(context: Context) {
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) return
            val manager = context.getSystemService(NotificationManager::class.java) ?: return
            if (manager.getNotificationChannel(CHANNEL_ID) != null) return
            manager.createNotificationChannel(
                NotificationChannel(CHANNEL_ID, com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.upload_channel_name), NotificationManager.IMPORTANCE_LOW).apply {
                    setShowBadge(false)
                },
            )
        }

        internal fun buildNotification(context: Context, progress: Map<String, UploadProgress>, active: Int): Notification {
            val sent = progress.values.sumOf { it.sentBytes }
            val total = progress.values.sumOf { it.totalBytes }
            val percent = if (total > 0L) ((sent * 100L) / total).toInt().coerceIn(0, 100) else 0
            val open =
                PendingIntent.getActivity(
                    context,
                    0,
                    Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP),
                    PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
                )
            return NotificationCompat.Builder(context, CHANNEL_ID)
                .setSmallIcon(BrandAssets.notificationIcon)
                .setContentTitle(com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.upload_notification_title, active))
                .setContentText(if (total > 0L) com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.upload_notification_text, percent) else com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.upload_notification_preparing))
                .setProgress(100, percent, total <= 0L)
                .setOnlyAlertOnce(true)
                .setOngoing(true)
                .setContentIntent(open)
                .setCategory(NotificationCompat.CATEGORY_PROGRESS)
                .setForegroundServiceBehavior(NotificationCompat.FOREGROUND_SERVICE_IMMEDIATE)
                .build()
        }
    }
}
