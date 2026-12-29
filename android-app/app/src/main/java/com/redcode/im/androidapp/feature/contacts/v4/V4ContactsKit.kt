package com.redcode.im.androidapp.feature.contacts.v4

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.v4Glass

// 联系人模块的小组件（原型 `kit.css` 的 `.field`、`.ct-pill`、`.btn`、`.cell.member`、表单弹窗），
// 只在本模块使用；通用组件仍在 `ui/v4/`。

/** 输入框（原型 `K.field`）：上方小标题、圆角 12 的分组底卡片、可选前缀 / 后缀、下方提示或错误。 */
@Composable
internal fun V4Field(
    value: String,
    onValueChange: (String) -> Unit,
    modifier: Modifier = Modifier,
    label: String? = null,
    placeholder: String? = null,
    prefix: String? = null,
    suffix: String? = null,
    hint: String? = null,
    error: String? = null,
    singleLine: Boolean = true,
    minLines: Int = 1,
    keyboardType: KeyboardType = KeyboardType.Text,
    imeAction: ImeAction = ImeAction.Done,
    onImeAction: (() -> Unit)? = null,
    fieldTag: String? = null,
) {
    val colors = V4Theme.colors
    Column(modifier.fillMaxWidth()) {
        if (label != null) {
            Text(
                label.uppercase(),
                style = V4Theme.typography.sectionTitle,
                color = colors.textSecondary,
                modifier = Modifier.padding(start = 16.dp, bottom = 6.dp),
            )
        }
        Row(
            Modifier
                .fillMaxWidth()
                .heightIn(min = 46.dp)
                .background(colors.sectionBackground, RoundedCornerShape(12.dp))
                .then(if (error != null) Modifier.border(1.dp, colors.danger, RoundedCornerShape(12.dp)) else Modifier)
                .padding(horizontal = 14.dp, vertical = 10.dp),
            verticalAlignment = if (singleLine) Alignment.CenterVertically else Alignment.Top,
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            if (prefix != null) Text(prefix, style = V4Theme.typography.md, color = colors.textSecondary, maxLines = 1)
            Box(Modifier.weight(1f)) {
                if (value.isEmpty() && placeholder != null) {
                    Text(placeholder, style = V4Theme.typography.md, color = colors.textTertiary, maxLines = if (singleLine) 1 else minLines)
                }
                BasicTextField(
                    value = value,
                    onValueChange = onValueChange,
                    singleLine = singleLine,
                    minLines = if (singleLine) 1 else minLines,
                    textStyle = V4Theme.typography.md.copy(color = colors.text),
                    cursorBrush = SolidColor(colors.accent),
                    keyboardOptions = KeyboardOptions(keyboardType = keyboardType, imeAction = imeAction),
                    keyboardActions = KeyboardActions(onAny = { onImeAction?.invoke() }),
                    modifier = Modifier.fillMaxWidth().then(if (fieldTag != null) Modifier.testTag(fieldTag) else Modifier),
                )
            }
            if (suffix != null) Text(suffix, style = V4Theme.typography.sm, color = colors.textTertiary, maxLines = 1)
        }
        val foot = error ?: hint
        if (foot != null) {
            Text(
                foot,
                style = V4Theme.typography.xs,
                color = if (error != null) colors.danger else colors.textSecondary,
                modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 6.dp).then(if (error != null && fieldTag != null) Modifier.testTag("$fieldTag-error") else Modifier),
            )
        }
    }
}

/** 小胶囊按钮（原型 `.ct-pill` / `.ct-pill.primary`）。 */
@Composable
internal fun V4Pill(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    primary: Boolean = false,
    enabled: Boolean = true,
) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    Box(
        modifier
            .height(30.dp)
            .background(
                (if (primary) colors.accent else colors.neutralFill).let { c ->
                    // 底色本身可能带透明度（neutralFill），按比例叠加按下 / 禁用的淡化。
                    c.copy(alpha = c.alpha * if (pressed) 0.8f else if (enabled) 1f else 0.5f)
                },
                RoundedCornerShape(15.dp),
            )
            .clickable(interaction, indication = null, enabled = enabled, role = Role.Button, onClick = onClick)
            .padding(horizontal = 14.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            text,
            style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
            color = if (primary) colors.accentText else colors.text,
            maxLines = 1,
        )
    }
}

/** 状态文字（原型 `.ct-state` / `.ok` / `.muted`）。 */
@Composable
internal fun V4StateLabel(text: String, ok: Boolean = false, muted: Boolean = false, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Text(
        text,
        style = V4Theme.typography.sm,
        color = when {
            ok -> colors.success
            muted -> colors.textTertiary
            else -> colors.textSecondary
        },
        maxLines = 1,
        modifier = modifier,
    )
}

