package com.redcode.im.androidapp.ui.i18n

import androidx.annotation.StringRes
import androidx.compose.runtime.Composable
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.network.DisplayError
import com.redcode.im.androidapp.network.NetworkErrorKind

@StringRes
fun DisplayError.networkStringRes(): Int? = when (network?.kind) {
    NetworkErrorKind.Connection -> R.string.network_unstable
    NetworkErrorKind.Timeout -> R.string.network_request_timeout
    NetworkErrorKind.ServiceUnavailable -> R.string.service_unavailable
    null -> null
}

/** 非 Composable 版本：网络类错误按类别映射，业务文案经 [localizeServerFailure]（按业务码 / 原文语言本地化，含 CJK 兜底），不外露中文。 */
fun DisplayError.localizedMessage(): String =
    networkStringRes()?.let { AppText.string(it) } ?: localizeServerFailure(statusCode, code, message, fallback).orEmpty()

@Composable
fun DisplayError.localizedText(): String =
    networkStringRes()?.let { appString(it) } ?: localizeServerFailure(statusCode, code, message, fallback).orEmpty()
