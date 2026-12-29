package com.redcode.im.androidapp.feature.chat.v4

import androidx.annotation.DrawableRes
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Alert
import com.redcode.im.androidapp.ui.v4.V4BackButton
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4OverlayHost
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle
import com.redcode.im.androidapp.ui.v4.shell.V4ShellChrome
import com.redcode.im.androidapp.ui.v4.v4Glass
import kotlinx.coroutines.delay

// 聊天模块 v4 收尾（011 T031）的私有小组件：页面骨架、轻提示、确认框、输入栏上方的提示条、细进度条、输入框、胶囊按钮。
// 通用组件仍在 `ui/v4/`；这里只放聊天页与聊天子页共用的拼装。

/**
 * 聊天子页骨架（聊天信息、全局搜索、创建投票）：分组底色顶栏 + 内容（默认可滚动，避让输入法与导航栏）+ 同层浮层。
 * [header] 放在顶栏与滚动区之间（搜索框）；[footer] 固定在底部（主按钮）。
 */
@Composable
internal fun V4ChatPageScaffold(
    title: String,
    onBack: (() -> Unit)?,
    modifier: Modifier = Modifier,
    backTag: String = "chat-v4-back",
    navigation: (@Composable RowScope.() -> Unit)? = null,
    scrollable: Boolean = true,
    header: @Composable ColumnScope.() -> Unit = {},
    footer: @Composable ColumnScope.() -> Unit = {},
    overlay: @Composable BoxScope.() -> Unit = {},
    content: @Composable ColumnScope.() -> Unit,
) {
    val colors = V4Theme.colors
    V4ShellChrome {
        Box(modifier.fillMaxSize().background(colors.groupedBackground)) {
            Column(Modifier.fillMaxSize().imePadding()) {
                V4TopBar(
                    title = title,
                    style = V4TopBarStyle.Grouped,
                    navigation = navigation ?: onBack?.let { back -> { V4BackButton(back, Modifier.testTag(backTag)) } },
                )
                header()
                Column(
                    Modifier
                        .weight(1f)
                        .fillMaxWidth()
                        .then(if (scrollable) Modifier.verticalScroll(rememberScrollState()) else Modifier),
                ) {
                    content()
                    if (scrollable) Spacer(Modifier.height(24.dp))
                }
                footer()
                Box(Modifier.navigationBarsPadding())
            }
            overlay()
        }
    }
}

/**
 * 由消息驱动的轻提示（原型 `.kit-toast.glass`）：[message] 非空时弹出，[durationMillis] 后回调 [onDismiss]。
 * 与 `V4ToastHost` 同款玻璃胶囊，但状态由调用方持有（聊天页的错误提示来自 ViewModel）；最多三行。
 */
@Composable
internal fun BoxScope.V4ChatToast(
    message: String?,
    onDismiss: () -> Unit,
    modifier: Modifier = Modifier,
    durationMillis: Long = 2800L,
    testTag: String = "redcode-toast",
) {
    val colors = V4Theme.colors
    val last = remember { arrayOf("") }
    message?.let { last[0] = it }
    LaunchedEffect(message) {
        if (message != null) {
            delay(durationMillis)
            onDismiss()
        }
    }
    AnimatedVisibility(
        visible = message != null,
        modifier = modifier.align(Alignment.TopCenter).padding(top = 64.dp, start = 24.dp, end = 24.dp),
        enter = fadeIn(tween(200)) + scaleIn(tween(200, easing = V4Theme.motion.easing), initialScale = 0.88f),
        exit = fadeOut(tween(200)) + scaleOut(tween(200), targetScale = 0.94f),
    ) {
        Box(
            Modifier
                .v4Glass(RoundedCornerShape(20.dp), opaqueWithoutSource = true)
                .padding(horizontal = 18.dp, vertical = 10.dp)
                .testTag(testTag),
        ) {
            Text(
                last[0],
                style = V4Theme.typography.sm.copy(fontWeight = FontWeight.Medium),
                color = colors.text,
                textAlign = TextAlign.Center,
                maxLines = 3,
                overflow = TextOverflow.Ellipsis,
            )
        }
    }
}

