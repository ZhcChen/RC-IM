package com.redcode.im.androidapp.feature.chat

import android.content.Context
import android.content.Intent
import android.media.MediaPlayer
import android.widget.VideoView
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.calculatePan
import androidx.compose.foundation.gestures.calculateZoom
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.pager.HorizontalPager
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.OpenInNew
import androidx.compose.material.icons.automirrored.filled.VolumeOff
import androidx.compose.material.icons.automirrored.filled.VolumeUp
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Image
import androidx.compose.material.icons.filled.Pause
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import com.redcode.im.androidapp.ui.v4.V4Button
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Theme
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.changedToUp
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChanged
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.content.FileProvider
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.FriendRemarks
import com.redcode.im.androidapp.core.model.friendAwareSenderName
import androidx.compose.runtime.collectAsState
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.crash.CrashLog
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4ActionSheet
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.shape.RoundedCornerShape
import java.io.File
import com.redcode.im.androidapp.core.model.isSystemNotice
import com.redcode.im.androidapp.ui.v4.V4Alert
import java.time.Instant
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import kotlinx.coroutines.delay

internal data class MediaPreviewItem(
    val type: MessagePartType,
    val attachment: MessageAttachment,
)

internal data class MediaPreviewRequest(
    val items: List<MediaPreviewItem>,
    val initialIndex: Int,
)

/** 沉浸式预览的底色与遮罩：深色背景，顶/底栏用渐变压住画面，保证白色图标可读。 */
private val PreviewScrim = Color(0xCC000000)
private const val MAX_ZOOM = 4f
private const val DOUBLE_TAP_ZOOM = 2.5f

/** 播放时间：不足一小时 `mm:ss`，否则 `h:mm:ss`；负值按 0 处理。 */
internal fun formatPlaybackTime(durationMs: Int): String {
    val totalSeconds = (durationMs.coerceAtLeast(0) / 1000)
    val hours = totalSeconds / 3600
    val minutes = (totalSeconds % 3600) / 60
    val seconds = totalSeconds % 60
    return if (hours > 0) "%d:%02d:%02d".format(hours, minutes, seconds) else "%02d:%02d".format(minutes, seconds)
}

/** 预览顶栏日期：`yyyy/MM/dd HH:mm`，与聊天时间分隔保持数字格式，避免随语言变形。 */
internal fun formatPreviewDate(value: Instant, zone: ZoneId = ZoneId.systemDefault()): String =
    previewDateFormatter.format(value.atZone(zone))

private val previewDateFormatter: DateTimeFormatter = DateTimeFormatter.ofPattern("yyyy/MM/dd HH:mm")

/** 按附件 key 找到承载它的消息，用于顶栏展示发送者与时间；找不到时顶栏只显示序号。 */
internal fun findPreviewMessage(messages: List<ChatMessage>, attachmentKey: String): ChatMessage? =
    messages.firstOrNull { message -> message.parts.any { it.attachment?.key == attachmentKey } }

/**
 * 019 FR-012 / T045：按权益保留原文的已删除消息（以及其它已删除消息）里的附件只能查看，不能保存到相册、外部分享或转发。
 */
internal fun mediaPreviewAllowsExport(message: ChatMessage?): Boolean = message?.isDeleted != true

/** 放大后允许的最大平移量（单侧）：缩放产生的多出部分的一半。 */
internal fun maxPanOffset(viewportPx: Float, scale: Float): Float = (viewportPx * (scale - 1f) / 2f).coerceAtLeast(0f)

internal fun clampPan(offset: Offset, viewport: IntSize, scale: Float): Offset =
    Offset(
        offset.x.coerceIn(-maxPanOffset(viewport.width.toFloat(), scale), maxPanOffset(viewport.width.toFloat(), scale)),
        offset.y.coerceIn(-maxPanOffset(viewport.height.toFloat(), scale), maxPanOffset(viewport.height.toFloat(), scale)),
    )

