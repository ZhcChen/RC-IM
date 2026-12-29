package com.redcode.im.androidapp.feature.chat

import androidx.lifecycle.compose.collectAsStateWithLifecycle

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.State
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.collectAsState
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.data.media.formatFileSize
import com.redcode.im.androidapp.data.upload.UploadProgress
import com.redcode.im.androidapp.data.upload.UploadProgressHub
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.feature.chat.v4.V4IndeterminateBar
import com.redcode.im.androidapp.feature.chat.v4.v4BubblePalette
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Theme

/**
 * 某个本地附件气泡的上传上下文。气泡内的媒体块/文件块通过 [LocalBubbleUpload] 读取它，
 * 并只订阅自己消息 id 的进度流，因此进度变化只重组进度叶子节点，不触发列表其它部分重组。
 */
internal class BubbleUploadContext(
    val messageId: String,
    val status: MessageStatus,
    val hub: UploadProgressHub,
    val onCancel: () -> Unit,
    val onRetry: () -> Unit,
)

internal val LocalBubbleUpload = compositionLocalOf<BubbleUploadContext?> { null }

@Composable
private fun rememberUploadProgress(context: BubbleUploadContext): State<UploadProgress?> =
    context.hub.progressOf(context.messageId).collectAsStateWithLifecycle(initialValue = context.hub.currentOf(context.messageId))

private val ScrimColor = Color(0x80000000)

/** 本地图片/视频缩略块上的上传覆盖层：环形进度 + 百分比 + 已传/总大小 + 取消；失败时显示重试。 */
@Composable
internal fun MediaUploadOverlay(
    context: BubbleUploadContext,
    compact: Boolean,
    modifier: Modifier = Modifier,
) {
    val id = context.messageId
    if (context.status == MessageStatus.Failed) {
        Box(
            modifier =
                modifier
                    .background(ScrimColor)
                    .clickable(onClick = context.onRetry)
                    .testTag("upload-failed-$id"),
            contentAlignment = Alignment.Center,
        ) {
            Column(horizontalAlignment = Alignment.CenterHorizontally) {
                Box(
                    modifier = Modifier.size(if (compact) 34.dp else 44.dp).background(Color(0xCC0F172A), CircleShape),
                    contentAlignment = Alignment.Center,
                ) {
                    V4Icon(R.drawable.v4_ic_refresh, contentDescription = appString(R.string.upload_retry), tint = Color.White, size = if (compact) 20.dp else 26.dp)
                }
                if (!compact) {
                    Spacer(Modifier.height(6.dp))
                    Text(appString(R.string.upload_failed_tap_retry), color = Color.White, fontSize = 12.sp, fontWeight = FontWeight.Medium)
                }
            }
        }
        return
    }
    val progress by rememberUploadProgress(context)
    val current = progress
    val cancelLabel = appString(R.string.upload_cancel)
    Box(modifier = modifier.background(ScrimColor).testTag("upload-overlay-$id"), contentAlignment = Alignment.Center) {
        Column(horizontalAlignment = Alignment.CenterHorizontally) {
            Box(
                modifier =
                    Modifier
                        .size(if (compact) 40.dp else 54.dp)
                        .clip(CircleShape)
                        .background(Color(0x990F172A))
                        .clickable(onClick = context.onCancel)
                        // 011 T052（L4）：读屏读本地化“取消上传”，不再读测试用字面量；内部图标不再重复朗读。
                        .semantics { contentDescription = cancelLabel }
                        .testTag("upload-cancel-$id"),
                contentAlignment = Alignment.Center,
            ) {
                if (current == null || current.totalBytes <= 0L) {
                    V4Spinner(size = if (compact) 32.dp else 44.dp, strokeWidth = 2.5.dp)
                } else {
                    ProgressRing(fraction = current.fraction, size = if (compact) 32.dp else 44.dp)
                }
                V4Icon(R.drawable.v4_ic_close, contentDescription = null, tint = Color.White, size = if (compact) 14.dp else 18.dp)
            }
            Spacer(Modifier.height(if (compact) 3.dp else 6.dp))
            Text(
                text = progressLabel(current, compact),
                color = Color.White,
                fontSize = if (compact) 10.sp else 12.sp,
                fontWeight = FontWeight.Medium,
                modifier = Modifier.testTag("upload-label-$id"),
            )
            if (!compact && current != null && current.totalBytes > 0L && current.sentBytes < current.totalBytes) {
                Text(
                    text = "${formatFileSize(current.sentBytes)} / ${formatFileSize(current.totalBytes)}",
                    color = Color(0xE6FFFFFF),
                    fontSize = 11.sp,
                    modifier = Modifier.testTag("upload-bytes-$id"),
                )
            }
        }
    }
}

