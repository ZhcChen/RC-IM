package com.redcode.im.androidapp.ui.v4

import androidx.compose.runtime.remember
import androidx.compose.ui.graphics.graphicsLayer

import androidx.annotation.DrawableRes
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R

/**
 * 空态（原型 `K.empty`）：84dp 主色浅底圆 + 40dp 主色图标、标题（fs-lg）、说明（次要色）、可选动作（次要按钮）。
 */
@Composable
fun V4EmptyState(
    title: String,
    modifier: Modifier = Modifier,
    @DrawableRes icon: Int = R.drawable.v4_ic_chats,
    text: String? = null,
    actionLabel: String? = null,
    onAction: (() -> Unit)? = null,
) {
    V4StatePanel(title, modifier, icon, text, actionLabel, onAction, error = false)
}

/** 错误态（原型 `K.empty({ tone: "error" })`）：危险色浅底圆 + 危险色图标，动作为主按钮（默认“重试”）。 */
@Composable
fun V4ErrorState(
    title: String,
    modifier: Modifier = Modifier,
    @DrawableRes icon: Int = R.drawable.v4_ic_alert,
    text: String? = null,
    actionLabel: String? = null,
    onRetry: (() -> Unit)? = null,
) {
    V4StatePanel(
        title,
        modifier,
        icon,
        text,
        actionLabel ?: if (onRetry != null) stringResource(R.string.v4_action_retry) else null,
        onRetry,
        error = true,
    )
}

@Composable
private fun V4StatePanel(
    title: String,
    modifier: Modifier,
    @DrawableRes icon: Int,
    text: String?,
    actionLabel: String?,
    onAction: (() -> Unit)?,
    error: Boolean,
) {
    val colors = V4Theme.colors
    Column(
        modifier
            .fillMaxWidth()
            .padding(horizontal = 40.dp, vertical = 60.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Box(
            Modifier
                .padding(bottom = 8.dp)
                .size(84.dp)
                .background(if (error) colors.dangerSoft else colors.accentSoft, CircleShape),
            contentAlignment = Alignment.Center,
        ) {
            V4Icon(icon, contentDescription = null, size = 40.dp, tint = if (error) colors.danger else colors.accent)
        }
        Text(title, style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold), color = colors.text, textAlign = TextAlign.Center)
        if (text != null) {
            Text(
                text,
                style = V4Theme.typography.md.copy(lineHeight = V4Theme.typography.md.fontSize * 1.5f),
                color = colors.textSecondary,
                textAlign = TextAlign.Center,
                modifier = Modifier.padding(bottom = 8.dp),
            )
        }
        if (actionLabel != null && onAction != null) {
            V4Button(actionLabel, onClick = onAction, kind = if (error) V4ButtonKind.Primary else V4ButtonKind.Secondary)
        }
    }
}

/** 旋转加载圈（原型 `.gx-spin`）：分隔线色圆环 + 主色弧段，0.8s 一圈。 */
@Composable
fun V4Spinner(
    modifier: Modifier = Modifier,
    size: Dp = 16.dp,
    strokeWidth: Dp = 2.dp,
    color: androidx.compose.ui.graphics.Color? = null,
    trackColor: androidx.compose.ui.graphics.Color? = null,
) {
    val colors = V4Theme.colors
    val arcColor = color ?: colors.accent
    val ringColor = trackColor ?: colors.separator
    val transition = rememberInfiniteTransition(label = "spin")
    val angleState = transition.animateFloat(0f, 360f, infiniteRepeatable(tween(800, easing = LinearEasing), RepeatMode.Restart), label = "spinAngle")
    val density = androidx.compose.ui.platform.LocalDensity.current
    val strokePx = with(density) { strokeWidth.toPx() }
    val trackStroke = remember(strokePx) { Stroke(strokePx) }
    val arcStroke = remember(strokePx) { Stroke(strokePx, cap = StrokeCap.Butt) }
    Canvas(modifier.size(size).graphicsLayer { rotationZ = angleState.value }) {
        val inset = strokePx / 2
        val arcSize = androidx.compose.ui.geometry.Size(this.size.width - strokePx, this.size.height - strokePx)
        val topLeft = androidx.compose.ui.geometry.Offset(inset, inset)
        drawArc(ringColor, 0f, 360f, false, topLeft, arcSize, style = trackStroke)
        drawArc(arcColor, -90f, 90f, false, topLeft, arcSize, style = arcStroke)
    }
}

/** 加载态（原型 `.gx-more-spin` / 列表加载）：加载圈 + 次要色文字，最小高 40。 */
@Composable
fun V4Loading(modifier: Modifier = Modifier, text: String? = null) {
    val colors = V4Theme.colors
    Row(
        modifier
            .fillMaxWidth()
            .padding(vertical = 12.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp, Alignment.CenterHorizontally),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        V4Spinner()
        Text(text ?: stringResource(R.string.v4_loading), style = V4Theme.typography.sm, color = colors.textSecondary)
    }
}

/**
 * 按 [V4ContentPhase] 切换加载 / 错误 / 空态与内容（011 T031 全局统一组件；原型 `K.empty`、`.gx-more-spin`）。
 * 错误态：标题（[errorTitle]，缺省用错误文案）+ 说明 + 主按钮“重试”；空态可带一个次要动作。各状态的测试标签可由调用方指定。
 */
@Composable
fun V4ContentStateView(
    phase: V4ContentPhase,
    emptyTitle: String,
    modifier: Modifier = Modifier,
    @DrawableRes emptyIcon: Int = R.drawable.v4_ic_inbox,
    emptyText: String? = null,
    emptyActionLabel: String? = null,
    onEmptyAction: (() -> Unit)? = null,
    errorTitle: String? = null,
    onRetry: (() -> Unit)? = null,
    loadingText: String? = null,
    loadingTag: String = "v4-state-loading",
    errorTag: String = "v4-state-error",
    retryTag: String = "v4-state-retry",
    emptyTag: String = "v4-state-empty",
    content: @Composable () -> Unit,
) {
    when (phase) {
        V4ContentPhase.Content -> content()
        V4ContentPhase.Loading -> V4Loading(modifier.padding(top = 24.dp).testTag(loadingTag), text = loadingText)
        is V4ContentPhase.Error ->
            Column(modifier.fillMaxWidth(), horizontalAlignment = Alignment.CenterHorizontally) {
                V4ErrorState(
                    title = errorTitle ?: phase.message,
                    text = phase.message.takeIf { errorTitle != null && it != errorTitle },
                    modifier = Modifier.testTag(errorTag),
                )
                if (onRetry != null) {
                    V4Button(
                        stringResource(R.string.v4_action_retry),
                        onClick = onRetry,
                        modifier = Modifier.padding(bottom = 24.dp).testTag(retryTag),
                    )
                }
            }
        V4ContentPhase.Empty ->
            V4EmptyState(
                title = emptyTitle,
                icon = emptyIcon,
                text = emptyText,
                actionLabel = emptyActionLabel,
                onAction = onEmptyAction,
                modifier = modifier.testTag(emptyTag),
            )
    }
}
