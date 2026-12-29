package com.redcode.im.androidapp.feature.settings.v4

import android.content.ActivityNotFoundException
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.logging.AppLog
import com.redcode.im.androidapp.core.logging.DiagnosticLogs
import com.redcode.im.androidapp.core.logging.LOG_EXPORT_DEFAULT_DAYS
import com.redcode.im.androidapp.core.logging.LOG_EXPORT_MAX_DAYS
import com.redcode.im.androidapp.core.logging.LOG_EXPORT_MIN_DAYS
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4Theme
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.launch

/** 导出状态（纯数据，便于单测）。 */
internal sealed interface V4DiagLogsStatus {
    data object Idle : V4DiagLogsStatus

    data object Exporting : V4DiagLogsStatus

    /** 已交给系统分享面板。 */
    data class Shared(val fileCount: Int) : V4DiagLogsStatus

    data object Failed : V4DiagLogsStatus

    data object NoShareTarget : V4DiagLogsStatus
}

/** 天数步进：夹在 1–30。 */
internal fun v4DiagLogsStep(days: Int, delta: Int): Int = (days + delta).coerceIn(LOG_EXPORT_MIN_DAYS, LOG_EXPORT_MAX_DAYS)

/**
 * 「关于 → 诊断日志」（T040）：导出天数（默认 7，1–30）+ 导出按钮；生成
 * `Chatly-logs-<version>-<build>-<yyyyMMdd-HHmm>.zip`（`summary.txt` + 所选日志），经 FileProvider 交给系统分享。
 * 文件日志未启用（[DiagnosticLogs.current] 为 null）时整个分组不显示。
 */
@Composable
internal fun V4DiagnosticLogsSection(logs: DiagnosticLogs? = DiagnosticLogs.current) {
    if (logs == null) return
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    var days by remember { mutableIntStateOf(LOG_EXPORT_DEFAULT_DAYS) }
    var status by remember { mutableStateOf<V4DiagLogsStatus>(V4DiagLogsStatus.Idle) }
    val exporting = status == V4DiagLogsStatus.Exporting
    val chooserTitle = appString(R.string.v4_diag_logs_share_title)
    val colors = V4Theme.colors
    val footer =
        when (val current = status) {
            V4DiagLogsStatus.Failed -> appString(R.string.v4_diag_logs_failed)
            V4DiagLogsStatus.NoShareTarget -> appString(R.string.v4_diag_logs_no_share_app)
            is V4DiagLogsStatus.Shared -> appString(R.string.v4_diag_logs_ready, current.fileCount)
            else -> appString(R.string.v4_diag_logs_footer, LOG_EXPORT_MIN_DAYS, LOG_EXPORT_MAX_DAYS)
        }
    val footerError = status == V4DiagLogsStatus.Failed || status == V4DiagLogsStatus.NoShareTarget
    V4Section(title = appString(R.string.v4_diag_logs_title), modifier = Modifier.testTag("diag-logs-section")) {
        Row(
            Modifier
                .fillMaxWidth()
                .heightIn(min = V4Theme.dimens.cellMinHeight)
                .padding(horizontal = V4Theme.dimens.cellPadding),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            Text(appString(R.string.v4_diag_logs_days), style = V4Theme.typography.md, color = colors.text, modifier = Modifier.weight(1f))
            V4DiagStepButton(
                icon = R.drawable.v4_ic_dp_minus,
                description = appString(R.string.v4_diag_logs_fewer_days),
                enabled = !exporting && days > LOG_EXPORT_MIN_DAYS,
                tag = "diag-logs-days-minus",
                onClick = { days = v4DiagLogsStep(days, -1) },
            )
            Text(
                days.toString(),
                style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                color = colors.text,
                textAlign = TextAlign.Center,
                modifier = Modifier.widthIn(min = 28.dp).testTag("diag-logs-days-value"),
            )
            V4DiagStepButton(
                icon = R.drawable.v4_ic_plus,
                description = appString(R.string.v4_diag_logs_more_days),
                enabled = !exporting && days < LOG_EXPORT_MAX_DAYS,
                tag = "diag-logs-days-plus",
                onClick = { days = v4DiagLogsStep(days, 1) },
            )
        }
        V4AcctCenterAction(
            text = appString(if (exporting) R.string.v4_diag_logs_exporting else R.string.v4_diag_logs_export),
            onClick = {
                if (exporting) return@V4AcctCenterAction
                status = V4DiagLogsStatus.Exporting
                scope.launch {
                    status =
                        try {
                            val file = logs.exportForShare(days)
                            try {
                                context.startActivity(DiagnosticLogs.shareIntent(file, chooserTitle))
                                AppLog.i("log", "share sheet opened files=${file.fileCount}")
                                V4DiagLogsStatus.Shared(file.fileCount)
                            } catch (error: ActivityNotFoundException) {
                                AppLog.w("log", "share sheet unavailable", error)
                                V4DiagLogsStatus.NoShareTarget
                            }
                        } catch (error: CancellationException) {
                            throw error
                        } catch (_: Throwable) {
                            // exportForShare 已写失败日志。
                            V4DiagLogsStatus.Failed
                        }
                }
            },
            modifier = Modifier.testTag("diag-logs-export"),
        )
    }
    Text(
        footer,
        style = V4Theme.typography.xs,
        color = if (footerError) colors.danger else colors.textSecondary,
        modifier =
            Modifier
                .fillMaxWidth()
                .padding(start = 32.dp, end = 32.dp, top = 6.dp, bottom = 14.dp)
                .testTag("diag-logs-footer"),
    )
}

@Composable
private fun V4DiagStepButton(
    icon: Int,
    description: String,
    enabled: Boolean,
    tag: String,
    onClick: () -> Unit,
) {
    val colors = V4Theme.colors
    Box(
        Modifier
            .size(30.dp)
            .alpha(if (enabled) 1f else 0.35f)
            .background(colors.accent.copy(alpha = 0.12f), CircleShape)
            .clickable(remember { MutableInteractionSource() }, indication = null, enabled = enabled, role = Role.Button, onClick = onClick)
            .semantics { contentDescription = description }
            .testTag(tag),
        contentAlignment = Alignment.Center,
    ) {
        V4Icon(icon, contentDescription = null, size = 16.dp, tint = colors.accent)
    }
}