/** 整宽按钮（原型 `.btn` / `.btn.ghost`），可带图标；ghost 为浅底主色字。 */
@Composable
internal fun V4WideButton(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    icon: Int? = null,
    ghost: Boolean = false,
    enabled: Boolean = true,
) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val bg = if (ghost) colors.accentSoft else colors.accent
    val fg = if (ghost) colors.accent else colors.accentText
    Row(
        modifier
            .fillMaxWidth()
            .height(48.dp)
            .background(bg.copy(alpha = bg.alpha * if (!enabled) 0.6f else if (pressed) 0.85f else 1f), RoundedCornerShape(14.dp))
            .clickable(interaction, indication = null, enabled = enabled, role = Role.Button, onClick = onClick),
        horizontalArrangement = Arrangement.spacedBy(6.dp, Alignment.CenterHorizontally),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (icon != null) V4Icon(icon, contentDescription = null, size = 18.dp, tint = fg)
        Text(text, style = V4Theme.typography.button, color = fg, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

/** 分组卡片里的分隔线（左缩进 [inset]）。 */
internal fun Modifier.v4TopDivider(show: Boolean, color: Color, inset: Dp): Modifier =
    if (!show) this else drawBehind {
        drawLine(color, Offset(inset.toPx(), 0.5.dp.toPx()), Offset(size.width, 0.5.dp.toPx()), 1.dp.toPx())
    }

/**
 * 带表单内容的弹窗（原型 `K.alert({ body })`，如“添加好友”的验证消息）：与 [com.redcode.im.androidapp.ui.v4.V4Alert]
 * 同款玻璃卡片，标题 + 说明 + 自定义内容 + 取消 / 确认。确认后由调用方决定是否关闭。
 */
@Composable
internal fun BoxScope.V4FormAlert(
    visible: Boolean,
    title: String,
    confirmLabel: String,
    onConfirm: () -> Unit,
    onDismiss: () -> Unit,
    text: String? = null,
    confirmEnabled: Boolean = true,
    confirmTag: String? = null,
    content: @Composable () -> Unit,
) {
    val colors = V4Theme.colors
    AnimatedVisibility(visible, Modifier.matchParentSize(), enter = fadeIn(tween(180)), exit = fadeOut(tween(240))) {
        Box(
            Modifier
                .fillMaxSize()
                .background(colors.overlay)
                .clickable(remember { MutableInteractionSource() }, indication = null, onClick = onDismiss),
        )
    }
    AnimatedVisibility(
        visible,
        Modifier.align(Alignment.Center),
        enter = scaleIn(tween(220, easing = CubicBezierEasing(0.34f, 1.4f, 0.64f, 1f)), initialScale = 0.88f) + fadeIn(tween(220)),
        exit = scaleOut(tween(200), targetScale = 0.94f) + fadeOut(tween(200)),
    ) {
        Column(
            Modifier
                .width(310.dp)
                .v4Glass(RoundedCornerShape(22.dp), opaqueWithoutSource = true)
                .clickable(remember { MutableInteractionSource() }, indication = null) {}
                .padding(start = 18.dp, end = 18.dp, top = 20.dp, bottom = 12.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            Text(title, style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold), color = colors.text, textAlign = TextAlign.Center)
            if (text != null) {
                Text(
                    text,
                    style = V4Theme.typography.sm,
                    color = colors.textSecondary,
                    textAlign = TextAlign.Center,
                    modifier = Modifier.padding(top = 6.dp, bottom = 10.dp),
                )
            }
            content()
            Row(Modifier.fillMaxWidth().padding(top = 14.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                AlertPill(appString(R.string.v4_action_cancel), colors.neutralFill, colors.text, true, onDismiss, Modifier.weight(1f))
                AlertPill(
                    confirmLabel,
                    colors.accent,
                    Color.White,
                    confirmEnabled,
                    onConfirm,
                    Modifier.weight(1f).then(if (confirmTag != null) Modifier.testTag(confirmTag) else Modifier),
                )
            }
        }
    }
}

@Composable
private fun AlertPill(label: String, background: Color, foreground: Color, enabled: Boolean, onClick: () -> Unit, modifier: Modifier) {
    Box(
        modifier
            .height(44.dp)
            .background(background.copy(alpha = background.alpha * if (enabled) 1f else 0.5f), RoundedCornerShape(22.dp))
            .clickable(remember { MutableInteractionSource() }, indication = null, enabled = enabled, role = Role.Button, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Text(label, style = V4Theme.typography.button, color = foreground, maxLines = 1)
    }
}