@Composable
internal fun MediaPreviewOverlay(
    request: MediaPreviewRequest,
    uiState: ChatDetailUiState,
    viewModel: ChatDetailViewModel,
    onClose: () -> Unit,
    /** v4 外框“转发”：传入这张图所在的消息（为 null 时不显示）。 */
    onForward: ((ChatMessage) -> Unit)? = null,
    /** v4 外框“在聊天中定位”。 */
    onLocate: ((ChatMessage) -> Unit)? = null,
    /** 011 T052：更多菜单“删除”（仅自己删除整条消息，原型 `mv-del`）；为 null 时不显示。 */
    onDelete: ((ChatMessage) -> Unit)? = null,
) {
    if (request.items.isEmpty()) return
    val pagerState = rememberPagerState(initialPage = request.initialIndex.coerceIn(0, request.items.lastIndex)) { request.items.size }
    var zoomed by remember { mutableStateOf(false) }
    var showMore by remember { mutableStateOf(false) }
    var confirmDelete by remember { mutableStateOf<ChatMessage?>(null) }
    var toast by remember { mutableStateOf<String?>(null) }
    LaunchedEffect(pagerState.currentPage) { zoomed = false }
    LaunchedEffect(toast) {
        if (toast != null) {
            delay(1700)
            toast = null
        }
    }
    DisposableEffect(Unit) {
        onDispose {
            // U5：退出媒体预览时清除活跃媒体 key 上下文
            CrashLog.instance.setActiveMediaKey(null)
        }
    }
    val currentItem = request.items[pagerState.currentPage.coerceIn(0, request.items.lastIndex)]
    val currentMessage = findPreviewMessage(uiState.messages, currentItem.attachment.key)
    val currentLocalPath =
        resolvedAttachmentLocalPath(uiState = uiState, attachment = currentItem.attachment, preferThumbnail = false)
    val context = LocalContext.current
    val savedText = appString(R.string.v4_media_saved)
    val saveFailedText = appString(R.string.v4_media_save_failed)
    val copiedText = appString(R.string.v4_t052_media_image_copied)
    val exportAllowed = mediaPreviewAllowsExport(currentMessage)
    val save: () -> Unit = {
        val path = currentLocalPath
        toast =
            if (exportAllowed && path != null && context.saveMediaToGallery(path, currentItem)) savedText else saveFailedText
    }
    val pageCount = request.items.size
    // v4 外框（原型 `mediaView`）：黑底；顶栏 关闭 · 发送者名（备注优先）+ 日期与 i/n · 更多；底部圆点 + “转发 / 保存 / 在聊天中定位”。
    Column(
        modifier =
            Modifier
                .fillMaxSize()
                .background(Color.Black)
                .pointerInput(Unit) { detectTapGestures { } }
                .testTag("media-preview"),
    ) {
        Row(
            modifier =
                Modifier
                    .fillMaxWidth()
                    .height(56.dp)
                    .padding(horizontal = 8.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            PreviewRoundButton(R.drawable.v4_ic_close, appString(R.string.close_preview), "media-preview-close", onClose)
            Column(
                modifier = Modifier.weight(1f).padding(horizontal = 8.dp),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.Center,
            ) {
                val friendRemarks by FriendRemarks.flow.collectAsState()
                val sender =
                    currentMessage
                        ?.let { friendAwareSenderName(it.senderId, it.senderName, friendRemarks) }
                        ?.takeIf { it.isNotBlank() }
                if (sender != null) {
                    Text(
                        text = sender,
                        color = Color.White,
                        fontSize = 15.sp,
                        fontWeight = FontWeight.SemiBold,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.testTag("media-preview-sender"),
                    )
                }
                val dateText = currentMessage?.let { formatPreviewDate(it.createdAt) }
                val counter = if (pageCount > 1) "${pagerState.currentPage + 1}/$pageCount" else null
                Text(
                    text = listOfNotNull(dateText, counter).joinToString(" · "),
                    color = Color.White.copy(alpha = 0.7f),
                    fontSize = 12.sp,
                    maxLines = 1,
                    modifier = Modifier.testTag("media-preview-date"),
                )
            }
            if (exportAllowed || (onLocate != null && currentMessage != null)) {
                PreviewRoundButton(R.drawable.v4_ic_more_h, appString(R.string.v4_media_more), "media-preview-more") { showMore = true }
            } else {
                Spacer(Modifier.size(36.dp))
            }
        }
        HorizontalPager(
            state = pagerState,
            userScrollEnabled = !zoomed,
            modifier = Modifier.weight(1f).fillMaxWidth(),
        ) { page ->
            val item = request.items[page]
            MediaPreviewPage(
                item = item,
                uiState = uiState,
                viewModel = viewModel,
                onClose = onClose,
                onZoomChanged = { if (page == pagerState.currentPage) zoomed = it },
                modifier =
                    Modifier
                        .fillMaxSize()
                        .testTag("media-preview-page-${item.attachment.key.hashCode()}"),
            )
        }
        Column(
            modifier =
                Modifier
                    .fillMaxWidth()
                    .navigationBarsPadding()
                    .padding(start = 16.dp, end = 16.dp, top = 10.dp, bottom = 30.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            if (pageCount > 1) {
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp), modifier = Modifier.testTag("media-preview-counter")) {
                    repeat(pageCount) { index ->
                        val on = index == pagerState.currentPage
                        Box(
                            Modifier
                                .height(6.dp)
                                .width(if (on) 18.dp else 6.dp)
                                .clip(CircleShape)
                                .background(if (on) Color.White else Color.White.copy(alpha = 0.35f)),
                        )
                    }
                }
            }
            Row(
                Modifier
                    .fillMaxWidth()
                    .height(60.dp)
                    .clip(RoundedCornerShape(30.dp))
                    .background(Color.White.copy(alpha = 0.12f))
                    .padding(4.dp),
            ) {
                val message = currentMessage
                if (onForward != null && message != null && exportAllowed) {
                    PreviewAction(R.drawable.v4_ic_forward, appString(R.string.forward), "media-preview-forward") { onForward(message) }
                }
                if (exportAllowed) PreviewAction(R.drawable.v4_ic_download, appString(R.string.v4_media_save), "media-preview-save", onClick = save)
                if (onLocate != null && message != null) {
                    PreviewAction(R.drawable.v4_ic_search, appString(R.string.v4_media_locate), "media-preview-locate") { onLocate(message) }
                }
            }
        }
    }
    if (showMore) {
        val actions =
            buildList {
                if (exportAllowed) add(com.redcode.im.androidapp.ui.v4.V4SheetAction(appString(R.string.v4_media_save), icon = R.drawable.v4_ic_download, onClick = save))
                if (exportAllowed && currentLocalPath != null) {
                    add(
                        com.redcode.im.androidapp.ui.v4.V4SheetAction(appString(R.string.v4_media_share), icon = R.drawable.v4_ic_share) {
                            context.openPreviewFileExternally(currentLocalPath, currentItem)
                        },
                    )
                }
                // 011 T052：复制图片（原型 `mv-copy`）——经本应用 FileProvider 放入剪贴板，可粘贴到其它应用。
                if (exportAllowed && currentLocalPath != null && currentItem.type == MessagePartType.Image) {
                    add(
                        com.redcode.im.androidapp.ui.v4.V4SheetAction(appString(R.string.v4_t052_media_copy_image), icon = R.drawable.v4_ic_copy) {
                            toast = if (context.copyPreviewImageToClipboard(currentLocalPath, currentItem)) copiedText else saveFailedText
                        },
                    )
                }
                val message = currentMessage
                if (onLocate != null && message != null) {
                    add(com.redcode.im.androidapp.ui.v4.V4SheetAction(appString(R.string.v4_media_locate), icon = R.drawable.v4_ic_search) { onLocate(message) })
                }
                if (onDelete != null && message != null && mediaPreviewAllowsDelete(message)) {
                    add(com.redcode.im.androidapp.ui.v4.V4SheetAction(appString(R.string.delete), icon = R.drawable.v4_ic_trash, danger = true) { confirmDelete = message })
                }
            }
        com.redcode.im.androidapp.ui.v4.V4OverlayHost(onDismissed = { showMore = false }) { visible, dismiss ->
            V4ActionSheet(visible = visible, actions = actions, onDismiss = dismiss)
        }
    }
    confirmDelete?.let { message ->
        com.redcode.im.androidapp.ui.v4.V4OverlayHost(onDismissed = { confirmDelete = null }) { visible, dismiss ->
            V4Alert(
                visible = visible,
                title = appString(R.string.v4_t052_media_delete_title),
                text = appString(R.string.v4_t052_media_delete_text),
                confirmLabel = appString(R.string.delete),
                danger = true,
                confirmTestTag = "media-preview-delete-confirm",
                onConfirm = { onDelete?.invoke(message) },
                onDismiss = dismiss,
            )
        }
    }
    toast?.let { text ->
        Box(Modifier.fillMaxSize().padding(top = 72.dp), contentAlignment = Alignment.TopCenter) {
            com.redcode.im.androidapp.ui.v4.V4Toast(text, modifier = Modifier.testTag("media-preview-toast"))
        }
    }
}

