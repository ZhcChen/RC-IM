package com.redcode.im.androidapp.core.lifecycle

import android.app.Activity
import android.app.Application
import android.os.Bundle
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

/**
 * 进程级前后台状态（在线状态上报与轮询门控）。
 *
 * 等价于 ProcessLifecycleOwner 的 ON_START/ON_STOP，但不引入 lifecycle-process 依赖：
 * 统计已启动的 Activity，0→1 为前台，1→0 为后台；配置变更（旋转等）导致的 stop/start 不算切后台。
 */
class ProcessForegroundMonitor {
    private val state = MutableStateFlow(false)
    private var startedActivities = 0

    val foreground: StateFlow<Boolean> = state.asStateFlow()

    @Synchronized
    fun onActivityStarted() {
        startedActivities += 1
        state.value = true
    }

    @Synchronized
    fun onActivityStopped(changingConfigurations: Boolean) {
        startedActivities = (startedActivities - 1).coerceAtLeast(0)
        if (startedActivities == 0 && !changingConfigurations) state.value = false
    }

    fun install(application: Application) {
        application.registerActivityLifecycleCallbacks(
            object : Application.ActivityLifecycleCallbacks {
                override fun onActivityStarted(activity: Activity) = this@ProcessForegroundMonitor.onActivityStarted()

                override fun onActivityStopped(activity: Activity) =
                    this@ProcessForegroundMonitor.onActivityStopped(activity.isChangingConfigurations)

                override fun onActivityCreated(activity: Activity, savedInstanceState: Bundle?) = Unit

                override fun onActivityResumed(activity: Activity) = Unit

                override fun onActivityPaused(activity: Activity) = Unit

                override fun onActivitySaveInstanceState(activity: Activity, outState: Bundle) = Unit

                override fun onActivityDestroyed(activity: Activity) = Unit
            },
        )
    }

    companion object {
        /** 主进程共享实例，由 RedCodeApplication.onCreate 安装。 */
        val process = ProcessForegroundMonitor()
    }
}
