package com.redcode.im.androidapp.feature.auth

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.data.auth.SessionEndReason
import com.redcode.im.androidapp.network.ClientUpgradeRequiredException
import com.redcode.im.androidapp.network.NetworkErrorKind
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.network.networkErrorPresentation
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError

/** 登录 / 注册表单字段（本地校验错误显示在对应字段下方，011 T031）。 */
enum class AuthFormField { Account, Nickname, Password, Confirmation }

/** 提交失败的类别：本地校验落到字段，请求失败按原因显示顶部提示条（原型 `.st-auth-err`），口径同 iOS。 */
sealed interface AuthErrorKind {
    /** 本地校验未通过（不发请求）。 */
    data class Validation(val field: AuthFormField) : AuthErrorKind

    /** 账号或密码错误（HTTP 401）。 */
    data object Credentials : AuthErrorKind

    /** 断网 / 超时：提示条带“网络诊断”入口。 */
    data class Network(val timeout: Boolean) : AuthErrorKind

    /** 服务端要求升级客户端（426 / 42601），强制更新页会盖住登录页。 */
    data object UpgradeRequired : AuthErrorKind

    /** 账号已被封禁（登录 403 / 40301“账户已被封禁”，011 T044 对齐 T091）。 */
    data object Banned : AuthErrorKind

    /** 账号不存在或已被删除（登录 404 / 40410）。 */
    data object AccountDeleted : AuthErrorKind

    /** 其它服务端错误（文案沿用服务端业务文案的本地化）。 */
    data object Other : AuthErrorKind

    companion object {
        fun classify(error: Throwable, isRegistering: Boolean = false): AuthErrorKind {
            val causes = generateSequence(error) { it.cause }.take(8).toList()
            if (causes.any { it is ClientUpgradeRequiredException }) return UpgradeRequired
            val failure = causes.firstNotNullOfOrNull { it as? NetworkFailure }
            if (failure != null && !isRegistering) {
                if (failure.code == SessionEndReason.ACCOUNT_DELETED_CODE) return AccountDeleted
                // 登录接口的 403 只有封禁一种（`handlers/auth.rs`）；注册的 403 另有含义（如关闭注册），仍按其它处理。
                if (failure.statusCode == 403 &&
                    (failure.code == SessionEndReason.BANNED_CODE || SessionEndReason.isBannedMessage(failure.message))
                ) {
                    return Banned
                }
            }
            when (error.networkErrorPresentation()?.kind) {
                NetworkErrorKind.Connection -> return Network(timeout = false)
                NetworkErrorKind.Timeout -> return Network(timeout = true)
                else -> Unit
            }
            if (causes.any { it is NetworkFailure && it.statusCode == 401 }) return Credentials
            return Other
        }
    }
}

/** 请求失败时显示的文案：401 固定为“账号或密码错误”，断网 / 超时为网络提示，封禁 / 删号为专门说明，其它沿用服务端文案。 */
internal fun authFailureMessage(kind: AuthErrorKind, error: Throwable): String =
    when (kind) {
        AuthErrorKind.Credentials -> AppText.string(R.string.v4_auth_wrong_credentials)
        is AuthErrorKind.Network -> AppText.string(if (kind.timeout) R.string.network_request_timeout else R.string.network_unstable)
        AuthErrorKind.UpgradeRequired -> AppText.string(R.string.update_forced_body)
        AuthErrorKind.Banned ->
            AppText.string(R.string.auth_notice_format, AppText.string(R.string.auth_account_banned_title), AppText.string(R.string.auth_account_banned_login_body))
        AuthErrorKind.AccountDeleted ->
            AppText.string(
                R.string.auth_notice_format,
                AppText.string(R.string.auth_account_deleted_login_title),
                AppText.string(R.string.auth_account_deleted_login_body),
            )
        else -> localizeServerError(error) ?: AppText.string(R.string.g2_auth_failed)
    }