/** 全屏确认框（独立窗口，盖住输入栏与外壳）：[onDismissed] 在退场动画结束后回调，调用方在这里把它移出组合。 */
@Composable
internal fun V4ChatConfirm(
    title: String,
    text: String?,
    confirmLabel: String,
    onConfirm: () -> Unit,
    onDismissed: () -> Unit,
    danger: Boolean = true,
    confirmTestTag: String? = null,
) {
    V4OverlayHost(onDismissed = onDismissed) { visible, dismiss ->
        V4Alert(
            visible = visible,
            title = title,
            text = text,
            confirmLabel = confirmLabel,
            cancelLabel = appString(R.string.cancel),
            danger = danger,
            confirmTestTag = confirmTestTag,
            onConfirm = onConfirm,
            onDismiss = dismiss,
        )
    }
}

/**
 * 输入栏上方的玻璃提示条（原型 `.cbar.glass`）：主色图标 + 左侧主色竖线的标题 / 说明 + 右侧关闭钮；
 * [body] 为 null 时只有标题；[content] 追加在说明下方（编辑框、开关等）。
 */
@Composable
internal fun V4ComposerContextBar(
    @DrawableRes icon: Int,
    title: String,
    modifier: Modifier = Modifier,
    body: String? = null,
    titleColor: androidx.compose.ui.graphics.Color? = null,
    onClose: (() -> Unit)? = null,
    closeDescription: String? = null,
    closeEnabled: Boolean = true,
    closeTag: String? = null,
    leading: (@Composable () -> Unit)? = null,
    trailing: (@Composable RowScope.() -> Unit)? = null,
    content: (@Composable ColumnScope.() -> Unit)? = null,
) {
    val colors = V4Theme.colors
    Row(
        modifier
            .fillMaxWidth()
            .heightIn(min = 48.dp)
            .v4ComposerGlass(colors, RoundedCornerShape(16.dp))
            .padding(start = 12.dp, end = 6.dp, top = 6.dp, bottom = 6.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        if (leading != null) leading() else V4Icon(icon, contentDescription = null, tint = colors.accent)
        Row(Modifier.weight(1f), verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.width(2.dp).heightIn(min = 32.dp).background(colors.accent))
            Column(Modifier.padding(start = 8.dp).fillMaxWidth()) {
                Text(
                    title,
                    style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
                    color = titleColor ?: colors.accent,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                )
                if (body != null) {
                    Text(body, style = V4Theme.typography.sm, color = colors.textSecondary, maxLines = 2, overflow = TextOverflow.Ellipsis)
                }
                content?.invoke(this)
            }
        }
        trailing?.invoke(this)
        if (onClose != null) {
            V4CircleIconButton(
                icon = R.drawable.v4_ic_close,
                contentDescription = closeDescription ?: appString(R.string.cancel),
                onClick = onClose,
                enabled = closeEnabled,
                modifier = if (closeTag != null) Modifier.testTag(closeTag) else Modifier,
            )
        }
    }
}

/** 34dp 圆形图标按钮（原型 `.cbar-close`）：无底色，按下无涟漪；[filled] 时主色实底白图标。 */
@Composable
internal fun V4CircleIconButton(
    @DrawableRes icon: Int,
    contentDescription: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    filled: Boolean = false,
    size: Dp = 34.dp,
) {
    val colors = V4Theme.colors
    Box(
        modifier
            .size(size)
            .clip(CircleShape)
            .background(if (filled) colors.accent else androidx.compose.ui.graphics.Color.Transparent)
            .clickable(remember { MutableInteractionSource() }, indication = null, enabled = enabled, role = Role.Button, onClick = onClick)
            .alpha(if (enabled) 1f else 0.4f),
        contentAlignment = Alignment.Center,
    ) {
        V4Icon(
            icon,
            contentDescription = contentDescription,
            size = 18.dp,
            tint = if (filled) androidx.compose.ui.graphics.Color.White else colors.icon,
        )
    }
}

/**
 * 细进度条（原型 `.st-progress`）：[fraction] 为 null 时是来回移动的不定进度。
 *
 * 只用 Box 与绘制实现，不用 `BoxWithConstraints`（SubcomposeLayout）：进度条会被放进按内容定宽的气泡
 * （`Modifier.width(IntrinsicSize.Max)`），SubcomposeLayout 不支持 intrinsic 测量，会直接抛
 * `IllegalStateException`（011 T032 缺陷 D1：发送文件即崩溃）。
 */
