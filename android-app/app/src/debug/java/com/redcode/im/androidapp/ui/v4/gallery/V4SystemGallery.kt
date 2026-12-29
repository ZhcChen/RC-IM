package com.redcode.im.androidapp.ui.v4.gallery

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.feature.auth.AuthRestoringScreen
import com.redcode.im.androidapp.feature.discover.ScanSurface
import com.redcode.im.androidapp.feature.discover.ScanVisualState
import com.redcode.im.androidapp.feature.network.NetworkDiagnosticsPage
import com.redcode.im.androidapp.feature.permissions.PermissionRecoveryPrompt
import com.redcode.im.androidapp.feature.settings.v4.V4AcctScaffold
import com.redcode.im.androidapp.feature.system.V4PermissionGuide
import com.redcode.im.androidapp.feature.system.V4PermissionGuidePage
import com.redcode.im.androidapp.feature.system.V4PermissionKind
import com.redcode.im.androidapp.feature.system.V4PermissionRecoveryBanner
import com.redcode.im.androidapp.feature.system.V4PermissionState
import com.redcode.im.androidapp.network.NetworkDiagnostics
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4ContentPhase
import com.redcode.im.androidapp.ui.v4.V4ContentStateView
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.update.AppUpdateInfo
import com.redcode.im.androidapp.update.ForcedUpdateOverlay
import com.redcode.im.androidapp.update.OptionalUpdateDialog
import com.redcode.im.androidapp.update.UpdateFailureReason
import com.redcode.im.androidapp.update.UpdateState
import java.io.File
import java.io.IOException

/**
 * 系统页预览（011 T031，仅 debug）：真实运行时难以稳定复现的状态（可选 / 强制更新、权限引导、扫码外框、
 * 空 / 错 / 加载态、网络诊断）用演示数据直接渲染同一批生产组件，供与原型截图对照。
 * 启动：`--es page system --es sys <场景>`，场景见 [SystemGalleryPage] 的 when 分支。
 */
@Composable
internal fun SystemGalleryPage(sys: String) {
    val info =
        AppUpdateInfo(
            id = "demo",
            version = "2.5.0",
            buildNumber = 130,
            mandatory = sys.startsWith("update-forced") || sys == "update-downloading" || sys == "update-ready" || sys == "update-failed",
            checksum = "00",
            fileSize = 90_596_966,
            downloadUrl = null,
            releaseNotes = "- Stickers y emojis animados nuevos\n- Vista previa de enlaces\n- Carpetas de chat personalizadas\n- Correcciones de estabilidad",
        )
    when (sys) {
        "boot" -> AuthRestoringScreen()
        "update-optional" -> Backdrop { OptionalUpdateDialog(UpdateState.Available(info), info, {}, {}, {}, {}) }
        "update-optional-downloading" -> Backdrop { OptionalUpdateDialog(UpdateState.Downloading(info, 33_000_000, info.fileSize), info, {}, {}, {}, {}) }
        "update-forced" -> Backdrop { ForcedUpdateOverlay(UpdateState.Available(info), info, "2.4.9", {}, {}, {}, {}) }
        "update-downloading" -> Backdrop { ForcedUpdateOverlay(UpdateState.Downloading(info, 33_520_000, info.fileSize), info, "2.4.9", {}, {}, {}, {}) }
        "update-ready" -> Backdrop { ForcedUpdateOverlay(UpdateState.Ready(info, File("demo.apk")), info, "2.4.9", {}, {}, {}, {}) }
        "update-failed" -> Backdrop { ForcedUpdateOverlay(UpdateState.Failed(UpdateFailureReason.ChecksumMismatch, info), info, "2.4.9", {}, {}, {}, {}) }
        "update-unsupported" -> Backdrop { ForcedUpdateOverlay(UpdateState.Idle, null, "2.4.9", {}, {}, {}, {}) }
        "perm-notify" -> Guide(V4PermissionKind.Notification, V4PermissionState.NotDetermined)
        "perm-notify-blocked" -> Guide(V4PermissionKind.Notification, V4PermissionState.Denied)
        "perm-camera" -> Guide(V4PermissionKind.Camera, V4PermissionState.NotDetermined)
        "perm-camera-blocked" -> Guide(V4PermissionKind.Camera, V4PermissionState.Denied)
        "perm-mic-blocked" -> Guide(V4PermissionKind.Microphone, V4PermissionState.Denied)
        "perm-mic-banner" ->
            Page("Chat") {
                V4PermissionRecoveryBanner(
                    prompt = PermissionRecoveryPrompt(appString(R.string.g1_perm_microphone_blocked), appString(R.string.g1_perm_open_settings), opensAppSettings = true),
                    kind = V4PermissionKind.Microphone,
                    testTagPrefix = "microphone-permission",
                    onAction = {},
                    onDismiss = {},
                )
            }
        "state-empty" -> StatePage(V4ContentPhase.Empty)
        "state-error" -> StatePage(V4ContentPhase.Error(appString(R.string.network_unstable)))
        "state-loading" -> StatePage(V4ContentPhase.Loading)
        "scan" -> Scan(ScanVisualState.Scanning)
        "scan-recognizing" -> Scan(ScanVisualState.Recognizing)
        "scan-denied" -> Scan(ScanVisualState.CameraDenied)
        "scan-denied-blocked" -> Scan(ScanVisualState.CameraDenied, blocked = true)
        "scan-invalid" -> Scan(ScanVisualState.NotRecognized)
        "scan-login" -> Scan(ScanVisualState.LoginRecognized)
        "netdiag" -> {
            val diagnostics = remember {
                NetworkDiagnostics().apply {
                    val now = System.currentTimeMillis()
                    recordSuccess("GET", "http://127.0.0.1:8010/settings/general", 200, 42, now - 60_000)
                    recordSuccess("POST", "http://127.0.0.1:8010/auth/login", 200, 180, now - 50_000)
                    recordFailure("GET", "http://127.0.0.1:8010/rooms", IOException("Failed to connect to /127.0.0.1:8010"), 3_000, now - 20_000)
                }
            }
            NetworkDiagnosticsPage(onDismiss = {}, diagnostics = diagnostics)
        }
        else -> AuthRestoringScreen()
    }
}

