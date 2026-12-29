package com.redcode.im.androidapp.data.auth

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthDevice
import com.redcode.im.androidapp.core.model.LoginHistoryRecord
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow

interface AuthRepository {
    val session: StateFlow<AuthSession?>

    suspend fun login(accountName: String, password: String): AuthSession

    suspend fun register(accountName: String, password: String, nickname: String = ""): AuthSession

    suspend fun restoreSession(): AuthSession? = session.value

    /**
     * 用失效的访问令牌换新令牌（REST 401 与 WS 握手被拒共用，单飞）。返回 null 表示会话不可恢复（已按原因结束会话）
     * 或会话已不存在；暂时失败抛出异常。[accountDeletedHint]：原请求 401 文案为“用户不存在或已被删除”。
     */
    suspend fun refreshAccessToken(staleToken: String, accountDeletedHint: Boolean = false): String? = null

    /** 最近一次被动退出的原因（011 T044）；手动退出、再次登录成功或用户提交登录时清空。 */
    val sessionEndReason: StateFlow<SessionEndReason?> get() = NO_SESSION_END_REASON

    /** 清空 [sessionEndReason]（登录页再次提交时收起提示）。 */
    fun clearSessionEndReason() = Unit

    /** 被动结束会话（WS `user_banned`、刷新被拒等）：只清会话、记录原因；不清本机聊天 / E2EE 数据。 */
    suspend fun endSession(reason: SessionEndReason) = logout()

    suspend fun updateProfile(nickname: String): AuthSession =
        throw UnsupportedOperationException("当前仓储不支持更新个人资料")

    suspend fun changePassword(currentPassword: String, newPassword: String): Unit =
        throw UnsupportedOperationException("当前仓储不支持修改密码")

    suspend fun deactivateAccount(): String =
        throw UnsupportedOperationException("当前仓储不支持注销账号")

    suspend fun listAuthDevices(): List<AuthDevice> =
        throw UnsupportedOperationException("当前仓储不支持登录设备")

    suspend fun revokeAuthDevice(deviceId: String): Unit =
        throw UnsupportedOperationException("当前仓储不支持撤销登录设备")

    suspend fun loginHistory(): List<LoginHistoryRecord> =
        throw UnsupportedOperationException("当前仓储不支持登录历史")

    suspend fun updateAvatar(bytes: ByteArray, contentType: String): AuthSession =
        throw UnsupportedOperationException("当前仓储不支持更新头像")

    suspend fun logout()
}

private val NO_SESSION_END_REASON: StateFlow<SessionEndReason?> = MutableStateFlow(null)
