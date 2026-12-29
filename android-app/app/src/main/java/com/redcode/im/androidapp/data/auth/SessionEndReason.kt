package com.redcode.im.androidapp.data.auth

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.network.NetworkFailure

/**
 * 被动退出登录的原因（011 T044，对齐共享层 018 T091 `SessionEndReason`）。登录页顶部按原因显示一行提示。
 *
 * 服务端口径（`api/src/handlers/auth.rs` `refresh_token`、`services/refresh_tokens.rs`、`error.rs`）：
 * - 刷新 401 / 40002：刷新令牌过期、设备被撤销、其他设备踢下线、改密码撤销（服务端不区分）→ [Revoked]；
 * - 刷新 403 / 40301：账号已封禁 → [Banned]；
 * - 刷新 404（40401 用户不存在 / 40410 已删号）→ [AccountDeleted]；
 * - 其它 403 / 404（无业务码或业务码不符，多为网关 / WAF / 切流）→ 暂时失败，保留会话；
 * - 本地没有刷新令牌 → [Expired]。
 */
enum class SessionEndReason(val titleRes: Int, val bodyRes: Int) {
    Expired(R.string.auth_session_expired_title, R.string.auth_session_expired_body),
    Revoked(R.string.auth_session_revoked_title, R.string.auth_session_revoked_body),
    Banned(R.string.auth_account_banned_title, R.string.auth_account_banned_session_body),
    AccountDeleted(R.string.auth_account_deleted_title, R.string.auth_account_deleted_session_body),
    ;

    companion object {
        const val ACCOUNT_DELETED_CODE = 40410
        const val BANNED_CODE = 40301

        /** `AppError::NotFound`（刷新时“用户不存在或已被删除”）。 */
        const val USER_NOT_FOUND_CODE = 40401

        /** 访问令牌失效类业务码（`AppError::Unauthorized / InvalidToken / TokenExpired`）；其它 401（如 40004 密码错误）不刷新。 */
        val TOKEN_ERROR_CODES = setOf(40001, 40002, 40003)

        /** 带令牌的请求 401 是否属于令牌失效（中间件裸 401 无业务码，也算）。 */
        fun isTokenRejection(statusCode: Int, code: Int?): Boolean = statusCode == 401 && (code == null || code in TOKEN_ERROR_CODES)

        /**
         * 刷新失败是否表示会话不可恢复；返回 null 表示暂时失败（离线、超时、5xx、429），保留会话。
         * [accountDeletedHint]：原请求 401 的文案是“用户不存在或已被删除”（删号后旧令牌被拦截）。
         */
        fun fromRefreshFailure(error: Throwable, accountDeletedHint: Boolean = false): SessionEndReason? {
            val failure = error as? NetworkFailure ?: return null
            // 403 / 404 必须带服务端业务码：网关、CDN、WAF 返回的裸 403 / 404（无业务体或 HTML）只算暂时失败，保留会话。
            return when {
                failure.code == ACCOUNT_DELETED_CODE || (failure.statusCode == 404 && failure.code == USER_NOT_FOUND_CODE) -> AccountDeleted
                failure.statusCode == 403 && failure.code == BANNED_CODE -> Banned
                failure.statusCode == 401 -> if (accountDeletedHint) AccountDeleted else Revoked
                else -> null
            }
        }

        /** 删号后旧令牌被拦截的服务端文案（中文原文与 `X-App-Lang: es` 改写后的西语）。 */
        private val DELETED_ACCOUNT_TOKEN_MESSAGES =
            listOf("用户不存在或已被删除", "El usuario no existe o ha sido eliminado")

        fun isDeletedAccountTokenMessage(message: String?): Boolean {
            val text = message?.trim().orEmpty()
            return text.isNotEmpty() && DELETED_ACCOUNT_TOKEN_MESSAGES.any { text.contains(it, ignoreCase = true) }
        }

        /** 封禁文案（登录 / 刷新 403，`handlers/auth.rs`），中文原文与西语改写。 */
        private val BANNED_MESSAGES =
            listOf("账户已被封禁", "La cuenta ha sido bloqueada")

        fun isBannedMessage(message: String?): Boolean {
            val text = message?.trim().orEmpty()
            return text.isNotEmpty() && BANNED_MESSAGES.any { text.contains(it, ignoreCase = true) }
        }
    }
}