/**
 * 011 T052：查看器里“删除”只针对单个媒体的消息（整条“仅自己删除”）。相册类多图消息不提供：服务端不支持只删其中一张，
 * 删整条会连带删掉其它图片，容易误删；这类消息仍可在聊天里长按删除。本地未发出、已撤回的消息也不提供。
 */
internal fun mediaPreviewAllowsDelete(message: ChatMessage): Boolean =
    !message.isDeleted && !message.isSystemNotice && message.parts.count { it.attachment != null } <= 1

/** 把本地图片经 FileProvider 放进剪贴板（ClipData.newUri）；文件不存在或系统拒绝时返回 false。 */
private fun Context.copyPreviewImageToClipboard(localPath: String, item: MediaPreviewItem): Boolean {
    val file = File(localPath)
    if (!file.isFile) return false
    return runCatching {
        val uri = FileProvider.getUriForFile(this, "${packageName}.fileprovider", file)
        val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as android.content.ClipboardManager
        val mime = item.attachment.mime?.takeIf { it.startsWith("image/") } ?: "image/*"
        val clip = android.content.ClipData(android.content.ClipDescription("image", arrayOf(mime)), android.content.ClipData.Item(uri))
        clipboard.setPrimaryClip(clip)
        true
    }.getOrDefault(false)
}

