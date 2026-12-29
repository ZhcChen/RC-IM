package com.redcode.im.androidapp

import android.app.ActivityManager
import android.app.Application
import android.content.Context
import android.os.Build
import android.os.Process
import com.redcode.im.androidapp.core.logging.AppLog
import com.redcode.im.androidapp.core.logging.DiagnosticLogs
import com.redcode.im.androidapp.core.logging.NetworkChangeLogger
import com.redcode.im.androidapp.core.logging.SystemLimitsSnapshot
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.crash.CrashLog
import com.redcode.im.androidapp.crash.CrashReporter
import com.redcode.im.androidapp.crash.CrashReportUploader
import com.redcode.im.androidapp.crash.RemoteCrashReportDataSource
import java.io.File
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.launch

/**
 * 应用入口（U4/U6）：onCreate 首条语句注册全局崩溃钩子（仅主进程），
 * 随后非阻塞触发待上报崩溃上传。
 */
class RedCodeApplication : Application() {
    override fun attachBaseContext(base: android.content.Context) {
        val localized = com.redcode.im.androidapp.core.config.AppLocaleContext.wrap(base)
        super.attachBaseContext(localized)
        com.redcode.im.androidapp.ui.i18n.AppText.install(localized)
    }

    val startupRecovery = com.redcode.im.androidapp.persistence.ProcessStartupRecovery()

    /** 推送组件（FCM Service 与界面层共用）；惰性创建，不增加冷启动成本。 */
    val pushRuntime: com.redcode.im.androidapp.data.push.PushRuntime by lazy {
        com.redcode.im.androidapp.data.push.PushRuntime(this)
    }

    /**
     * 进程级应用图（数据库 + AppContainer，审查 #4）：MainActivity 与通知快捷回复共用；
     * 惰性创建（首次访问须在主线程），推送拉起进程时不增加成本。
     */
    val processGraph: com.redcode.im.androidapp.di.ProcessAppGraph by lazy {
        com.redcode.im.androidapp.di.ProcessAppGraph.create(this)
    }

    override fun onCreate() {
        // U4：崩溃钩子注册必须是首条语句（早于任何其他初始化），仅主进程
        if (isMainProcess()) {
            CrashLog.instance.append("Crash", "RedCodeApplication.onCreate: 注册全局崩溃钩子")
            crashReporter.install()
        }
        super.onCreate()

        if (isMainProcess()) {
            // T040 本地诊断日志：尽早安装文件去处并记一条启动信息（版本/设备/系统/语言/API 主机）。
            DiagnosticLogs.start(this)
            DiagnosticLogs.logLaunch(currentProcessName())
            CrashLog.instance.append("Crash", "RedCodeApplication.onCreate: 主进程初始化完成")
            // 在线状态：统计已启动 Activity 判断前后台（替代 ProcessLifecycleOwner，不新增依赖）。
            com.redcode.im.androidapp.core.lifecycle.ProcessForegroundMonitor.process.install(this)
            triggerPendingUpload()
            syncProcessLanguage()
            // 通知渠道必须早于任何通知存在：应用在后台时由系统按 FCM 默认渠道显示 notification 负载。
            runCatching { pushRuntime.dispatcher.ensureChannels() }
            // 通知快捷回复的发送通道挂在进程上：界面销毁、进程只剩 FCM Service 或锁屏时也能发送。
            com.redcode.im.androidapp.feature.notifications.NotificationReplyBridge.register(
                com.redcode.im.androidapp.di.ProcessAppGraph.replySender(this),
            )
            // 系统层面的提醒限制（通知权限/渠道/勿扰、电池优化/后台限制/待机分组）：启动与回到前台各记一次。
            SystemLimitsSnapshot.log(this, trigger = "launch")
            logForegroundChanges()
            NetworkChangeLogger.install(this)
            // 默认网络恢复/切换：实时连接断开时立即重连（016 FR-040）。
            com.redcode.im.androidapp.realtime.RealtimeNetworkMonitor.install(this)
            // 有附件上传在进行时拉起前台服务保活（切后台/锁屏不中断），全部结束后服务自行停止。
            com.redcode.im.androidapp.data.upload.UploadForegroundService.install(this)
        }
    }

