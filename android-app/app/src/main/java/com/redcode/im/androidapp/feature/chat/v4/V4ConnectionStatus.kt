package com.redcode.im.androidapp.feature.chat.v4

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.produceState
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.logging.AppLog
import com.redcode.im.androidapp.realtime.WebSocketConnectionStatus
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Spinner
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.combine

/**
 * 会话列表 / 会话页的连接状态提示（011 T046，原型 `chatlist.js` `cl-conn`、`chat.js` `subtitle(offline)`）。
 * 与 macOS（`ConnectionBanner`，提交 `9b7cd205f`）同一规则：无网络立即“等待网络…”；有网络但实时连接
 * 未鉴权持续 [V4_CONNECTING_GRACE_MILLIS] 才显示“连接中…”，登录 / 启动后的正常握手（1～2 秒）不闪提示。
 */
enum class V4ConnectionBanner { Hidden, Connecting, WaitingForNetwork }

/** 未鉴权持续多久才显示“连接中”。 */
const val V4_CONNECTING_GRACE_MILLIS = 3_000L

fun v4ConnectionBanner(networkAvailable: Boolean, authenticated: Boolean, unauthenticatedForMillis: Long): V4ConnectionBanner =
    when {
        !networkAvailable -> V4ConnectionBanner.WaitingForNetwork
        authenticated -> V4ConnectionBanner.Hidden
        unauthenticatedForMillis >= V4_CONNECTING_GRACE_MILLIS -> V4ConnectionBanner.Connecting
        else -> V4ConnectionBanner.Hidden
    }

/**
 * 记录“从何时起未鉴权”的状态机（纯逻辑，时钟可注入便于单测）。[update] 返回当前提示与
 * 需要再次检查的延迟（仍在宽限期内时，到期后应再调用一次 [update]）。
 */
class V4ConnectionBannerTracker(private val now: () -> Long = System::currentTimeMillis) {
    private var unauthenticatedSince: Long? = null

    data class Result(val banner: V4ConnectionBanner, val recheckAfterMillis: Long?)

    fun update(status: WebSocketConnectionStatus, networkAvailable: Boolean): Result {
        val authenticated = status == WebSocketConnectionStatus.Authenticated
        val current = now()
        val since =
            if (authenticated) {
                null
            } else {
                unauthenticatedSince ?: current
            }
        unauthenticatedSince = since
        val elapsed = since?.let { current - it } ?: 0L
        val banner = v4ConnectionBanner(networkAvailable, authenticated, elapsed)
        val recheck =
            if (banner == V4ConnectionBanner.Hidden && !authenticated && networkAvailable) {
                (V4_CONNECTING_GRACE_MILLIS - elapsed).coerceAtLeast(1L)
            } else {
                null
            }
        return Result(banner, recheck)
    }
}

/**
 * 进程级网络可用性：跟踪所有具备 INTERNET 能力的非 VPN 网络（`NetworkRequest` 默认带 NOT_VPN），一条都没有时为 false。
 * 不用默认网络回调：开着 VPN 时默认网络是 VPN，底层 Wi‑Fi / 蜂窝断开也不会 onLost（Pixel 实测）。
 */
object V4NetworkAvailability {
    private val state = MutableStateFlow(true)
    val available: StateFlow<Boolean> = state.asStateFlow()

    @Volatile
    private var installed = false
    private val networks = java.util.Collections.synchronizedSet(HashSet<Network>())

    fun install(context: Context) {
        if (installed) return
        synchronized(this) {
            if (installed) return
            val manager = context.applicationContext.getSystemService(ConnectivityManager::class.java) ?: return
            val request =
                android.net.NetworkRequest.Builder()
                    .addCapability(android.net.NetworkCapabilities.NET_CAPABILITY_INTERNET)
                    .build()
            val callback =
                object : ConnectivityManager.NetworkCallback() {
                    override fun onAvailable(network: Network) {
                        networks.add(network)
                        state.value = true
                    }

                    override fun onLost(network: Network) {
                        networks.remove(network)
                        state.value = networks.isNotEmpty()
                    }

                    // 审查 #13：省流量 / 后台受限时网络虽在但本应用被拦截，按不可用计；解除后恢复。
                    override fun onBlockedStatusChanged(
                        network: Network,
                        blocked: Boolean,
                    ) {
                        if (blocked) networks.remove(network) else networks.add(network)
                        state.value = networks.isNotEmpty()
                    }
                }
            // 注册后系统会为现有网络逐个回调 onAvailable；先按当前是否有活动网络给初值。
            state.value = runCatching { manager.activeNetwork != null }.getOrDefault(true)
            runCatching { manager.registerNetworkCallback(request, callback) }
                .onSuccess { installed = true }
                .onFailure { AppLog.w("realtime", "network availability callback register failed", it) }
        }
    }
}

/** 订阅实时连接状态与网络可用性，得出当前提示（[status] 为空时恒为 Hidden）。 */
@Composable
fun rememberV4ConnectionBanner(status: Flow<WebSocketConnectionStatus>?): V4ConnectionBanner {
    val context = LocalContext.current
    val banner by produceState(V4ConnectionBanner.Hidden, status) {
        if (status == null) {
            value = V4ConnectionBanner.Hidden
            return@produceState
        }
        V4NetworkAvailability.install(context)
        val tracker = V4ConnectionBannerTracker()
        combine(status, V4NetworkAvailability.available) { s, online -> s to online }
            .collectLatest { (s, online) ->
                val result = tracker.update(s, online)
                value = result.banner
                val recheck = result.recheckAfterMillis ?: return@collectLatest
                // 宽限期到点仍是同一状态（状态变化会取消这里）：直接显示“连接中”。只等一次，不按墙钟反复重算，
                // 避免测试 / 虚拟时钟下与 System.currentTimeMillis 不一致时空转。
                delay(recheck)
                value = v4ConnectionBanner(networkAvailable = online, authenticated = false, unauthenticatedForMillis = V4_CONNECTING_GRACE_MILLIS)
            }
    }
    return banner
}

/** 提示文案；Hidden 返回 null。 */
@Composable
fun v4ConnectionBannerText(banner: V4ConnectionBanner): String? =
    when (banner) {
        V4ConnectionBanner.Hidden -> null
        V4ConnectionBanner.Connecting -> appString(R.string.v4_011m_conn_connecting)
        V4ConnectionBanner.WaitingForNetwork -> appString(R.string.v4_011m_conn_waiting)
    }

/** 加载圈 + 文案（原型 `.cl-conn` / `small.conn`）。 */
@Composable
fun V4ConnectionStatusLabel(
    text: String,
    style: TextStyle,
    color: androidx.compose.ui.graphics.Color,
    spinnerSize: Dp,
    gap: Dp,
    modifier: Modifier = Modifier,
) {
    Row(
        modifier.testTag("connection-status"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(gap),
    ) {
        V4Spinner(size = spinnerSize, strokeWidth = if (spinnerSize < 12.dp) 1.6.dp else 2.dp, color = color)
        Text(text, style = style, color = color, maxLines = 1)
    }
}