@Composable
private fun PreviewRoundButton(icon: Int, label: String, tag: String, onClick: () -> Unit) {
    Box(
        Modifier
            .size(36.dp)
            .clip(CircleShape)
            .background(Color.White.copy(alpha = 0.14f))
            .clickable(onClick = onClick)
            .testTag(tag),
        contentAlignment = Alignment.Center,
    ) {
        com.redcode.im.androidapp.ui.v4.V4Icon(icon, contentDescription = label, size = 22.dp, tint = Color.White)
    }
}

@Composable
private fun RowScope.PreviewAction(icon: Int, label: String, tag: String, onClick: () -> Unit) {
    Column(
        Modifier
            .weight(1f)
            .fillMaxSize()
            .clip(RoundedCornerShape(26.dp))
            .clickable(onClick = onClick)
            .testTag(tag),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(1.dp, Alignment.CenterVertically),
    ) {
        com.redcode.im.androidapp.ui.v4.V4Icon(icon, contentDescription = null, tint = Color.White)
        Text(label, color = Color.White, fontSize = 10.5.sp, fontWeight = FontWeight.SemiBold, maxLines = 1)
    }
}

/**
 * 保存到系统相册：API 29+ 写入 MediaStore（`Pictures/Chatly` / `Movies/Chatly`，无需存储权限）；
 * 更低版本没有免权限写入方式，返回 false（界面提示保存失败，可用“更多 → 分享”另存）。
 */
