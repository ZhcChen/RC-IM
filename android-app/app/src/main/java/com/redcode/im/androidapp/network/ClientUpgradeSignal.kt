package com.redcode.im.androidapp.network

import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

/**
 * “服务端要求升级客户端”的进程内信号（011 FR-052 / T031，口径同 iOS `ClientUpgradeSignal`）。
 *
 * 服务端启用 `min_supported_build.android` 后，构建号过低的请求返回 HTTP 426 / `code = 42601`
 * （WebSocket 握手同样 426）。各仓库各自持有 [APIClient]，没有统一的错误出口，所以由 [APIClient]
 * 与 WebSocket 连接器在识别到升级错误时 [raise]，更新控制器订阅后显示强制更新阻断页。
 */
class ClientUpgradeSignal {
    private val _raised = MutableStateFlow(false)

    /** 是否收到过升级要求（[reset] 之前一直为 true）。 */
    val raised: StateFlow<Boolean> = _raised.asStateFlow()

    fun raise() {
        _raised.value = true
    }

    /** 重新检查确认没有可更新版本时清除；下一次 426 会再次触发。 */
    fun reset() {
        _raised.value = false
    }

    companion object {
        val shared = ClientUpgradeSignal()
    }
}
