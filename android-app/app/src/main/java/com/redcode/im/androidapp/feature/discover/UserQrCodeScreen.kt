package com.redcode.im.androidapp.feature.discover

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.height
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.graphics.asAndroidBitmap
import androidx.compose.ui.graphics.layer.drawLayer
import androidx.compose.ui.graphics.toArgb
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.FilterQuality
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.semantics.Role
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.data.qr.UserQrRepository
import com.redcode.im.androidapp.data.qr.UserQrToken
import com.redcode.im.androidapp.data.qr.userQrTokenFromEvent
import com.redcode.im.androidapp.ui.v4.V4Alert
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4ToastHost
import com.redcode.im.androidapp.ui.v4.rememberV4ToastState
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.launch
import kotlinx.serialization.json.JsonObject
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.feature.chat.v4.v4ChatWallpaper
import com.redcode.im.androidapp.feature.settings.v4.V4AcctScaffold
import com.redcode.im.androidapp.ui.brand.BrandLogo
import com.redcode.im.androidapp.ui.brand.brandLogoShape
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme

/**
 * 我的二维码（v4 外观，原型 `qr`，011 T031）：聊天壁纸舞台上的名片卡（头像 64、昵称、@账号、二维码 196 + 中心标志、说明）。
 * 019 FR-023：内容改为服务端令牌（`GET /users/me/qr-token` 的 `qr_content`），可二次确认后重置（旧码立即失效）；
 * 其它设备重置时经 WS `user_qr_token_update`（[qrTokenUpdates]）刷新。没有令牌仓库（内存环境）时退回旧版固定内容。
 */
