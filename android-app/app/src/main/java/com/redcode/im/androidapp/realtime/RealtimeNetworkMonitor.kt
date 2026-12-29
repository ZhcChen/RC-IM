package com.redcode.im.androidapp.realtime

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import com.redcode.im.androidapp.core.logging.AppLog
import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.asSharedFlow

/**
 * 默认网络变化 → 实时连接立即重连触发（016 FR-040）。纯状态机，便于单测：
 * - 不可用 → 可用：[WebSocketReconnectTrigger.NetworkRestored]；
 * - 可用网络换成另一条（Wi-Fi ↔ 蜂窝）：[WebSocketReconnectTrigger.NetworkChanged]；
 * - 注册时的初始回调、同一网络的重复回调不触发。
 */
class NetworkRestoreDetector {
    private var seeded = false
    private var current: String? = null

    /** 注册回调前用当前默认网络播种（null 表示当前无网络），之后的首个 onAvailable 才能判断是否“恢复”。 */
    @Synchronized
    fun seed(networkId: String?) {
        if (seeded) return
        seeded = true
        current = networkId
    }

    @Synchronized
    fun onAvailable(networkId: String): WebSocketReconnectTrigger? {
        if (!seeded) {
            seeded = true
            current = networkId
            return null
        }
        val previous = current
        current = networkId
        return when {
            previous == null -> WebSocketReconnectTrigger.NetworkRestored
            previous != networkId -> WebSocketReconnectTrigger.NetworkChanged
            else -> null
        }
    }

    /** 默认网络丢失；切换时旧网络的 onLost 可能晚于新网络的 onAvailable，只清除仍是当前的那条。 */
    @Synchronized
    fun onLost(networkId: String) {
        seeded = true
        if (current == networkId) current = null
    }
}

/** 进程级默认网络监听：只产出重连触发，由 AppContainer 转给实时连接。 */
object RealtimeNetworkMonitor {
    private val events =
        MutableSharedFlow<WebSocketReconnectTrigger>(extraBufferCapacity = 8, onBufferOverflow = BufferOverflow.DROP_OLDEST)
    val triggers: SharedFlow<WebSocketReconnectTrigger> = events.asSharedFlow()

    @Volatile
    private var installed = false

    fun install(context: Context) {
        if (installed) return
        synchronized(this) {
            if (installed) return
            val manager = context.applicationContext.getSystemService(ConnectivityManager::class.java) ?: return
            installCallback(manager)
        }
    }

    private fun installCallback(manager: ConnectivityManager) {
        val detector = NetworkRestoreDetector()
        detector.seed(runCatching { manager.activeNetwork?.toString() }.getOrNull())
        val callback =
            object : ConnectivityManager.NetworkCallback() {
                override fun onAvailable(network: Network) {
                    val trigger = detector.onAvailable(network.toString()) ?: return
                    AppLog.i("realtime", "network trigger ${trigger.reason}")
                    events.tryEmit(trigger)
                }

                override fun onLost(network: Network) {
                    detector.onLost(network.toString())
                }
            }
        runCatching { manager.registerDefaultNetworkCallback(callback) }
            .onSuccess { installed = true }
            .onFailure { AppLog.w("realtime", "network callback register failed", it) }
    }
}
