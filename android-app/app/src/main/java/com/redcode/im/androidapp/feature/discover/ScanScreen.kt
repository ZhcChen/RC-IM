package com.redcode.im.androidapp.feature.discover

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.ContextWrapper
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.ImageDecoder
import android.net.Uri
import android.os.Build
import android.provider.Settings
import android.view.Surface
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.annotation.DrawableRes
import androidx.camera.core.Camera
import androidx.camera.core.CameraSelector
import androidx.camera.core.ImageAnalysis
import androidx.camera.core.ImageProxy
import androidx.camera.core.Preview
import androidx.camera.lifecycle.ProcessCameraProvider
import androidx.camera.view.PreviewView
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.getValue
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.blur
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.PathFillType
import androidx.compose.ui.layout.boundsInWindow
import androidx.compose.ui.layout.positionInWindow
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.app.ActivityCompat
import androidx.core.content.ContextCompat
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.feature.system.V4PermissionState
import com.redcode.im.androidapp.feature.system.v4PermissionState
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.v4Glass
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * 扫一扫（011 T031，原型 `scan[/recognizing|/invalid|/denied]`，口径同 iOS `ScanView` 的 v4 外框）：
 * 全屏黑底 + 相机画面、透明顶栏、244 圆角取景框与框外遮罩、主色扫描线、识别中转圈，
 * 底部相册 / 手电筒 / 我的二维码玻璃圆钮；相机未授权、未识别时取景区换成深色玻璃提示卡，
 * 识别到登录二维码时底部弹出确认卡片。相机、识别与跳转逻辑不变。
 */
