package com.redcode.im.androidapp.feature.discover

import android.os.Build
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.feature.settings.v4.V4AcctFootButton
import com.redcode.im.androidapp.feature.settings.v4.V4AcctNote
import com.redcode.im.androidapp.feature.settings.v4.V4AcctScaffold
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Button
import com.redcode.im.androidapp.ui.v4.V4ButtonKind
import com.redcode.im.androidapp.ui.v4.V4EmptyState
import com.redcode.im.androidapp.ui.v4.V4ErrorState
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Loading
import com.redcode.im.androidapp.ui.v4.V4Theme

/**
 * 扫码登录电脑端（v4 外观，原型 `qr-login` / `qr-login/success` / `qr-login/expired`，011 T031）：
 * 电脑图标 + 说明、安全提醒、确认登录 / 拒绝；结果态（已确认 / 已拒绝 / 已过期 / 加载失败）用 v4 空态。
 * 状态机、请求与错误文案沿用 [QrLoginConfirmViewModel]；接口不返回设备 / 地点 / 时间，因此不显示这些行与倒计时。
 */
@Composable
fun QrLoginConfirmScreen(
    viewModel: QrLoginConfirmViewModel,
    onBack: () -> Unit,
) {
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    V4AcctScaffold(
        title = appString(R.string.confirm_login),
        onBack = onBack,
        modifier = Modifier.testTag("qr-confirm-screen"),
        backTag = "qr-confirm-back",
    ) {
        when (val stage = v4QrLoginStage(state)) {
            V4QrLoginStage.Loading -> V4Loading(Modifier.padding(top = 48.dp).testTag("qr-confirm-loading"))
            V4QrLoginStage.Pending ->
                QrLoginPendingContent(
                    state = state,
                    onConfirm = { viewModel.confirm(deviceName = Build.MODEL, platform = "android") },
                    onReject = viewModel::reject,
                )
            is V4QrLoginStage.Result ->
                if (stage.danger) {
                    V4ErrorState(
                        title = appString(stage.title),
                        modifier = Modifier.testTag(stage.tag),
                        icon = stage.icon,
                        text = appString(stage.text),
                    )
                } else {
                    V4EmptyState(
                        title = appString(stage.title),
                        modifier = Modifier.testTag(stage.tag),
                        icon = stage.icon,
                        text = appString(stage.text),
                    )
                }
            is V4QrLoginStage.Failed ->
                Column(Modifier.fillMaxWidth().testTag("qr-confirm-error-state"), horizontalAlignment = Alignment.CenterHorizontally) {
                    V4ErrorState(
                        title = appString(R.string.login_request_load_failed),
                        text = stage.message ?: appString(R.string.login_request_load_failed),
                    )
                    V4Button(
                        appString(R.string.retry),
                        onClick = viewModel::refresh,
                        modifier = Modifier.padding(bottom = 24.dp).testTag("qr-confirm-retry"),
                    )
                }
        }
    }
}

/** 待确认（原型 `.ct-qrl-hero` + `.ct-qrl-warn` + `.kfoot`）。 */
@Composable
private fun QrLoginPendingContent(
    state: QrLoginConfirmUiState,
    onConfirm: () -> Unit,
    onReject: () -> Unit,
) {
    val colors = V4Theme.colors
    Column(Modifier.fillMaxWidth().testTag("qr-confirm-pending")) {
        Column(
            Modifier.fillMaxWidth().padding(start = 32.dp, end = 32.dp, top = 18.dp, bottom = 20.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            Box(
                Modifier
                    .padding(bottom = 14.dp)
                    .size(84.dp)
                    .background(colors.accentSoft, CircleShape)
                    .testTag("qr-device-mark"),
                contentAlignment = Alignment.Center,
            ) {
                V4Icon(R.drawable.v4_ic_ct_laptop, contentDescription = null, size = 40.dp, tint = colors.accent)
            }
            Text(
                appString(R.string.desktop_login_request),
                style = V4Theme.typography.xl.copy(fontWeight = FontWeight.Bold),
                color = colors.text,
                textAlign = TextAlign.Center,
            )
            Text(
                appString(R.string.desktop_login_summary),
                style = V4Theme.typography.sm,
                color = colors.textSecondary,
                textAlign = TextAlign.Center,
                modifier = Modifier.padding(top = 6.dp),
            )
        }
        V4AcctNote(
            text = appString(R.string.confirm_your_request) + "\n" + appString(R.string.do_not_confirm_unknown),
            warn = true,
        )
        state.errorMessage?.let {
            Text(
                it,
                style = V4Theme.typography.sm,
                color = colors.danger,
                textAlign = TextAlign.Center,
                modifier = Modifier.fillMaxWidth().padding(horizontal = 32.dp, vertical = 6.dp).testTag("qr-confirm-error"),
            )
        }
        V4AcctFootButton(
            text = appString(R.string.confirm_login),
            onClick = onConfirm,
            tag = "qr-confirm-confirm",
            enabled = !state.isSubmitting,
        )
        V4Button(
            text = appString(v4QrLoginRejectLabel(state.isSubmitting)),
            onClick = onReject,
            modifier = Modifier.padding(horizontal = 16.dp).fillMaxWidth().testTag("qr-confirm-reject"),
            kind = V4ButtonKind.Secondary,
            size = com.redcode.im.androidapp.ui.v4.V4ButtonSize.Large,
            enabled = !state.isSubmitting,
        )
        Text(
            appString(R.string.qr_confirm_reject_caption),
            style = V4Theme.typography.xs.copy(lineHeight = V4Theme.typography.xs.fontSize * 1.5f),
            color = colors.textSecondary,
            textAlign = TextAlign.Center,
            modifier = Modifier.fillMaxWidth().padding(start = 32.dp, end = 32.dp, top = 12.dp).testTag("qr-confirm-caption"),
        )
    }
}