@Composable
private fun progressLabel(progress: UploadProgress?, compact: Boolean): String =
    when {
        progress == null || progress.totalBytes <= 0L -> appString(R.string.upload_preparing)
        progress.sentBytes >= progress.totalBytes -> appString(R.string.upload_processing)
        else -> "${progress.percent}%"
    }

@Composable
private fun ProgressRing(fraction: Float, size: Dp) {
    Canvas(modifier = Modifier.size(size)) {
        val stroke = 2.5.dp.toPx()
        val inset = stroke / 2f
        val arcSize = Size(this.size.width - stroke, this.size.height - stroke)
        drawArc(
            color = Color(0x55FFFFFF),
            startAngle = 0f,
            sweepAngle = 360f,
            useCenter = false,
            topLeft = Offset(inset, inset),
            size = arcSize,
            style = Stroke(width = stroke),
        )
        drawArc(
            color = Color.White,
            startAngle = -90f,
            sweepAngle = 360f * fraction.coerceIn(0f, 1f),
            useCenter = false,
            topLeft = Offset(inset, inset),
            size = arcSize,
            style = Stroke(width = stroke, cap = StrokeCap.Round),
        )
    }
}

/** 文件气泡里的上传行：线性进度条 + 百分比 + 已传/总大小 + 取消；失败显示重试。 */
@Composable
internal fun FileUploadStatus(
    context: BubbleUploadContext,
    isSelf: Boolean,
    modifier: Modifier = Modifier,
) {
    val id = context.messageId
    // v4 气泡配色：说明文字用气泡次要色，进度用气泡强调色（己方为气泡辅助色）。
    val palette = v4BubblePalette(V4Theme.colors, isSelf)
    val textColor = palette.secondaryText
    if (context.status == MessageStatus.Failed) {
        Row(
            modifier = modifier.clickable(onClick = context.onRetry).testTag("upload-failed-$id"),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            V4Icon(R.drawable.v4_ic_refresh, contentDescription = appString(R.string.upload_retry), tint = palette.accent, size = 16.dp)
            Spacer(Modifier.width(4.dp))
            Text(appString(R.string.upload_failed_tap_retry), color = textColor, fontSize = 11.sp, fontWeight = FontWeight.Medium)
        }
        return
    }
    val progress by rememberUploadProgress(context)
    val current = progress
    Row(modifier = modifier.testTag("upload-overlay-$id"), verticalAlignment = Alignment.CenterVertically) {
        Column(modifier = Modifier.weight(1f)) {
            if (current == null || current.totalBytes <= 0L || current.sentBytes >= current.totalBytes) {
                UploadBar(fraction = null, color = palette.accent, track = textColor.copy(alpha = 0.25f))
            } else {
                UploadBar(fraction = current.fraction, color = palette.accent, track = textColor.copy(alpha = 0.25f))
            }
            Spacer(Modifier.height(3.dp))
            Text(
                text =
                    when {
                        current == null || current.totalBytes <= 0L -> appString(R.string.upload_preparing)
                        current.sentBytes >= current.totalBytes -> appString(R.string.upload_processing)
                        else -> "${current.percent}% · ${formatFileSize(current.sentBytes)} / ${formatFileSize(current.totalBytes)}"
                    },
                color = textColor,
                fontSize = 11.sp,
                modifier = Modifier.testTag("upload-label-$id"),
            )
        }
        Spacer(Modifier.width(8.dp))
        Box(
            modifier =
                Modifier
                    .size(28.dp)
                    .clip(CircleShape)
                    .clickable(onClick = context.onCancel)
                    .testTag("upload-cancel-$id"),
            contentAlignment = Alignment.Center,
        ) {
            V4Icon(R.drawable.v4_ic_close, contentDescription = appString(R.string.upload_cancel), tint = textColor, size = 16.dp)
        }
    }
}

/**
 * 文件上传细进度条：[fraction] 为 null（准备中 / 处理中）时是不定进度。
 * 文件气泡按内容定宽（`IntrinsicSize.Max`），这里不能用 `BoxWithConstraints` 等 SubcomposeLayout（D1）。
 */
@Composable
private fun UploadBar(fraction: Float?, color: Color, track: Color) {
    val trackModifier = Modifier.fillMaxWidth().height(3.dp).clip(RoundedCornerShape(2.dp)).background(track).testTag("upload-bar")
    if (fraction == null) {
        V4IndeterminateBar(color = color, modifier = trackModifier)
    } else {
        Box(trackModifier) {
            Box(Modifier.fillMaxWidth(fraction.coerceIn(0f, 1f)).height(3.dp).background(color, RoundedCornerShape(2.dp)))
        }
    }
}