@Composable
fun UserQrCodeScreen(
    currentUser: AuthUser,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onBack: () -> Unit,
    userQrRepository: UserQrRepository? = null,
    qrTokenUpdates: Flow<JsonObject>? = null,
) {
    val scope = rememberCoroutineScope()
    val toast = rememberV4ToastState()
    var token by remember(currentUser.id) { mutableStateOf<UserQrToken?>(null) }
    var loadFailed by remember(currentUser.id) { mutableStateOf(false) }
    var loadAttempt by remember(currentUser.id) { mutableIntStateOf(0) }
    var confirmReset by remember { mutableStateOf(false) }
    var resetting by remember { mutableStateOf(false) }
    LaunchedEffect(currentUser.id, userQrRepository, loadAttempt) {
        val repository = userQrRepository ?: return@LaunchedEffect
        loadFailed = false
        runCatchingCancellable { repository.current() }
            .onSuccess { token = it }
            .onFailure { if (it is CancellationException) throw it; loadFailed = token == null }
    }
    LaunchedEffect(qrTokenUpdates) {
        qrTokenUpdates?.collect { payload -> userQrTokenFromEvent(payload)?.let { token = it; loadFailed = false } }
    }
    val resetDone = appString(R.string.v4_019p_qr_reset_done)
    val resetFailed = appString(R.string.v4_019p_qr_reset_failed)
    val payload =
        if (userQrRepository == null) remember(currentUser.id) { QrCodeDecoder.userPayload(currentUser.id) } else token?.qrContent
    val loading = userQrRepository != null && token == null && !loadFailed
    val qrBitmapState by
        androidx.compose.runtime.produceState<android.graphics.Bitmap?>(initialValue = null, payload) {
            value =
                payload?.let { content ->
                    kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.Default) {
                        QrCodeBitmapGenerator.create(content, 640)
                    }
                }
        }
    val qrBitmap = qrBitmapState
    val colors = V4Theme.colors
    // 011 T049：保存图片 / 分享——录下名片卡的绘制结果导出 PNG。
    val androidContext = androidx.compose.ui.platform.LocalContext.current
    val density = androidx.compose.ui.platform.LocalDensity.current
    val cardLayer = androidx.compose.ui.graphics.rememberGraphicsLayer()
    var exporting by remember { mutableStateOf(false) }
    val savedText = appString(R.string.v4_011m_qr_saved)
    val saveFailedText = appString(R.string.v4_011m_qr_save_failed)
    val storageDeniedText = appString(R.string.v4_011m_qr_storage_denied)
    val shareTitle = appString(R.string.v4_011m_qr_share_title)
    val shareFailedText = appString(R.string.v4_011m_qr_share_failed)
    val exportBackground = colors.groupedBackground.toArgb()
    suspend fun exportBitmap(): android.graphics.Bitmap {
        val card = cardLayer.toImageBitmap().asAndroidBitmap()
        return kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.Default) {
            QrCardExport.compose(card, exportBackground, with(density) { 24.dp.roundToPx() })
        }
    }
    fun saveImage() {
        if (exporting) return
        exporting = true
        scope.launch {
            val ok =
                runCatchingCancellable {
                    val bitmap = exportBitmap()
                    kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) { QrCardExport.saveToGallery(androidContext, bitmap) }
                }.getOrElse { if (it is CancellationException) throw it; false }
            toast.show(if (ok) savedText else saveFailedText)
            exporting = false
        }
    }
    val storagePermission =
        androidx.activity.compose.rememberLauncherForActivityResult(androidx.activity.result.contract.ActivityResultContracts.RequestPermission()) { granted ->
            if (granted) saveImage() else toast.show(storageDeniedText)
        }
    fun onSave() {
        val needsPermission =
            QrCardExport.needsStoragePermission() &&
                androidx.core.content.ContextCompat.checkSelfPermission(androidContext, android.Manifest.permission.WRITE_EXTERNAL_STORAGE) !=
                android.content.pm.PackageManager.PERMISSION_GRANTED
        if (needsPermission) storagePermission.launch(android.Manifest.permission.WRITE_EXTERNAL_STORAGE) else saveImage()
    }
    fun onShare() {
        if (exporting) return
        exporting = true
        scope.launch {
            val ok =
                runCatchingCancellable {
                    val bitmap = exportBitmap()
                    QrCardExport.share(androidContext, bitmap, shareTitle)
                }.getOrElse { if (it is CancellationException) throw it; false }
            if (!ok) toast.show(shareFailedText)
            exporting = false
        }
    }
    V4AcctScaffold(
        title = appString(R.string.my_qr_code),
        onBack = onBack,
        modifier = Modifier.testTag("my-qr-code-screen"),
        backTag = "my-qr-code-back",
        overlay = {
            V4Alert(
                visible = confirmReset,
                title = appString(R.string.v4_019p_qr_reset_title),
                text = appString(R.string.v4_019p_qr_reset_text),
                confirmLabel = appString(R.string.v4_019p_qr_reset_confirm),
                danger = true,
                confirmTestTag = "my-qr-code-reset-confirm",
                onConfirm = {
                    confirmReset = false
                    val repository = userQrRepository ?: return@V4Alert
                    resetting = true
                    scope.launch {
                        runCatchingCancellable { repository.reset() }
                            .onSuccess { token = it; toast.show(resetDone) }
                            .onFailure { if (it is CancellationException) throw it; toast.show(resetFailed) }
                        resetting = false
                    }
                },
                onDismiss = { confirmReset = false },
            )
            V4ToastHost(toast)
        },
    ) {
        Box(
            Modifier
                .padding(start = 16.dp, end = 16.dp, top = 8.dp, bottom = 14.dp)
                .fillMaxWidth()
                .clip(V4Theme.shapes.lg)
                .v4ChatWallpaper(colors)
                .padding(vertical = 28.dp),
            contentAlignment = Alignment.Center,
        ) {
            Column(
                Modifier
                    .width(290.dp)
                    .shadow(14.dp, RoundedCornerShape(22.dp), ambientColor = Color.Black, spotColor = Color.Black.copy(alpha = if (colors.isDark) 0.5f else 0.12f))
                    // 录制卡片本身（不含阴影）供“保存图片 / 分享”导出。
                    .drawWithContent {
                        cardLayer.record { this@drawWithContent.drawContent() }
                        drawLayer(cardLayer)
                    }
                    .background(colors.sectionBackground, RoundedCornerShape(22.dp))
                    .padding(start = 22.dp, end = 22.dp, top = 22.dp, bottom = 20.dp)
                    .testTag("my-qr-code-card"),
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                V4CachedAvatar(
                    kind = CachedAvatarKind.CurrentUser,
                    entityId = currentUser.id,
                    objectKey = currentUser.avatarObjectKey,
                    avatarUrl = currentUser.avatarUrl,
                    name = currentUser.displayName,
                    token = accessToken,
                    avatarCacheRepository = avatarCacheRepository,
                    size = 64.dp,
                )
                Text(
                    currentUser.displayName,
                    style = V4Theme.typography.lg.copy(fontWeight = FontWeight.Bold),
                    color = colors.text,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.padding(top = 10.dp),
                )
                v4MyQrHandle(currentUser.accountName)?.let { handle ->
                    Text(
                        handle,
                        style = V4Theme.typography.sm,
                        color = colors.textSecondary,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.padding(top = 2.dp),
                    )
                }
                if (qrBitmap != null) {
                    val image = remember(qrBitmap) { qrBitmap.asImageBitmap() }
                    Box(
                        Modifier
                            .padding(top = 18.dp)
                            .background(Color.White, V4Theme.shapes.md)
                            .padding(10.dp),
                        contentAlignment = Alignment.Center,
                    ) {
                        Image(
                            bitmap = image,
                            contentDescription = appString(R.string.my_qr_code_description),
                            filterQuality = FilterQuality.None,
                            modifier = Modifier.size(196.dp).testTag("my-qr-code-image"),
                        )
                        // 中心标志（原型 `.ct-qr-logo`）：应用 Logo + 3dp 白色底板。
                        Box(
                            Modifier
                                .background(Color.White, brandLogoShape(36.dp))
                                .padding(3.dp)
                                .testTag("my-qr-code-logo"),
                        ) {
                            BrandLogo(size = 30.dp)
                        }
                    }
                    Text(
                        appString(R.string.my_qr_code_description),
                        style = V4Theme.typography.sm,
                        color = colors.textSecondary,
                        textAlign = TextAlign.Center,
                        modifier = Modifier.padding(top = 14.dp).testTag("my-qr-code-note"),
                    )
                } else if (loading) {
                    Column(
                        Modifier.padding(top = 18.dp).size(216.dp).testTag("my-qr-code-loading"),
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = androidx.compose.foundation.layout.Arrangement.Center,
                    ) {
                        V4Spinner(size = 28.dp)
                        Text(appString(R.string.v4_019p_qr_loading), style = V4Theme.typography.sm, color = colors.textSecondary, modifier = Modifier.padding(top = 10.dp))
                    }
                } else {
                    Column(
                        Modifier.padding(top = 18.dp).size(216.dp).testTag("my-qr-code-error"),
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = androidx.compose.foundation.layout.Arrangement.Center,
                    ) {
                        V4Icon(R.drawable.v4_ic_alert, contentDescription = null, size = 32.dp, tint = colors.danger)
                        Text(
                            appString(R.string.qr_code_unavailable),
                            style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                            color = colors.text,
                            textAlign = TextAlign.Center,
                            modifier = Modifier.padding(top = 10.dp),
                        )
                        if (userQrRepository != null) {
                            Text(
                                appString(R.string.retry),
                                style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
                                color = colors.accent,
                                modifier = Modifier
                                    .padding(top = 8.dp)
                                    .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { loadAttempt++ }
                                    .padding(8.dp)
                                    .testTag("my-qr-code-retry"),
                            )
                        }
                    }
                }
            }
        }
        // 原型 `.quick-actions.ct-qr-actions`：保存图片 / 分享 / 重置，下方说明重置后果。
        val ready = qrBitmap != null && !exporting
        androidx.compose.foundation.layout.Row(
            Modifier.fillMaxWidth().padding(horizontal = 16.dp),
            horizontalArrangement = androidx.compose.foundation.layout.Arrangement.spacedBy(8.dp),
        ) {
            QrQuickAction(R.drawable.v4_ic_data, appString(R.string.v4_011m_qr_save), enabled = ready, modifier = Modifier.weight(1f).testTag("my-qr-code-save")) { onSave() }
            QrQuickAction(R.drawable.v4_ic_ct_share, appString(R.string.v4_011m_qr_share), enabled = ready, modifier = Modifier.weight(1f).testTag("my-qr-code-share")) { onShare() }
            if (userQrRepository != null) {
                QrQuickAction(
                    R.drawable.v4_ic_ct_refresh,
                    appString(R.string.v4_011m_qr_reset_short),
                    enabled = !resetting && token != null,
                    modifier = Modifier.weight(1f).testTag("my-qr-code-reset"),
                ) { confirmReset = true }
            }
        }
        if (userQrRepository != null) {
            Text(
                appString(R.string.v4_011m_qr_reset_foot),
                style = V4Theme.typography.xs,
                color = colors.textSecondary,
                modifier = Modifier.padding(start = 32.dp, end = 32.dp, top = 8.dp).testTag("my-qr-code-foot"),
            )
        }
    }
}

/** 二维码页快捷钮（原型 `.quick-actions button`）：卡片底色、主色图标在上文字在下；不可用时半透明。 */
@Composable
private fun QrQuickAction(icon: Int, label: String, enabled: Boolean, modifier: Modifier = Modifier, onClick: () -> Unit) {
    val colors = V4Theme.colors
    Column(
        modifier
            .height(62.dp)
            .alpha(if (enabled) 1f else 0.4f)
            .background(colors.sectionBackground, RoundedCornerShape(12.dp))
            .clickable(remember { MutableInteractionSource() }, indication = null, enabled = enabled, role = Role.Button, onClick = onClick),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = androidx.compose.foundation.layout.Arrangement.Center,
    ) {
        V4Icon(icon, contentDescription = null, size = 22.dp, tint = colors.accent)
        Text(label, style = V4Theme.typography.xs.copy(fontWeight = FontWeight.Medium), color = colors.accent, maxLines = 1, modifier = Modifier.padding(top = 3.dp))
    }
}
