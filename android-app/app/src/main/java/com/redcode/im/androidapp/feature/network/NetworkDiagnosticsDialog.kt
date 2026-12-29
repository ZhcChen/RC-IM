package com.redcode.im.androidapp.feature.network

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.systemBarsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import kotlinx.coroutines.launch
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.redcode.im.androidapp.BuildConfig
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.feature.system.V4SysPrimaryButton
import com.redcode.im.androidapp.feature.system.V4SysSection
import com.redcode.im.androidapp.network.DiagnosticsEnvironment
import com.redcode.im.androidapp.network.NetworkDiagnosticEvent
import com.redcode.im.androidapp.network.NetworkDiagnostics
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4BackButton
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.TimeZone

/** 读取当前环境并生成诊断报告；不含账号、令牌或聊天内容。 */
internal fun buildCurrentNetworkReport(diagnostics: NetworkDiagnostics = NetworkDiagnostics.instance): String =
    diagnostics.buildReport(
        DiagnosticsEnvironment.current(
            appVersionName = BuildConfig.VERSION_NAME,
            appVersionCode = BuildConfig.VERSION_CODE,
            apiBaseUrl = BuildConfig.REDCODE_API_BASE_URL,
        ),
    )

/** “最近请求”的一行：成功 / 失败、`GET host/path`、`200 · 120 ms · 09:41:05`。 */
internal data class NetworkDiagnosticRow(val ok: Boolean, val title: String, val detail: String)

/** 探测结果的一行摘要：是否可达 + 本地化文案（耗时、HTTP 状态或失败归类）。 */
internal fun healthProbeSummary(result: HealthProbeResult): Pair<Boolean, String> =
    when (result) {
        is HealthProbeResult.Reachable -> true to AppText.string(R.string.v4_t052_netdiag_probe_ok, result.durationMs)
        is HealthProbeResult.HttpError -> false to AppText.string(R.string.v4_t052_netdiag_probe_http, result.statusCode, result.durationMs)
        is HealthProbeResult.Unreachable -> false to AppText.string(R.string.v4_t052_netdiag_probe_failed, result.cause.label)
    }

/** 最近请求，新的在前，最多 [limit] 条（011 T031 网络诊断页）。 */
internal fun networkDiagnosticRows(
    events: List<NetworkDiagnosticEvent>,
    limit: Int = 20,
    timeZone: TimeZone = TimeZone.getDefault(),
): List<NetworkDiagnosticRow> {
    val clock = SimpleDateFormat("HH:mm:ss", Locale.ROOT).apply { this.timeZone = timeZone }
    return events.asReversed().take(limit).map { event ->
        val status = event.statusCode?.toString() ?: event.cause?.name ?: "-"
        NetworkDiagnosticRow(
            ok = event.succeeded,
            title = "${event.method} ${event.host}${event.path}",
            detail = listOf(status, "${event.durationMs} ms", clock.format(Date(event.timeMillis))).joinToString(" · "),
        )
    }
}

/**
 * 网络诊断（011 T031 v4 页面，原型 `settings/network`）：说明头、API 地址、最近请求、可复制的诊断报告。
 * 以全屏对话框打开（登录页与设置都用）；报告在每次打开时重新生成。
 */
@Composable
fun NetworkDiagnosticsDialog(
    onDismiss: () -> Unit,
    diagnostics: NetworkDiagnostics = NetworkDiagnostics.instance,
) {
    Dialog(onDismissRequest = onDismiss, properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false)) {
        NetworkDiagnosticsPage(onDismiss, diagnostics)
    }
}