@Composable
fun ScanScreen(
    viewModel: ScanViewModel,
    onBack: () -> Unit,
    onOpenQrConfirm: (String) -> Unit,
    onOpenUserProfile: (ScannedUser) -> Unit = {},
    onOpenGroupInvite: (String) -> Unit = {},
    onOpenMyQr: (() -> Unit)? = null,
) {
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    var cameraPermissionGranted by remember { mutableStateOf(hasCameraPermission(context)) }
    var cameraPermissionDenied by remember { mutableStateOf(false) }
    var camera by remember { mutableStateOf<Camera?>(null) }
    var cameraBindingGeneration by remember { mutableStateOf(0) }
    val lifecycleOwner = LocalLifecycleOwner.current
    val cameraPermissionRequired = appString(R.string.scan_camera_permission_live)
    val torchUnavailable = appString(R.string.scan_torch_unavailable)
    val cameraUnavailable = appString(R.string.scan_no_camera)
    val imageReadFailed = appString(R.string.scan_image_read_failed)

    val galleryLauncher =
        rememberLauncherForActivityResult(ActivityResultContracts.GetContent()) { uri ->
            uri?.let { recognizeUri(context, scope, viewModel, it, imageReadFailed) }
        }
    val cameraPermissionLauncher =
        rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
            cameraPermissionGranted = granted
            cameraPermissionDenied = !granted
            if (granted) viewModel.reset() else viewModel.onDecodeFailure(cameraPermissionRequired)
        }
    val activity = context.findScanActivity()
    val cameraPermissionState =
        v4PermissionState(
            granted = cameraPermissionGranted,
            requestedBefore = cameraPermissionDenied,
            canAskAgain = activity != null && ActivityCompat.shouldShowRequestPermissionRationale(activity, Manifest.permission.CAMERA),
        )

    fun requestCameraAccess() {
        if (cameraPermissionState == V4PermissionState.Denied) {
            runCatching {
                context.startActivity(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:${context.packageName}")))
            }
        } else {
            cameraPermissionLauncher.launch(Manifest.permission.CAMERA)
        }
    }

    DisposableEffect(lifecycleOwner, context) {
        val observer = LifecycleEventObserver { _, event ->
            if (event == Lifecycle.Event.ON_RESUME) {
                val granted = hasCameraPermission(context)
                if (granted != cameraPermissionGranted) {
                    cameraPermissionGranted = granted
                    if (granted) viewModel.reset() else viewModel.onDecodeFailure(cameraPermissionRequired)
                }
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose { lifecycleOwner.lifecycle.removeObserver(observer) }
    }

    LaunchedEffect(Unit) {
        if (!cameraPermissionGranted) cameraPermissionLauncher.launch(Manifest.permission.CAMERA)
    }
    LaunchedEffect(state.scannedUser?.contact?.userId) {
        state.scannedUser?.let(onOpenUserProfile)
    }
    LaunchedEffect(state.groupInviteCode) {
        state.groupInviteCode?.let(onOpenGroupInvite)
    }
    LaunchedEffect(camera, state.torchOn) {
        camera?.cameraControl?.enableTorch(state.torchOn)
    }

    fun toggleTorch() {
        if (camera?.cameraInfo?.hasFlashUnit() == true) {
            viewModel.setTorchOn(!state.torchOn)
        } else {
            viewModel.onDecodeFailure(torchUnavailable)
        }
    }

    val retry = {
        if (cameraPermissionGranted) {
            viewModel.reset()
            cameraBindingGeneration += 1
        } else {
            requestCameraAccess()
        }
    }
    val visual = scanVisualState(
        cameraGranted = cameraPermissionGranted,
        phase = state.phase,
        isRecognizing = state.isRecognizing,
        hasResultTarget = state.scannedUser != null || state.groupInviteCode != null,
    )

    ScanSurface(
        visual = visual,
        cameraBlocked = cameraPermissionState == V4PermissionState.Denied,
        errorTitle = appString(if (state.errorKind == null || state.errorKind == ScanErrorKind.InvalidQr) R.string.qr_not_recognized else R.string.scan_user_failed_title),
        errorText = state.errorKind?.let { appString(it.messageRes()) } ?: state.errorMessage ?: appString(R.string.qr_in_frame),
        torchOn = state.torchOn,
        torchEnabled = camera?.cameraInfo?.hasFlashUnit() == true,
        onBack = {
            viewModel.reset()
            onBack()
        },
        onRequestCamera = ::requestCameraAccess,
        onGallery = { galleryLauncher.launch("image/*") },
        onTorch = ::toggleTorch,
        onMyQr = onOpenMyQr,
        onRetry = retry,
        onOpenConfirm = { state.recognizedQrId?.let(onOpenQrConfirm) },
    ) { modifier ->
        if (cameraPermissionGranted) {
            CameraQrPreview(
                enabled = state.phase == ScanPhase.Scanning && !state.isRecognizing,
                onDecodedText = viewModel::onDecodedText,
                onCameraBound = { camera = it },
                onCameraUnavailable = { viewModel.onDecodeFailure(cameraUnavailable) },
                bindingGeneration = cameraBindingGeneration,
                modifier = modifier,
            )
        }
    }
}

/**
 * 扫一扫的 v4 外框（不含相机与识别逻辑）：[camera] 画相机画面（冻结时调用方传入的修饰符带模糊），
 * 其余按 [visual] 显示取景框 / 提示卡 / 底部工具或登录确认卡片。debug 预览页也直接调用它。
 */
@Composable
internal fun ScanSurface(
    visual: ScanVisualState,
    cameraBlocked: Boolean,
    errorTitle: String,
    errorText: String,
    torchOn: Boolean,
    torchEnabled: Boolean,
    onBack: () -> Unit,
    onRequestCamera: () -> Unit,
    onGallery: () -> Unit,
    onTorch: () -> Unit,
    onMyQr: (() -> Unit)?,
    onRetry: () -> Unit,
    onOpenConfirm: () -> Unit,
    camera: @Composable (Modifier) -> Unit,
) {
    var frameRect by remember { mutableStateOf<androidx.compose.ui.geometry.Rect?>(null) }
    Box(Modifier.fillMaxSize().background(Color.Black).testTag("scan-screen")) {
        camera(Modifier.fillMaxSize().then(if (visual.frozen) Modifier.blur(14.dp) else Modifier))
        if (visual.frozen) Box(Modifier.fillMaxSize().background(Color.Black.copy(alpha = 0.3f)))
        if (visual.showFrame) ScanMask(frameRect)
        Column(Modifier.fillMaxSize().statusBarsPadding().navigationBarsPadding()) {
            ScanTopBar(onBack = onBack)
            Column(
                Modifier.weight(1f).fillMaxWidth().padding(bottom = ScanCenterBottomPadding),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.Center,
            ) {
                when (visual) {
                    ScanVisualState.CameraDenied ->
                        ScanMessageCard(
                            icon = R.drawable.v4_ic_camera,
                            title = appString(R.string.camera_permission_required),
                            text = appString(R.string.v4_scan_camera_denied_body),
                            actionLabel = appString(if (cameraBlocked) R.string.v4_perm_open_settings else R.string.scan_enable_camera),
                            onAction = onRequestCamera,
                            actionTag = "scan-enable-camera",
                            altLabel = appString(R.string.v4_scan_pick_album),
                            onAlt = onGallery,
                            modifier = Modifier.testTag("scan-camera-denied"),
                        )
                    ScanVisualState.NotRecognized ->
                        ScanMessageCard(
                            icon = R.drawable.v4_ic_alert,
                            title = errorTitle,
                            text = errorText,
                            actionLabel = appString(R.string.scan_retry),
                            onAction = onRetry,
                            actionTag = "scan-close-result",
                            modifier = Modifier.testTag("scan-result"),
                        )
                    else -> {
                        ScanFrame(visual) { frameRect = it }
                        Text(
                            appString(if (visual == ScanVisualState.Recognizing) R.string.recognizing_qr_code else R.string.scan_instruction),
                            style = V4Theme.typography.md,
                            color = Color.White.copy(alpha = 0.85f),
                            textAlign = TextAlign.Center,
                            modifier = Modifier.padding(top = 22.dp, start = 32.dp, end = 32.dp).testTag("scan-status"),
                        )
                    }
                }
            }
        }
        if (visual == ScanVisualState.LoginRecognized) {
            ScanLoginCard(onOpen = onOpenConfirm, onRescan = onRetry, modifier = Modifier.align(Alignment.BottomCenter))
        } else {
            ScanTools(
                torchOn = torchOn,
                torchEnabled = torchEnabled,
                onGallery = onGallery,
                onTorch = onTorch,
                onMyQr = onMyQr,
                modifier = Modifier.align(Alignment.BottomCenter),
            )
        }
    }
}

/** 取景框中心区距底部的留白（原型 `.scan-center { padding-bottom: 120px }`，给底部工具让位）。 */
private val ScanCenterBottomPadding = 120.dp

/** 取景框边长（原型 244px）。 */
private val ScanFrameSide = 244.dp

@Composable
private fun ScanTopBar(onBack: () -> Unit) {
    Box(Modifier.fillMaxWidth().height(56.dp).padding(horizontal = 12.dp)) {
        Box(
            Modifier
                .align(Alignment.CenterStart)
                .size(36.dp)
                .background(Color.White.copy(alpha = 0.14f), CircleShape)
                .border(0.5.dp, Color.White.copy(alpha = 0.18f), CircleShape)
                .clip(CircleShape)
                .clickable(role = Role.Button, onClick = onBack)
                .testTag("scan-back"),
            contentAlignment = Alignment.Center,
        ) {
            V4Icon(R.drawable.v4_ic_back, contentDescription = appString(R.string.back), size = 22.dp, tint = Color.White)
        }
        Text(
            appString(R.string.scan),
            style = V4Theme.typography.title,
            color = Color.White,
            modifier = Modifier.align(Alignment.Center),
        )
    }
}

/**
 * 框外遮罩：整屏 45% 黑，取景框处挖空（原型 `box-shadow: 0 0 0 999px`）。
 * 用奇偶填充的路径挖洞（不依赖离屏混合，相机预览之上也能正确显示）；洞的位置取取景框实际布局位置。
 */
@Composable
private fun ScanMask(frame: androidx.compose.ui.geometry.Rect?) {
    var origin by remember { mutableStateOf(Offset.Zero) }
    Canvas(
        Modifier
            .fillMaxSize()
            .onGloballyPositioned { origin = it.positionInWindow() },
    ) {
        val path = Path().apply {
            fillType = PathFillType.EvenOdd
            addRect(androidx.compose.ui.geometry.Rect(Offset.Zero, size))
            if (frame != null) {
                addRoundRect(
                    androidx.compose.ui.geometry.RoundRect(
                        frame.translate(-origin),
                        CornerRadius(22.dp.toPx()),
                    ),
                )
            }
        }
        drawPath(path, Color.Black.copy(alpha = 0.45f))
    }
}

/** 取景框：四角（识别中 / 已识别为主色）、扫描线 / 转圈 / 勾。 */
@Composable
private fun ScanFrame(visual: ScanVisualState, onPositioned: (androidx.compose.ui.geometry.Rect) -> Unit) {
    val colors = V4Theme.colors
    val accentCorners = visual == ScanVisualState.Recognizing || visual == ScanVisualState.LoginRecognized
    Box(
        Modifier.size(ScanFrameSide).onGloballyPositioned { onPositioned(it.boundsInWindow()) }.clip(RoundedCornerShape(22.dp)).testTag("scan-frame"),
        contentAlignment = Alignment.Center,
    ) {
        val cornerColor = if (accentCorners) colors.accent else Color.White
        Canvas(Modifier.fillMaxSize()) {
            val stroke = 4.dp.toPx()
            val inset = stroke / 2
            val radius = 22.dp.toPx() - inset
            val len = 38.dp.toPx()
            val right = size.width - inset
            val bottom = size.height - inset
            val path = Path().apply {
                moveTo(inset, len)
                lineTo(inset, inset + radius)
                quadraticTo(inset, inset, inset + radius, inset)
                lineTo(len, inset)
                moveTo(size.width - len, inset)
                lineTo(right - radius, inset)
                quadraticTo(right, inset, right, inset + radius)
                lineTo(right, len)
                moveTo(right, size.height - len)
                lineTo(right, bottom - radius)
                quadraticTo(right, bottom, right - radius, bottom)
                lineTo(size.width - len, bottom)
                moveTo(len, bottom)
                lineTo(inset + radius, bottom)
                quadraticTo(inset, bottom, inset, bottom - radius)
                lineTo(inset, size.height - len)
            }
            drawPath(path, cornerColor, style = Stroke(stroke, cap = StrokeCap.Round))
        }
        when (visual) {
            ScanVisualState.Scanning -> ScanLine()
            ScanVisualState.Recognizing -> V4Spinner(size = 40.dp, strokeWidth = 3.dp, color = Color.White, trackColor = Color.White.copy(alpha = 0.25f))
            ScanVisualState.LoginRecognized ->
                Box(Modifier.size(64.dp).background(colors.accent, CircleShape), contentAlignment = Alignment.Center) {
                    V4Icon(R.drawable.v4_ic_check, contentDescription = null, size = 34.dp, tint = Color.White)
                }
            else -> Unit
        }
    }
}

/** 主色扫描线：2.2s 自上而下，首尾淡入淡出，下方带渐隐光带。 */
@Composable
private fun ScanLine() {
    val accent = V4Theme.colors.accent
    val transition = rememberInfiniteTransition(label = "scanLine")
    val progress by transition.animateFloat(0f, 1f, infiniteRepeatable(tween(2200), RepeatMode.Restart), label = "scanLineProgress")
    Canvas(Modifier.fillMaxSize().testTag("scan-line")) {
        val y = 12.dp.toPx() + (size.height - 28.dp.toPx()) * progress
        val alpha = scanLineAlpha(progress)
        val left = 18.dp.toPx()
        val width = size.width - 36.dp.toPx()
        drawRect(
            brush = Brush.verticalGradient(listOf(Color.Transparent, accent.copy(alpha = 0.22f * alpha)), startY = y - 60.dp.toPx(), endY = y),
            topLeft = Offset(left, y - 60.dp.toPx()),
            size = Size(width, 60.dp.toPx()),
        )
        drawRoundRect(accent.copy(alpha = alpha), topLeft = Offset(left, y), size = Size(width, 3.dp.toPx()), cornerRadius = CornerRadius(3.dp.toPx()))
    }
}

/** 深色玻璃提示卡（原型 `.scan-msg`）：图标圆、标题、说明、主按钮，可带次要文字按钮。 */
@Composable
private fun ScanMessageCard(
    @DrawableRes icon: Int,
    title: String,
    text: String,
    actionLabel: String,
    onAction: () -> Unit,
    actionTag: String,
    modifier: Modifier = Modifier,
    altLabel: String? = null,
    onAlt: (() -> Unit)? = null,
) {
    val colors = V4Theme.colors
    Column(
        modifier
            .width(300.dp)
            .background(Color(0xB828282A), RoundedCornerShape(24.dp))
            .border(0.5.dp, Color.White.copy(alpha = 0.12f), RoundedCornerShape(24.dp))
            .padding(start = 22.dp, end = 22.dp, top = 26.dp, bottom = 18.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Box(Modifier.padding(bottom = 4.dp).size(64.dp).background(Color.White.copy(alpha = 0.14f), CircleShape), contentAlignment = Alignment.Center) {
            V4Icon(icon, contentDescription = null, size = 32.dp, tint = Color.White)
        }
        Text(title, style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold), color = Color.White, textAlign = TextAlign.Center)
        Text(
            text,
            style = V4Theme.typography.sm.copy(lineHeight = 20.sp),
            color = Color.White.copy(alpha = 0.72f),
            textAlign = TextAlign.Center,
            modifier = Modifier.padding(bottom = 8.dp),
        )
        Box(
            Modifier
                .fillMaxWidth()
                .height(46.dp)
                .clip(RoundedCornerShape(23.dp))
                .background(colors.accent)
                .clickable(role = Role.Button, onClick = onAction)
                .testTag(actionTag),
            contentAlignment = Alignment.Center,
        ) {
            Text(actionLabel, style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = Color.White)
        }
        if (altLabel != null && onAlt != null) {
            Text(
                altLabel,
                style = V4Theme.typography.md.copy(fontWeight = FontWeight.Medium),
                color = Color.White.copy(alpha = 0.85f),
                modifier = Modifier.clickable(role = Role.Button, onClick = onAlt).padding(10.dp).testTag("scan-gallery-alt"),
            )
        }
    }
}

/** 底部工具（原型 `.scan-tools`）：相册、手电筒（开启时白底黑图标）、我的二维码。 */
@Composable
private fun ScanTools(
    torchOn: Boolean,
    torchEnabled: Boolean,
    onGallery: () -> Unit,
    onTorch: () -> Unit,
    onMyQr: (() -> Unit)?,
    modifier: Modifier = Modifier,
) {
    Row(
        modifier.fillMaxWidth().navigationBarsPadding().padding(bottom = 40.dp),
        horizontalArrangement = Arrangement.SpaceEvenly,
    ) {
        ScanToolButton(R.drawable.v4_ic_image, appString(R.string.gallery), onGallery, Modifier.testTag("scan-gallery"))
        ScanToolButton(
            R.drawable.v4_ic_ct_torch,
            appString(if (torchOn) R.string.v4_scan_torch_off else R.string.torch),
            onTorch,
            Modifier.testTag("scan-torch"),
            selected = torchOn,
            enabled = torchEnabled,
        )
        if (onMyQr != null) ScanToolButton(R.drawable.v4_ic_qr, appString(R.string.my_qr_code), onMyQr, Modifier.testTag("scan-my-qr"))
    }
}

@Composable
private fun ScanToolButton(
    @DrawableRes icon: Int,
    label: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    selected: Boolean = false,
    enabled: Boolean = true,
) {
    Column(
        modifier.width(96.dp).clip(RoundedCornerShape(16.dp)).clickable(enabled = enabled, role = Role.Button, onClick = onClick),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Box(
            Modifier
                .size(56.dp)
                .background(if (selected) Color.White else Color.White.copy(alpha = 0.14f), CircleShape)
                .border(0.5.dp, Color.White.copy(alpha = 0.18f), CircleShape),
            contentAlignment = Alignment.Center,
        ) {
            V4Icon(icon, contentDescription = null, size = 24.dp, tint = (if (selected) Color.Black else Color.White).copy(alpha = if (enabled) 1f else 0.4f))
        }
        Text(
            label,
            style = V4Theme.typography.xs.copy(fontWeight = FontWeight.Medium),
            color = Color.White.copy(alpha = if (enabled) 1f else 0.5f),
            textAlign = TextAlign.Center,
            maxLines = 2,
        )
    }
}

/** 识别到登录二维码（原型 `.scan-card` 版式）：底部卡片，“查看”进入登录确认页，“继续扫描”。 */
@Composable
private fun ScanLoginCard(onOpen: () -> Unit, onRescan: () -> Unit, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Column(
        modifier
            .navigationBarsPadding()
            .padding(start = 10.dp, end = 10.dp, bottom = 22.dp)
            .fillMaxWidth()
            .v4Glass(RoundedCornerShape(26.dp), opaqueWithoutSource = true)
            .padding(start = 16.dp, end = 16.dp, top = 18.dp, bottom = 8.dp)
            .testTag("scan-result"),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(14.dp), verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.size(56.dp).background(colors.accentSoft, CircleShape), contentAlignment = Alignment.Center) {
                V4Icon(R.drawable.v4_ic_ct_laptop, contentDescription = null, size = 28.dp, tint = colors.accent)
            }
            Column(Modifier.weight(1f)) {
                Text(appString(R.string.login_request_recognized), style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold), color = colors.text)
                Text(appString(R.string.review_login_request), style = V4Theme.typography.sm, color = colors.textSecondary)
            }
        }
        Box(
            Modifier
                .padding(top = 16.dp)
                .fillMaxWidth()
                .height(48.dp)
                .clip(RoundedCornerShape(24.dp))
                .background(colors.accent)
                .clickable(role = Role.Button, onClick = onOpen)
                .testTag("scan-open-confirm"),
            contentAlignment = Alignment.Center,
        ) {
            Text(appString(R.string.view), style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = Color.White)
        }
        Row(
            Modifier.padding(top = 4.dp).clickable(role = Role.Button, onClick = onRescan).padding(12.dp).testTag("scan-close-result"),
            horizontalArrangement = Arrangement.spacedBy(6.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            V4Icon(R.drawable.v4_ic_ct_refresh, contentDescription = null, size = 16.dp, tint = colors.accent)
            Text(appString(R.string.scan_retry), style = V4Theme.typography.md.copy(fontWeight = FontWeight.Medium), color = colors.accent)
        }
    }
}