private fun Context.saveMediaToGallery(localPath: String, item: MediaPreviewItem): Boolean {
    if (android.os.Build.VERSION.SDK_INT < android.os.Build.VERSION_CODES.Q) return false
    val file = File(localPath)
    if (!file.isFile) return false
    val video = item.type == MessagePartType.Video
    val mime = item.attachment.mime?.takeIf { it.isNotBlank() } ?: if (video) "video/mp4" else "image/jpeg"
    val name = item.attachment.displayName?.takeIf { it.isNotBlank() } ?: file.name
    return runCatching {
        val collection =
            if (video) {
                android.provider.MediaStore.Video.Media.getContentUri(android.provider.MediaStore.VOLUME_EXTERNAL_PRIMARY)
            } else {
                android.provider.MediaStore.Images.Media.getContentUri(android.provider.MediaStore.VOLUME_EXTERNAL_PRIMARY)
            }
        val values =
            android.content.ContentValues().apply {
                put(android.provider.MediaStore.MediaColumns.DISPLAY_NAME, name)
                put(android.provider.MediaStore.MediaColumns.MIME_TYPE, mime)
                put(android.provider.MediaStore.MediaColumns.RELATIVE_PATH, if (video) "Movies/Chatly" else "Pictures/Chatly")
                put(android.provider.MediaStore.MediaColumns.IS_PENDING, 1)
            }
        val uri = contentResolver.insert(collection, values) ?: return@runCatching false
        try {
            contentResolver.openOutputStream(uri)?.use { out -> file.inputStream().use { it.copyTo(out) } } ?: error("no output stream")
            values.clear()
            values.put(android.provider.MediaStore.MediaColumns.IS_PENDING, 0)
            contentResolver.update(uri, values, null, null)
            true
        } catch (error: Exception) {
            contentResolver.delete(uri, null, null)
            throw error
        }
    }.getOrDefault(false)
}

private fun Context.openPreviewFileExternally(localPath: String, item: MediaPreviewItem) {
    val file = File(localPath)
    if (!file.isFile) return
    val mime = item.attachment.mime?.takeIf { it.isNotBlank() } ?: if (item.type == MessagePartType.Video) "video/*" else "image/*"
    runCatching {
        val uri = FileProvider.getUriForFile(this, "${packageName}.fileprovider", file)
        val intent =
            Intent(Intent.ACTION_VIEW).apply {
                setDataAndType(uri, mime)
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_ACTIVITY_NEW_TASK)
            }
        startActivity(intent)
    }
}

@Composable
internal fun MediaPreviewPage(
    item: MediaPreviewItem,
    uiState: ChatDetailUiState,
    viewModel: ChatDetailViewModel,
    onClose: () -> Unit,
    modifier: Modifier = Modifier,
    onZoomChanged: (Boolean) -> Unit = {},
) {
    val localPath =
        resolvedAttachmentLocalPath(
            uiState = uiState,
            attachment = item.attachment,
            preferThumbnail = false,
        )
    LaunchedEffect(item.attachment.key, localPath) {
        // U5：媒体查看路径活跃时标记消息 key（翻页时更新），并记录加载开始
        CrashLog.instance.setActiveMediaKey(item.attachment.key)
        if (localPath == null) {
            viewModel.cacheAttachment(item.attachment)
        } else {
            CrashLog.instance.append("Media", "媒体预览加载开始 key=${item.attachment.key} type=${item.type} path=$localPath")
        }
    }
    // 图片页自己处理单击（放大时单击还原、未放大时关闭）与双击缩放；其余状态单击关闭。
    val imageHandlesTaps = localPath != null && item.type != MessagePartType.Video
    Box(
        modifier =
            modifier.pointerInput(imageHandlesTaps) {
                if (!imageHandlesTaps) detectTapGestures { onClose() }
            },
        contentAlignment = Alignment.Center,
    ) {
        when {
            localPath == null -> {
                Column(horizontalAlignment = Alignment.CenterHorizontally) {
                    V4Spinner(size = 36.dp, strokeWidth = 3.dp)
                    Spacer(Modifier.height(12.dp))
                    val status = uiState.attachmentCacheStatus[item.attachment.key]
                    Text(
                        text = appString(attachmentCacheStatusLabelRes(status) ?: R.string.caching_attachment),
                        color = Color.White,
                        modifier = Modifier.testTag("media-preview-status-${item.attachment.key.hashCode()}"),
                    )
                    if (status == "缓存失败") {
                        Spacer(Modifier.height(8.dp))
                        V4Button(
                            text = appString(R.string.retry),
                            onClick = { viewModel.cacheAttachment(item.attachment) },
                            icon = R.drawable.v4_ic_refresh,
                            modifier = Modifier.testTag("media-preview-retry-${item.attachment.key.hashCode()}"),
                        )
                    }
                }
            }
            item.type == MessagePartType.Video -> VideoPreviewPage(localPath, item.attachment)
            else -> ImagePreviewPage(localPath, item.attachment, onClose = onClose, onZoomChanged = onZoomChanged)
        }
    }
}

