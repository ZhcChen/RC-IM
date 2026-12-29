package com.redcode.im.androidapp.realtime

import com.redcode.im.androidapp.core.logging.AppLog
import com.redcode.im.androidapp.data.auth.AuthRepository
import com.redcode.im.androidapp.data.auth.SessionEndReason
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.coroutines.CancellationException

/**
 * 实时连接与会话之间的鉴权桥（016 FR-040）：
 * - [refresh]：用失效的访问令牌走 [AuthRepository.refreshAccessToken]（与 HTTP 401 共用同一条刷新路径与互斥），
 *   返回新令牌为 Refreshed；返回 null（刷新被拒，仓储已按 401/403/404 原因结束会话，或会话已不存在）为 Rejected；
 *   仓储未处理而抛出的 401、403/40301、404/40401、40410 也为 Rejected（011 T044：删号不再当暂时失败；
 *   审查 #2：不带业务码的 403/404 多来自网关 / WAF，按暂时失败）；
 *   其它异常（离线、超时、5xx）为 Failed。
 * - [endSessionIfCurrent]：刷新后仍被拒等无法恢复时结束会话回到登录。只清会话（[AuthRepository.endSession]），
 *   不清本机聊天/E2EE 数据，与手动退出的 logoutCleanup 区分；会话已换成别的令牌时不动。
 */
class RealtimeAuthBridge(private val authRepository: AuthRepository) {
    suspend fun refresh(staleToken: String): AccessTokenRefreshResult =
        try {
            authRepository.refreshAccessToken(staleToken)
                ?.takeIf { it.isNotBlank() }
                ?.let { AccessTokenRefreshResult.Refreshed(it) }
                ?: AccessTokenRefreshResult.Rejected
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (failure: NetworkFailure) {
            if (SessionEndReason.fromRefreshFailure(failure) != null) {
                AccessTokenRefreshResult.Rejected
            } else {
                AccessTokenRefreshResult.Failed
            }
        } catch (_: Exception) {
            AccessTokenRefreshResult.Failed
        }

    suspend fun endSessionIfCurrent(rejectedToken: String) {
        val current = authRepository.session.value ?: return
        if (current.tokens.accessToken != rejectedToken) return
        AppLog.w("realtime", "auth unrecoverable; ending session (local data kept)")
        authRepository.endSession(SessionEndReason.Revoked)
    }
}