private tailrec fun Context.findScanActivity(): Activity? = when (this) {
    is Activity -> this
    is ContextWrapper -> if (baseContext === this) null else baseContext.findScanActivity()
    else -> null
}


@Composable
private fun CameraQrPreview(
    enabled: Boolean,
    onDecodedText: (String?) -> Unit,
    onCameraBound: (Camera?) -> Unit,
    onCameraUnavailable: () -> Unit,
    bindingGeneration: Int,
    modifier: Modifier = Modifier,
) {
    val context = LocalContext.current
    val lifecycleOwner = LocalLifecycleOwner.current
    val previewView = remember(context) { PreviewView(context).apply {
        scaleType = PreviewView.ScaleType.FILL_CENTER
        // TextureView 模式：v4 外框的遮罩与冻结模糊要叠在相机画面上。
        implementationMode = PreviewView.ImplementationMode.COMPATIBLE
    } }
    val cameraProviderFuture = remember(context) { ProcessCameraProvider.getInstance(context) }
    val mainExecutor = remember(context) { ContextCompat.getMainExecutor(context) }
    val consumed = remember { AtomicBoolean(false) }
    val scannerEnabled by rememberUpdatedState(enabled)
    val decodedTextCallback by rememberUpdatedState(onDecodedText)
    val cameraBoundCallback by rememberUpdatedState(onCameraBound)
    val cameraUnavailableCallback by rememberUpdatedState(onCameraUnavailable)

    LaunchedEffect(enabled) {
        if (enabled) consumed.set(false)
    }
    AndroidView(factory = { previewView }, modifier = modifier.testTag("scan-camera-preview"))
    DisposableEffect(cameraProviderFuture, lifecycleOwner, previewView, bindingGeneration) {
        // Executor 生命周期绑定 DisposableEffect，避免其余 key 变化但 bindingGeneration 不变时复用已 shutdown 的执行器。
        val analysisExecutor = Executors.newSingleThreadExecutor()
        val bindingDisposed = AtomicBoolean(false)
        val listener =
            Runnable {
                if (bindingDisposed.get()) return@Runnable
                runCatching {
                    val provider = cameraProviderFuture.get()
                    val preview = Preview.Builder().build().also { it.setSurfaceProvider(previewView.surfaceProvider) }
                    val analysis =
                        ImageAnalysis.Builder()
                            .setBackpressureStrategy(ImageAnalysis.STRATEGY_KEEP_ONLY_LATEST)
                            .setTargetRotation(previewView.display?.rotation ?: Surface.ROTATION_0)
                            .build()
                    analysis.setAnalyzer(analysisExecutor) { image ->
                        try {
                            if (!scannerEnabled || consumed.get()) return@setAnalyzer
                            val text =
                                QrCodeDecoder.decodeLuminance(
                                    luminance = image.toLuminanceBytes(),
                                    width = image.width,
                                    height = image.height,
                                    rotationDegrees = image.imageInfo.rotationDegrees,
                                )
                            if (text != null && consumed.compareAndSet(false, true)) {
                                mainExecutor.execute {
                                    if (!bindingDisposed.get()) decodedTextCallback(text)
                                }
                            }
                        } finally {
                            image.close()
                        }
                    }
                    provider.unbindAll()
                    val camera = provider.bindToLifecycle(lifecycleOwner, CameraSelector.DEFAULT_BACK_CAMERA, preview, analysis)
                    cameraBoundCallback(camera)
                }.onFailure {
                    mainExecutor.execute {
                        if (!bindingDisposed.get()) {
                            cameraBoundCallback(null)
                            cameraUnavailableCallback()
                        }
                    }
                }
            }
        cameraProviderFuture.addListener(listener, mainExecutor)
        onDispose {
            bindingDisposed.set(true)
            cameraBoundCallback(null)
            if (cameraProviderFuture.isDone) {
                runCatching { cameraProviderFuture.get().unbindAll() }
            }
            analysisExecutor.shutdown()
        }
    }
}