@Composable
internal fun ImagePreviewPage(
    localPath: String,
    attachment: MessageAttachment,
    onClose: () -> Unit = {},
    onZoomChanged: (Boolean) -> Unit = {},
) {
    val bitmap = rememberAttachmentImage(localPath, maxDimension = 1280)
    if (bitmap != null) {
        var scale by remember(localPath) { mutableFloatStateOf(1f) }
        var offset by remember(localPath) { mutableStateOf(Offset.Zero) }
        var viewport by remember { mutableStateOf(IntSize.Zero) }
        LaunchedEffect(scale > 1.01f) { onZoomChanged(scale > 1.01f) }
        Image(
            bitmap = bitmap,
            contentDescription = attachment.displayName,
            modifier =
                Modifier
                    .fillMaxSize()
                    .onSizeChanged { viewport = it }
                    .pointerInput(localPath) {
                        detectTapGestures(
                            onTap = {
                                if (scale > 1.01f) {
                                    scale = 1f
                                    offset = Offset.Zero
                                } else {
                                    onClose()
                                }
                            },
                            onDoubleTap = {
                                if (scale > 1.01f) {
                                    scale = 1f
                                    offset = Offset.Zero
                                } else {
                                    scale = DOUBLE_TAP_ZOOM
                                }
                            },
                        )
                    }
                    .pointerInput(localPath) {
                        // 仅在双指或已放大时消费手势；未放大的单指横滑交给 Pager 翻页。
                        awaitEachGesture {
                            awaitFirstDown(requireUnconsumed = false)
                            do {
                                val event = awaitPointerEvent()
                                val multiTouch = event.changes.count { it.pressed } > 1
                                if (multiTouch || scale > 1.01f) {
                                    val zoom = event.calculateZoom()
                                    val pan = event.calculatePan()
                                    scale = (scale * zoom).coerceIn(1f, MAX_ZOOM)
                                    offset = if (scale <= 1.01f) Offset.Zero else clampPan(offset + pan, viewport, scale)
                                    event.changes.forEach { if (it.positionChanged()) it.consume() }
                                }
                            } while (event.changes.any { it.pressed && !it.changedToUp() })
                        }
                    }
                    .graphicsLayer {
                        scaleX = scale
                        scaleY = scale
                        translationX = offset.x
                        translationY = offset.y
                    },
            contentScale = ContentScale.Fit,
        )
    } else {
        Column(horizontalAlignment = Alignment.CenterHorizontally) {
            V4Icon(R.drawable.v4_ic_image, contentDescription = null, tint = Color.White.copy(alpha = 0.7f), size = 48.dp)
            Spacer(Modifier.height(8.dp))
            Text(
                text = attachment.displayName,
                color = Color.White,
                textAlign = TextAlign.Center,
            )
        }
    }
}