@Composable
internal fun NetworkDiagnosticsPage(onDismiss: () -> Unit, diagnostics: NetworkDiagnostics = NetworkDiagnostics.instance) {
    val colors = V4Theme.colors
    var probeRuns by remember { mutableStateOf(0) }
    // 探测结束后报告与“最近请求”一起重新生成，包含本次 /healthz 记录。
    val report = remember(probeRuns) { buildCurrentNetworkReport(diagnostics) }
    val rows = remember(probeRuns) { networkDiagnosticRows(diagnostics.snapshot()) }
    val context = LocalContext.current
    var copied by remember { mutableStateOf(false) }
    val probe = remember { NetworkHealthProbe(BuildConfig.REDCODE_API_BASE_URL) }
    var probing by remember { mutableStateOf(false) }
    var probeResult by remember { mutableStateOf<HealthProbeResult?>(null) }
    val scope = rememberCoroutineScope()
    Column(Modifier.fillMaxSize().background(colors.groupedBackground).systemBarsPadding().testTag("network-diagnostics-dialog")) {
        V4TopBar(
            title = appString(R.string.network_diagnostics),
            style = V4TopBarStyle.Grouped,
            navigation = { V4BackButton(onDismiss, Modifier.testTag("network-diagnostics-close")) },
        )
        Column(Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()).padding(bottom = 24.dp)) {
            Column(Modifier.fillMaxWidth().padding(horizontal = 32.dp, vertical = 12.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                Box(Modifier.size(64.dp).background(colors.accentSoft, CircleShape), contentAlignment = Alignment.Center) {
                    V4Icon(R.drawable.v4_ic_wifi, contentDescription = null, size = 30.dp, tint = colors.accent)
                }
                Text(
                    appString(R.string.network_diagnostics_intro),
                    style = V4Theme.typography.sm.copy(lineHeight = 20.sp),
                    color = colors.textSecondary,
                    textAlign = TextAlign.Center,
                    modifier = Modifier.padding(top = 12.dp),
                )
            }
            V4SysSection {
                Row(Modifier.fillMaxWidth().heightIn(min = 46.dp).padding(horizontal = 14.dp), verticalAlignment = Alignment.CenterVertically) {
                    Text(appString(R.string.v4_netdiag_api_address), style = V4Theme.typography.md, color = colors.text, modifier = Modifier.weight(1f))
                    Text(
                        BuildConfig.REDCODE_API_BASE_URL,
                        style = V4Theme.typography.sm,
                        color = colors.textSecondary,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.padding(start = 12.dp).weight(1.4f, fill = false),
                    )
                }
            }
            // 011 T052（AR2）：主动探测 `GET /healthz`，登录前或断线时一键判断服务端是否可达。
            V4SysSection(title = appString(R.string.v4_t052_netdiag_probe_section), modifier = Modifier.padding(top = 8.dp)) {
                val summary = probeResult?.let(::healthProbeSummary)
                Text(
                    text = if (probing) appString(R.string.v4_t052_netdiag_probe_running) else summary?.second ?: appString(R.string.v4_t052_netdiag_probe_hint),
                    style = V4Theme.typography.sm,
                    color =
                        when {
                            probing || summary == null -> colors.textSecondary
                            summary.first -> colors.success
                            else -> colors.danger
                        },
                    modifier = Modifier.padding(horizontal = 14.dp, vertical = 10.dp).testTag("network-diagnostics-probe-result"),
                )
            }
            V4SysPrimaryButton(
                text = appString(R.string.v4_t052_netdiag_probe_action),
                onClick = {
                    if (probing) return@V4SysPrimaryButton
                    probing = true
                    scope.launch {
                        try {
                            probeResult = probe.run()
                        } finally {
                            probing = false
                            probeRuns++
                        }
                    }
                },
                loading = probing,
                enabled = !probing,
                ghost = true,
                icon = R.drawable.v4_ic_wifi,
                tag = "network-diagnostics-probe",
                modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
            )
            V4SysSection(title = appString(R.string.v4_netdiag_recent), modifier = Modifier.padding(top = 8.dp)) {
                if (rows.isEmpty()) {
                    Text(
                        appString(R.string.v4_netdiag_empty),
                        style = V4Theme.typography.md,
                        color = colors.textSecondary,
                        modifier = Modifier.padding(horizontal = 14.dp, vertical = 12.dp).testTag("network-diagnostics-empty"),
                    )
                }
                rows.forEach { row ->
                    Row(
                        Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 8.dp),
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        V4Icon(
                            if (row.ok) R.drawable.v4_ic_check_circle else R.drawable.v4_ic_x_circle,
                            contentDescription = appString(if (row.ok) R.string.v4_netdiag_ok else R.string.v4_netdiag_failed),
                            size = 18.dp,
                            tint = if (row.ok) colors.success else colors.danger,
                        )
                        Column(Modifier.weight(1f)) {
                            Text(row.title, style = V4Theme.typography.sm, color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis)
                            Text(row.detail, style = V4Theme.typography.xs, color = colors.textSecondary)
                        }
                    }
                }
            }
            V4SysSection(title = appString(R.string.network_diagnostics_copy), modifier = Modifier.padding(top = 8.dp)) {
                SelectionContainer {
                    Text(
                        text = report,
                        fontFamily = FontFamily.Monospace,
                        fontSize = 11.sp,
                        lineHeight = 15.sp,
                        color = colors.text,
                        modifier = Modifier.padding(horizontal = 14.dp, vertical = 10.dp).testTag("network-diagnostics-report"),
                    )
                }
            }
            V4SysPrimaryButton(
                text = appString(if (copied) R.string.network_diagnostics_copied else R.string.network_diagnostics_copy),
                onClick = {
                    val clipboard = context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
                    clipboard?.setPrimaryClip(ClipData.newPlainText("Chatly network diagnostics", report))
                    copied = true
                },
                icon = R.drawable.v4_ic_copy,
                tag = "network-diagnostics-copy",
                modifier = Modifier.padding(horizontal = 16.dp, vertical = 20.dp),
            )
        }
    }
}