private fun ScanErrorKind.messageRes(): Int =
    when (this) {
        ScanErrorKind.InvalidQr -> R.string.scan_error_invalid_qr
        ScanErrorKind.NoPermission -> R.string.scan_error_no_permission
        ScanErrorKind.MemberProfileRestricted -> R.string.group_member_profile_restricted
        ScanErrorKind.UserNotFound -> R.string.scan_error_user_not_found
        ScanErrorKind.Network -> R.string.scan_error_network
        ScanErrorKind.LoadFailed -> R.string.scan_error_load_failed
        ScanErrorKind.QrCodeExpired -> R.string.v4_019p_qr_expired
    }

private fun ImageProxy.toLuminanceBytes(): ByteArray {
    val plane = planes.first()
    val output = ByteArray(width * height)
    val buffer = plane.buffer
    for (y in 0 until height) {
        val rowOffset = y * plane.rowStride
        for (x in 0 until width) {
            output[y * width + x] = buffer.get(rowOffset + x * plane.pixelStride)
        }
    }
    return output
}

private fun hasCameraPermission(context: Context): Boolean =
    ContextCompat.checkSelfPermission(context, Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED

private fun recognizeUri(
    context: Context,
    scope: kotlinx.coroutines.CoroutineScope,
    viewModel: ScanViewModel,
    uri: Uri,
    imageReadFailedMessage: String,
) {
    val appContext = context.applicationContext
    scope.launch {
        val bitmap = withContext(Dispatchers.IO) { decodeImageUri(appContext, uri) }
        if (bitmap == null) {
            viewModel.onDecodeFailure(imageReadFailedMessage)
            return@launch
        }
        val text =
            try {
                withContext(Dispatchers.Default) { QrCodeDecoder.decode(bitmap) }
            } finally {
                if (!bitmap.isRecycled) bitmap.recycle()
            }
        viewModel.onDecodedText(text)
    }
}

private fun decodeImageUri(context: Context, uri: Uri, maxEdge: Int = 1600): Bitmap? =
    runCatching {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            val source = ImageDecoder.createSource(context.contentResolver, uri)
            ImageDecoder.decodeBitmap(source) { decoder, info, _ ->
                decoder.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
                val longest = maxOf(info.size.width, info.size.height)
                if (longest > maxEdge) {
                    val sample = (longest + maxEdge - 1) / maxEdge
                    decoder.setTargetSampleSize(sample.coerceAtLeast(1))
                }
            }
        } else {
            val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
            context.contentResolver.openInputStream(uri)?.use { stream ->
                BitmapFactory.decodeStream(stream, null, bounds)
            }
            if (bounds.outWidth <= 0 || bounds.outHeight <= 0) return@runCatching null
            var sample = 1
            while (bounds.outWidth / sample > maxEdge * 2 || bounds.outHeight / sample > maxEdge * 2) {
                sample *= 2
            }
            val opts = BitmapFactory.Options().apply { inSampleSize = sample }
            context.contentResolver.openInputStream(uri)?.use { stream ->
                BitmapFactory.decodeStream(stream, null, opts)
            }
        }
    }.getOrNull()