/** 更新弹层背后的示意页面（原型 `appBackdrop`：会话列表）。 */
@Composable
private fun Backdrop(overlay: @Composable androidx.compose.foundation.layout.BoxScope.() -> Unit) {
    Box(Modifier.fillMaxSize().background(V4Theme.colors.bg)) {
        Column(Modifier.fillMaxSize().statusBarsPadding()) {
            V4TopBar(title = "Chats")
            listOf("Ana López", "Miguel Torres", "Equipo Ventas", "Sofía Díaz", "Jorge Pérez", "Lucía Gómez").forEach { name ->
                V4ListRow(label = name, subtitle = "Hola, ¿cómo va todo?", leading = { com.redcode.im.androidapp.ui.v4.V4Avatar(name, size = 52.dp) })
            }
        }
        overlay()
    }
}

@Composable
private fun Guide(kind: V4PermissionKind, state: V4PermissionState) {
    val guide = V4PermissionGuide.make(kind, state) ?: return
    V4PermissionGuidePage(guide = guide, onAction = {}, onDismiss = {})
}

@Composable
private fun Page(title: String, content: @Composable () -> Unit) {
    V4AcctScaffold(title = title, onBack = {}) {
        Spacer(Modifier.height(8.dp))
        content()
    }
}

@Composable
private fun StatePage(phase: V4ContentPhase) {
    Page(appString(R.string.g1_my_favorites)) {
        V4ContentStateView(
            phase = phase,
            emptyTitle = appString(R.string.g1_no_favorites),
            emptyIcon = R.drawable.v4_ic_bookmark,
            emptyText = appString(R.string.g1_no_favorites_hint),
            errorTitle = appString(R.string.load_failed),
            onRetry = {},
        ) {
            V4Section { V4ListRow(label = "—") }
        }
    }
}

@Composable
private fun Scan(visual: ScanVisualState, blocked: Boolean = false) {
    ScanSurface(
        visual = visual,
        cameraBlocked = blocked,
        errorTitle = appString(R.string.qr_not_recognized),
        errorText = appString(R.string.qr_in_frame),
        torchOn = false,
        torchEnabled = true,
        onBack = {},
        onRequestCamera = {},
        onGallery = {},
        onTorch = {},
        onMyQr = {},
        onRetry = {},
        onOpenConfirm = {},
    ) { modifier ->
        if (visual != ScanVisualState.CameraDenied) {
            // 示意相机画面（原型 `.scan-cam`：暗色桌面 + 模糊物体）。
            Box(
                modifier.background(
                    Brush.linearGradient(listOf(Color(0xFF3A3A3C), Color(0xFF1C1C1E), Color.Black)),
                ),
            ) {
                Box(
                    Modifier
                        .fillMaxWidth()
                        .height(320.dp)
                        .background(Brush.radialGradient(listOf(Color.White.copy(alpha = 0.16f), Color.Transparent))),
                )
            }
        }
    }
}
