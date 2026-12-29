package com.redcode.im.androidapp.core.logging

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities

/** 一次网络状态（只含传输类型与是否可用/已验证/计费，不含地址、SSID）。 */
data class NetworkStateSummary(
    val transports: List<String>,
    val validated: Boolean,
    val metered: Boolean,
) {
    fun describe(): String =
        "transport=${transports.ifEmpty { listOf("unknown") }.joinToString("+")} validated=$validated metered=$metered"

    companion object {
        fun from(capabilities: NetworkCapabilities): NetworkStateSummary =
            NetworkStateSummary(
                transports =
                    buildList {
                        if (capabilities.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)) add("wifi")
                        if (capabilities.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR)) add("cellular")
                        if (capabilities.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) add("ethernet")
                        if (capabilities.hasTransport(NetworkCapabilities.TRANSPORT_VPN)) add("vpn")
                        if (capabilities.hasTransport(NetworkCapabilities.TRANSPORT_BLUETOOTH)) add("bluetooth")
                    },
                validated = capabilities.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED),
                metered = !capabilities.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED),
            )
    }
}

/**
 * 默认网络变化写进 `[network]`：可用 / 断开 / 传输类型或验证状态变化（同一状态不重复记）。
 * 只监听进程默认网络，不改变任何连接行为。
 */
object NetworkChangeLogger {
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
        val callback =
            object : ConnectivityManager.NetworkCallback() {
                private var last: String? = null

                override fun onAvailable(network: Network) {
                    AppLog.i("network", "default available")
                }

                override fun onCapabilitiesChanged(network: Network, networkCapabilities: NetworkCapabilities) {
                    val text = NetworkStateSummary.from(networkCapabilities).describe()
                    synchronized(this) {
                        if (text == last) return
                        last = text
                    }
                    AppLog.i("network", "default changed $text")
                }

                override fun onLost(network: Network) {
                    synchronized(this) { last = null }
                    AppLog.w("network", "default lost")
                }
            }
        runCatching { manager.registerDefaultNetworkCallback(callback) }
            .onSuccess { installed = true }
            .onFailure { AppLog.w("network", "callback register failed", it) }
    }
}