@Composable
internal fun VideoPreviewPage(
    localPath: String,
    attachment: MessageAttachment,
) {
    val context = LocalContext.current
    var playFailed by remember(localPath) { mutableStateOf(false) }
    var prepared by remember(localPath) { mutableStateOf(false) }
    var isPlaying by remember(localPath) { mutableStateOf(false) }
    var positionMs by remember(localPath) { mutableIntStateOf(0) }
    var durationMs by remember(localPath) { mutableIntStateOf(0) }
    var dragging by remember(localPath) { mutableStateOf(false) }
    var muted by remember(localPath) { mutableStateOf(false) }
    var player by remember(localPath) { mutableStateOf<MediaPlayer?>(null) }
    val videoView =
        remember(localPath) {
            VideoView(context).apply {
                setOnPreparedListener { mp ->
                    playFailed = false
                    player = mp
                    durationMs = runCatching { mp.duration }.getOrDefault(0).coerceAtLeast(0)
                    prepared = true
                    // U5：媒体播放路径写入崩溃日志缓冲
                    CrashLog.instance.append("Media", "视频播放准备完成 path=$localPath key=${attachment.key}")
                    start()
                    isPlaying = true
                }
                setOnCompletionListener {
                    isPlaying = false
                    positionMs = durationMs
                }
                // 机型解码器不支持/文件损坏时吞掉异步错误，避免 VideoView 弹系统错误框；
                // 播放状态由 playFailed 呈现，dispose 时 stopPlayback 已在 runCatching 内兜底
                setOnErrorListener { _, what, extra ->
                    playFailed = true
                    prepared = false
                    isPlaying = false
                    CrashLog.instance.append("Media", "视频播放失败 what=$what extra=$extra path=$localPath key=${attachment.key}")
                    true
                }
            }
        }
    val lifecycleOwner = androidx.lifecycle.compose.LocalLifecycleOwner.current
    DisposableEffect(lifecycleOwner, videoView) {
        val observer = androidx.lifecycle.LifecycleEventObserver { _, event ->
            if (event == androidx.lifecycle.Lifecycle.Event.ON_PAUSE || event == androidx.lifecycle.Lifecycle.Event.ON_STOP) {
                runCatching {
                    if (videoView.isPlaying) {
                        videoView.pause()
                        isPlaying = false
                    }
                }
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose {
            lifecycleOwner.lifecycle.removeObserver(observer)
            // MediaPlayer 处于 Error 状态时 stop() 会抛 IllegalStateException（Error 状态仅
            // 允许 reset/release），必须在主线程兜底，否则关闭预览直接闪退
            runCatching { videoView.stopPlayback() }
        }
    }
    LaunchedEffect(player, muted) {
        val volume = if (muted) 0f else 1f
        runCatching { player?.setVolume(volume, volume) }
    }
    LaunchedEffect(videoView, prepared) {
        while (prepared) {
            if (!dragging) positionMs = runCatching { videoView.currentPosition }.getOrDefault(positionMs)
            isPlaying = runCatching { videoView.isPlaying }.getOrDefault(false)
            delay(200)
        }
    }
    val togglePlayback = {
        if (prepared) {
            runCatching {
                if (videoView.isPlaying) {
                    videoView.pause()
                    isPlaying = false
                } else {
                    if (durationMs > 0 && positionMs >= durationMs - 300) videoView.seekTo(0)
                    videoView.start()
                    isPlaying = true
                }
            }
        }
    }
    Box(modifier = Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
        // 用 key(localPath) 确保复用槽位切换视频时 AndroidView 重跑 factory 绑定新的 VideoView。
        androidx.compose.runtime.key(localPath) {
            AndroidView(
                factory = { videoView },
                update = { view ->
                    // AndroidView 的 update 在每次重组都会回调（附件缓存状态变化会频繁触发
                    // 重组）；仅当路径变化时重设视频源，避免反复 reset MediaPlayer 放大
                    // 状态机竞态并造成视频重载闪烁
                    if (view.tag != localPath) {
                        view.tag = localPath
                        CrashLog.instance.append("Media", "视频加载开始 path=$localPath key=${attachment.key}")
                        view.setVideoPath(localPath)
                    }
                },
                modifier =
                    Modifier
                        .fillMaxSize()
                        .testTag("media-preview-video-${attachment.key.hashCode()}"),
            )
        }
        if (playFailed) {
            Text(
                text = appString(R.string.video_unplayable),
                color = Color.White,
                style = V4Theme.typography.md,
            )
        } else if (prepared && !isPlaying) {
            val latestToggle by androidx.compose.runtime.rememberUpdatedState(togglePlayback)
            Box(
                modifier =
                    Modifier
                        .size(64.dp)
                        .clip(CircleShape)
                        .background(Color.Black.copy(alpha = 0.45f))
                        .pointerInput(localPath) { detectTapGestures { latestToggle() } }
                        .testTag("media-preview-video-center-play"),
                contentAlignment = Alignment.Center,
            ) {
                V4Icon(R.drawable.v4_ic_play, contentDescription = appString(R.string.play_video), tint = Color.White, size = 36.dp)
            }
        }
        if (!playFailed) {
            // 底栏：播放/暂停、当前时间、进度条、总时长、静音；吞掉空白处单击避免误关预览。
            Row(
                modifier =
                    Modifier
                        .align(Alignment.BottomCenter)
                        .fillMaxWidth()
                        .background(Brush.verticalGradient(listOf(Color.Transparent, PreviewScrim)))
                        .navigationBarsPadding()
                        .height(56.dp)
                        .padding(horizontal = 4.dp)
                        .pointerInput(Unit) { detectTapGestures { } }
                        .testTag("media-preview-video-controls"),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                IconButton(
                    onClick = { togglePlayback() },
                    enabled = prepared,
                    modifier = Modifier.testTag("media-preview-video-toggle"),
                ) {
                    V4Icon(
                        if (isPlaying) R.drawable.v4_ic_pause else R.drawable.v4_ic_play,
                        contentDescription = appString(if (isPlaying) R.string.video_pause else R.string.play_video),
                        tint = Color.White,
                    )
                }
                Text(
                    text = formatPlaybackTime(positionMs),
                    color = Color.White,
                    fontSize = 12.sp,
                    modifier = Modifier.testTag("media-preview-video-position"),
                )
                val seekLabel = appString(R.string.video_seek)
                Slider(
                    value = if (durationMs > 0) (positionMs.toFloat() / durationMs).coerceIn(0f, 1f) else 0f,
                    onValueChange = {
                        dragging = true
                        positionMs = (it * durationMs).toInt()
                    },
                    onValueChangeFinished = {
                        runCatching { videoView.seekTo(positionMs) }
                        dragging = false
                    },
                    enabled = prepared && durationMs > 0,
                    colors =
                        SliderDefaults.colors(
                            thumbColor = Color.White,
                            activeTrackColor = Color.White,
                            inactiveTrackColor = Color.White.copy(alpha = 0.3f),
                            disabledThumbColor = Color.White.copy(alpha = 0.4f),
                            disabledActiveTrackColor = Color.White.copy(alpha = 0.4f),
                            disabledInactiveTrackColor = Color.White.copy(alpha = 0.2f),
                        ),
                    modifier =
                        Modifier
                            .weight(1f)
                            .padding(horizontal = 6.dp)
                            .testTag("media-preview-video-seek")
                            .semanticsDescription(seekLabel),
                )
                Text(
                    text = formatPlaybackTime(durationMs),
                    color = Color.White.copy(alpha = 0.8f),
                    fontSize = 12.sp,
                    modifier = Modifier.testTag("media-preview-video-duration"),
                )
                IconButton(
                    onClick = { muted = !muted },
                    modifier = Modifier.testTag("media-preview-video-mute"),
                ) {
                    Icon(
                        if (muted) Icons.AutoMirrored.Filled.VolumeOff else Icons.AutoMirrored.Filled.VolumeUp,
                        contentDescription = appString(if (muted) R.string.video_unmute else R.string.video_mute),
                        tint = Color.White,
                    )
                }
            }
        }
    }
}

private fun Modifier.semanticsDescription(description: String): Modifier =
    this.then(
        Modifier.semantics { contentDescription = description },
    )