@Composable
internal fun V4ChatLinearProgress(fraction: Float?, modifier: Modifier = Modifier, height: Dp = 3.dp) {
    val colors = V4Theme.colors
    val track =
        modifier
            .fillMaxWidth()
            .height(height)
            .clip(CircleShape)
            .background(colors.separator)
    if (fraction != null) {
        Box(track) {
            Box(Modifier.fillMaxWidth(fraction.coerceIn(0f, 1f)).height(height).background(colors.accent, CircleShape))
        }
    } else {
        V4IndeterminateBar(color = colors.accent, modifier = track)
    }
}

/**
 * 不定进度的移动段（宽 35%，从左外侧滑到右外侧，1.1 秒一圈）。在绘制阶段读取动画值，
 * 只重绘不重组；不依赖父级约束，因此在 intrinsic 测量下也安全（intrinsic 宽度为 0，跟随父级填充）。
 * 调用方负责轨道的尺寸、圆角裁剪与底色。
 */
@Composable
internal fun V4IndeterminateBar(color: Color, modifier: Modifier = Modifier) {
    val transition = rememberInfiniteTransition(label = "v4-indeterminate")
    val shift by transition.animateFloat(
        initialValue = -0.35f,
        targetValue = 1f,
        animationSpec = infiniteRepeatable(tween(1100, easing = LinearEasing), RepeatMode.Restart),
        label = "v4-indeterminate-shift",
    )
    Canvas(modifier) {
        drawRoundRect(
            color = color,
            topLeft = Offset(size.width * shift, 0f),
            size = Size(size.width * 0.35f, size.height),
            cornerRadius = CornerRadius(size.height / 2f),
        )
    }
}

/** 分组底色上的输入框（原型 `K.field`）：圆角 12 卡片底、可选大写小标题；[tag] 打在可输入的文本框上。 */
@Composable
internal fun V4ChatTextField(
    value: String,
    onValueChange: (String) -> Unit,
    tag: String,
    modifier: Modifier = Modifier,
    label: String? = null,
    placeholder: String? = null,
    enabled: Boolean = true,
    minLines: Int = 1,
    maxLines: Int = if (minLines <= 1) 1 else Int.MAX_VALUE,
    background: androidx.compose.ui.graphics.Color? = null,
) {
    val colors = V4Theme.colors
    val singleLine = maxLines <= 1
    Column(modifier.fillMaxWidth()) {
        if (label != null) {
            Text(
                label.uppercase(),
                style = V4Theme.typography.sectionTitle,
                color = colors.textSecondary,
                modifier = Modifier.padding(start = 16.dp, bottom = 6.dp),
            )
        }
        Box(
            Modifier
                .fillMaxWidth()
                .heightIn(min = 46.dp)
                .background(background ?: colors.sectionBackground, RoundedCornerShape(12.dp))
                .padding(horizontal = 14.dp, vertical = 12.dp),
            contentAlignment = if (singleLine) Alignment.CenterStart else Alignment.TopStart,
        ) {
            if (value.isEmpty() && placeholder != null) {
                Text(placeholder, style = V4Theme.typography.md, color = colors.textTertiary, maxLines = 1)
            }
            BasicTextField(
                value = value,
                onValueChange = onValueChange,
                enabled = enabled,
                singleLine = singleLine,
                minLines = minLines,
                maxLines = maxLines,
                textStyle = V4Theme.typography.md.copy(color = if (enabled) colors.text else colors.textSecondary),
                cursorBrush = SolidColor(colors.accent),
                modifier = Modifier.fillMaxWidth().testTag(tag),
            )
        }
    }
}

/** 主色浅底胶囊按钮（原型 `.chip`）：高 36、左右 14，可带图标；[selected] 时主色实底白字。 */
@Composable
internal fun V4ChatChip(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    @DrawableRes icon: Int? = null,
    enabled: Boolean = true,
    selected: Boolean = false,
) {
    val colors = V4Theme.colors
    val fg = if (selected) colors.accentText else colors.accent
    Row(
        modifier
            .heightIn(min = 36.dp)
            .widthIn(min = 36.dp)
            .clip(RoundedCornerShape(999.dp))
            .background(if (selected) colors.accent else colors.accentSoft)
            .clickable(remember { MutableInteractionSource() }, indication = null, enabled = enabled, role = Role.Button, onClick = onClick)
            .alpha(if (enabled) 1f else 0.4f)
            .padding(horizontal = 14.dp, vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        if (icon != null) V4Icon(icon, contentDescription = null, size = 16.dp, tint = fg)
        Text(text, style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold), color = fg, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}