    /**
     * 界面未启动（如推送拉起进程）时，通知等非 Compose 文案也按用户的语言选择显示：读取已保存的偏好
     * 并同步进程级资源；“跟随系统”与从未选过时按系统语言解析（011 FR-030）。界面渲染后由 AppLocalization 接管同一同步。
     */
    private fun syncProcessLanguage() {
        val store = com.redcode.im.androidapp.data.preferences.DataStoreUserPreferenceStore(this)
        CoroutineScope(SupervisorJob() + Dispatchers.Default).launch {
            runCatching {
                store.appLanguage.collect { choice ->
                    if (latestLanguageChoice != choice) {
                        DiagnosticLogs.current?.appLanguage = choice.languageTag
                        AppLog.i("app", "language choice=${choice.languageTag} effective=${AppLanguage.effective(choice).languageTag}")
                    }
                    latestLanguageChoice = choice
                    com.redcode.im.androidapp.ui.i18n.AppText.useLanguage(this@RedCodeApplication, AppLanguage.effective(choice))
                }
            }
        }
    }

    @Volatile
    private var latestLanguageChoice: AppLanguage? = null

    /** 前后台切换写 `[lifecycle]`；从后台回到前台时重新记录系统提醒限制（用户可能刚在系统设置里改过）。 */
    private fun logForegroundChanges() {
        val monitor = com.redcode.im.androidapp.core.lifecycle.ProcessForegroundMonitor.process
        CoroutineScope(SupervisorJob() + Dispatchers.Default).launch {
            var previous: Boolean? = null
            monitor.foreground.collect { foreground ->
                if (previous == foreground) return@collect
                val wasBackground = previous == false
                val initial = previous == null
                previous = foreground
                if (foreground) {
                    AppLog.i("lifecycle", "foreground")
                    if (wasBackground) SystemLimitsSnapshot.log(this@RedCodeApplication, trigger = "foreground")
                } else if (!initial) {
                    AppLog.i("lifecycle", "background")
                    // 切后台后进程随时可能被回收：先把缓冲写盘。
                    AppLog.flush()
                }
            }
        }
    }

    override fun onConfigurationChanged(newConfig: android.content.res.Configuration) {
        super.onConfigurationChanged(newConfig)
        // 系统语言变化：“跟随系统”时重新解析进程级资源。
        latestLanguageChoice?.let { choice ->
            com.redcode.im.androidapp.ui.i18n.AppText.useLanguage(this, AppLanguage.effective(choice))
        }
    }

    private val crashReporter: CrashReporter by lazy {
        CrashReporter(crashPendingDirectory = File(filesDir, CRASH_PENDING_DIR))
    }

    /** U6：异步上报待上报崩溃文件，不阻塞启动。 */
    private fun triggerPendingUpload() {
        val uploader =
            CrashReportUploader(
                crashPendingDirectory = File(filesDir, CRASH_PENDING_DIR),
                dataSource = RemoteCrashReportDataSource(),
            )
        CoroutineScope(SupervisorJob() + Dispatchers.IO).launch {
            runCatching { uploader.uploadPending() }
        }
    }

    private fun currentProcessName(): String? =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) Application.getProcessName() else null

    private fun isMainProcess(): Boolean {
        val processName =
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                Application.getProcessName()
            } else {
                @Suppress("DEPRECATION")
                val activityManager = getSystemService(Context.ACTIVITY_SERVICE) as? ActivityManager
                val pid = Process.myPid()
                activityManager?.runningAppProcesses?.firstOrNull { it.pid == pid }?.processName
            }
        return processName == null || processName == packageName
    }

    @Suppress("OVERRIDE_DEPRECATION")
    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        if (level >= TRIM_MEMORY_RUNNING_LOW || level >= TRIM_MEMORY_BACKGROUND) {
            com.redcode.im.androidapp.data.media.DecodedImageMemoryCache.clear()
        }
    }

    override fun onLowMemory() {
        super.onLowMemory()
        com.redcode.im.androidapp.data.media.DecodedImageMemoryCache.clear()
    }

    private companion object {
        const val CRASH_PENDING_DIR = "crash-pending"
    }
}
