package com.redcode.im.androidapp.feature.discover

import androidx.annotation.DrawableRes
import androidx.annotation.StringRes
import com.redcode.im.androidapp.R

// v4 我的二维码、扫码登录确认的纯显示逻辑（011 T031 收尾）：只把 v3 状态映射成显示内容，不改 ViewModel 行为。

/** 扫码登录确认页的显示阶段（原型 `qr-login` / `qr-login/success` / `expired` / `denied` / `error`）。 */
sealed interface V4QrLoginStage {
    data object Loading : V4QrLoginStage

    data object Pending : V4QrLoginStage

    /** 结果态（已确认 / 已拒绝 / 已过期）：图标、标题、说明与插桩标签沿用 v3。 */
    data class Result(
        @param:DrawableRes val icon: Int,
        @param:StringRes val title: Int,
        @param:StringRes val text: Int,
        val tag: String,
        val danger: Boolean = false,
    ) : V4QrLoginStage

    /** 加载失败：说明优先用接口返回的错误文案。 */
    data class Failed(val message: String?) : V4QrLoginStage
}

fun v4QrLoginStage(state: QrLoginConfirmUiState): V4QrLoginStage =
    when (state.phase) {
        QrConfirmPhase.Loading -> V4QrLoginStage.Loading
        QrConfirmPhase.Pending -> V4QrLoginStage.Pending
        QrConfirmPhase.Confirmed ->
            V4QrLoginStage.Result(R.drawable.v4_ic_check, R.string.login_confirmed, R.string.desktop_now_signed_in, "qr-confirm-success")
        QrConfirmPhase.Rejected ->
            V4QrLoginStage.Result(R.drawable.v4_ic_close, R.string.login_rejected, R.string.login_request_invalid, "qr-confirm-rejected", danger = true)
        QrConfirmPhase.Expired ->
            V4QrLoginStage.Result(R.drawable.v4_ic_clock, R.string.login_request_expired, R.string.qr_expired_rescan, "qr-confirm-expired")
        QrConfirmPhase.Error -> V4QrLoginStage.Failed(state.errorMessage?.takeIf { it.isNotBlank() })
    }

/** 拒绝按钮文案：提交中显示“处理中”。 */
@StringRes
fun v4QrLoginRejectLabel(isSubmitting: Boolean): Int = if (isSubmitting) R.string.processing else R.string.reject

/** 我的二维码：账号显示为 `@账号`；账号为空时不显示这一行。 */
fun v4MyQrHandle(accountName: String): String? = accountName.trim().takeIf { it.isNotEmpty() }?.let { "@$it" }
