package com.redcode.im.androidapp.feature.system

import androidx.activity.compose.BackHandler
import androidx.annotation.DrawableRes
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
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.v4Glass

/**
 * 登录 / 注册输入框（原型 `.field.st-afield`）：1.5 描边圆角框，小标签（聚焦主色、出错红色），
 * 可选区号前缀、密码显示切换、提示或错误文字。[tag] 打在可输入的文本框上。
 */
@Composable
internal fun V4SysField(
    label: String,
    value: String,
    onValueChange: (String) -> Unit,
    tag: String,
    modifier: Modifier = Modifier,
    placeholder: String? = null,
    hint: String? = null,
    error: String? = null,
    prefix: String? = null,
    prefixTag: String? = null,
    password: Boolean = false,
    keyboardType: KeyboardType = KeyboardType.Text,
    imeAction: ImeAction = ImeAction.Next,
    onDone: (() -> Unit)? = null,
    errorTag: String? = null,
    hintTag: String? = null,
) {
    val colors = V4Theme.colors
    val typography = V4Theme.typography
    val interaction = remember { MutableInteractionSource() }
    val focused by interaction.collectIsFocusedAsState()
    var revealed by rememberSaveable { mutableStateOf(false) }
    val borderColor = when {
        error != null -> colors.danger
        focused -> colors.accent
        else -> colors.separator
    }
    Column(
        modifier
            .fillMaxWidth()
            .border(1.5.dp, borderColor, V4Theme.shapes.md)
            .padding(start = 14.dp, end = 14.dp, top = 8.dp, bottom = 10.dp),
    ) {
        Text(
            label,
            style = typography.xs,
            color = when {
                error != null -> colors.danger
                focused -> colors.accent
                else -> colors.textSecondary
            },
        )
        Row(Modifier.fillMaxWidth().padding(top = 2.dp), verticalAlignment = Alignment.CenterVertically) {
            if (prefix != null) {
                Text(
                    prefix,
                    style = typography.lg.copy(fontWeight = FontWeight.Medium),
                    color = colors.text,
                    modifier = Modifier.then(if (prefixTag != null) Modifier.testTag(prefixTag) else Modifier),
                )
                Box(Modifier.padding(horizontal = 10.dp).size(1.dp, 20.dp).background(colors.separator))
            }
            Box(Modifier.weight(1f).heightIn(min = 24.dp), contentAlignment = Alignment.CenterStart) {
                if (value.isEmpty() && placeholder != null) {
                    Text(placeholder, style = typography.lg, color = colors.textTertiary, maxLines = 1)
                }
                BasicTextField(
                    value = value,
                    onValueChange = onValueChange,
                    singleLine = true,
                    textStyle = typography.lg.copy(color = colors.text),
                    cursorBrush = SolidColor(colors.accent),
                    interactionSource = interaction,
                    visualTransformation = if (password && !revealed) PasswordVisualTransformation() else VisualTransformation.None,
                    keyboardOptions = KeyboardOptions(keyboardType = if (password) KeyboardType.Password else keyboardType, imeAction = imeAction),
                    keyboardActions = KeyboardActions(onDone = { onDone?.invoke() }),
                    modifier = Modifier.fillMaxWidth().testTag(tag),
                )
            }
            if (password) {
                Box(
                    Modifier
                        .size(32.dp, 24.dp)
                        .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { revealed = !revealed }
                        .testTag("$tag-visibility"),
                    contentAlignment = Alignment.CenterEnd,
                ) {
                    V4Icon(
                        if (revealed) R.drawable.v4_ic_eye_off else R.drawable.v4_ic_eye,
                        contentDescription = appString(if (revealed) R.string.v4_acct_password_hide else R.string.v4_acct_password_show),
                        size = 20.dp,
                        tint = colors.textSecondary,
                    )
                }
            }
        }
        val foot = error ?: hint
        if (foot != null) {
            Text(
                foot,
                style = typography.xs,
                color = if (error != null) colors.danger else colors.textSecondary,
                modifier = Modifier
                    .padding(top = 4.dp)
                    .then(
                        when {
                            error != null && errorTag != null -> Modifier.testTag(errorTag)
                            error == null && hintTag != null -> Modifier.testTag(hintTag)
                            else -> Modifier
                        },
                    ),
            )
        }
    }
}

/** 只读行（原型 `.st-country`）：小标签 + 左值右尾。 */
@Composable
internal fun V4SysReadonlyField(label: String, value: String, trailing: String?, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Column(
        modifier
            .fillMaxWidth()
            .border(1.5.dp, colors.separator, V4Theme.shapes.md)
            .padding(start = 14.dp, end = 14.dp, top = 8.dp, bottom = 10.dp),
    ) {
        Text(label, style = V4Theme.typography.xs, color = colors.textSecondary)
        Row(Modifier.fillMaxWidth().padding(top = 2.dp), verticalAlignment = Alignment.CenterVertically) {
            Text(value, style = V4Theme.typography.lg, color = colors.text, modifier = Modifier.weight(1f))
            if (trailing != null) Text(trailing, style = V4Theme.typography.lg, color = colors.textSecondary)
        }
    }
}

/** 错误提示条（原型 `.st-auth-err`）：危险色 10% 底 + 图标 + 文字，可带一个文字链接。 */
@Composable
internal fun V4SysErrorBanner(
    text: String,
    modifier: Modifier = Modifier,
    @DrawableRes icon: Int = R.drawable.v4_ic_alert,
    linkLabel: String? = null,
    onLink: (() -> Unit)? = null,
    linkTag: String? = null,
) {
    val colors = V4Theme.colors
    Row(
        modifier
            .fillMaxWidth()
            .background(colors.danger.copy(alpha = 0.10f), V4Theme.shapes.md)
            .padding(horizontal = 12.dp, vertical = 10.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        V4Icon(icon, contentDescription = null, size = 18.dp, tint = colors.danger, modifier = Modifier.padding(top = 1.dp))
        Column(Modifier.weight(1f)) {
            Text(text, style = V4Theme.typography.sm.copy(lineHeight = 20.sp), color = colors.danger)
            if (linkLabel != null && onLink != null) {
                Text(
                    linkLabel,
                    style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
                    color = colors.link,
                    modifier = Modifier
                        .padding(top = 2.dp)
                        .clickable(role = Role.Button, onClick = onLink)
                        .then(if (linkTag != null) Modifier.testTag(linkTag) else Modifier),
                )
            }
        }
    }
}

/** 文字链接（原型 `.st-link` / `.alt`）。 */
@Composable
internal fun V4SysLink(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    color: Color = V4Theme.colors.link,
    bold: Boolean = false,
    small: Boolean = true,
) {
    Text(
        text,
        style = (if (small) V4Theme.typography.sm else V4Theme.typography.md).copy(fontWeight = if (bold) FontWeight.Medium else FontWeight.Normal),
        color = color,
        textAlign = TextAlign.Center,
        modifier = modifier
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onClick)
            .padding(vertical = 8.dp),
    )
}

/** 序号步骤（原型 `.st-step`）：主色圆形序号 + 标题 + 可选说明。 */
@Composable
internal fun V4SysStep(index: Int, title: String, detail: String? = null, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Row(modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 10.dp), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        Box(Modifier.size(26.dp).background(colors.accent, CircleShape), contentAlignment = Alignment.Center) {
            Text("$index", style = V4Theme.typography.sm.copy(fontWeight = FontWeight.Bold), color = Color.White)
        }
        Column(Modifier.weight(1f).padding(top = 3.dp), verticalArrangement = Arrangement.spacedBy(2.dp)) {
            Text(title, style = V4Theme.typography.md, color = colors.text)
            if (detail != null) Text(detail, style = V4Theme.typography.sm.copy(lineHeight = 20.sp), color = colors.textSecondary)
        }
    }
}

/** 分组卡片（原型 `.section`）。 */
@Composable
internal fun V4SysSection(modifier: Modifier = Modifier, title: String? = null, content: @Composable ColumnScope.() -> Unit) {
    val colors = V4Theme.colors
    Column(modifier.fillMaxWidth().padding(horizontal = 16.dp)) {
        if (title != null) {
            Text(
                title.uppercase(),
                style = V4Theme.typography.sectionTitle,
                color = colors.textSecondary,
                modifier = Modifier.padding(start = 16.dp, top = 8.dp, bottom = 6.dp),
            )
        }
        Column(Modifier.fillMaxWidth().background(colors.sectionBackground, RoundedCornerShape(12.dp)).padding(vertical = 4.dp), content = content)
    }
}

/** 说明条（原型 `.st-note.warn`）：图标 + 次要色文字。 */
@Composable
internal fun V4SysNote(text: String, modifier: Modifier = Modifier, warn: Boolean = true) {
    val colors = V4Theme.colors
    val tint = if (warn) Color(0xFFFF9500) else colors.textSecondary
    Row(
        modifier
            .fillMaxWidth()
            .padding(horizontal = 16.dp)
            .background(tint.copy(alpha = 0.10f), RoundedCornerShape(12.dp))
            .padding(horizontal = 12.dp, vertical = 10.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        V4Icon(R.drawable.v4_ic_alert, contentDescription = null, size = 16.dp, tint = tint, modifier = Modifier.padding(top = 2.dp))
        Text(text, style = V4Theme.typography.sm.copy(lineHeight = 20.sp), color = colors.textSecondary, modifier = Modifier.weight(1f))
    }
}

/**
 * 居中玻璃弹窗（原型 `K.alert` / `.kalert.glass`）的通用版：可放任意正文（链接、列表），
 * 按钮横排等宽；[onDismiss] 为 null 时点遮罩和返回键都不能关闭（强制提示）。
 */
@Composable
internal fun BoxScope.V4SysAlert(
    visible: Boolean,
    title: String,
    modifier: Modifier = Modifier,
    @DrawableRes icon: Int? = null,
    text: String? = null,
    onDismiss: (() -> Unit)?,
    width: Dp = 290.dp,
    body: @Composable ColumnScope.() -> Unit = {},
    actions: @Composable androidx.compose.foundation.layout.RowScope.() -> Unit,
) {
    val colors = V4Theme.colors
    BackHandler(enabled = visible && onDismiss != null) { onDismiss?.invoke() }
    AnimatedVisibility(
        visible = visible,
        modifier = Modifier.matchParentSize(),
        enter = fadeIn(tween(180)),
        exit = fadeOut(tween(240)),
    ) {
        Box(
            Modifier
                .fillMaxSize()
                .background(colors.overlay)
                .clickable(remember { MutableInteractionSource() }, indication = null) { onDismiss?.invoke() },
        )
    }
    AnimatedVisibility(
        visible = visible,
        modifier = Modifier.align(Alignment.Center),
        enter = scaleIn(tween(220, easing = CubicBezierEasing(0.34f, 1.4f, 0.64f, 1f)), initialScale = 0.88f) + fadeIn(tween(220)),
        exit = scaleOut(tween(200), targetScale = 0.94f) + fadeOut(tween(200)),
    ) {
        Column(
            modifier
                .width(width)
                .v4Glass(RoundedCornerShape(22.dp), opaqueWithoutSource = true)
                .clickable(remember { MutableInteractionSource() }, indication = null) {}
                .padding(start = 18.dp, end = 18.dp, top = 20.dp, bottom = 12.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            if (icon != null) {
                Box(Modifier.padding(bottom = 10.dp).size(56.dp).background(colors.accent, RoundedCornerShape(18.dp)), contentAlignment = Alignment.Center) {
                    V4Icon(icon, contentDescription = null, size = 30.dp, tint = Color.White)
                }
            }
            Text(
                title,
                style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold),
                color = colors.text,
                textAlign = TextAlign.Center,
                modifier = Modifier.padding(bottom = 6.dp),
            )
            if (text != null) {
                Text(
                    text,
                    style = V4Theme.typography.sm.copy(lineHeight = 20.sp),
                    color = colors.textSecondary,
                    textAlign = TextAlign.Center,
                )
            }
            body()
            Row(Modifier.fillMaxWidth().padding(top = 14.dp), horizontalArrangement = Arrangement.spacedBy(8.dp), content = actions)
        }
    }
}

/** 弹窗按钮（原型 `.kalert-actions button`）：次要为浅灰底，主要为主色底白字。 */
@Composable
internal fun V4SysAlertButton(label: String, onClick: () -> Unit, modifier: Modifier = Modifier, primary: Boolean = false, tag: String? = null) {
    val colors = V4Theme.colors
    Box(
        modifier
            .heightIn(min = 44.dp)
            .clip(RoundedCornerShape(12.dp))
            .background(if (primary) colors.accent else colors.neutralFill)
            .clickable(role = Role.Button, onClick = onClick)
            .then(if (tag != null) Modifier.testTag(tag) else Modifier)
            .padding(horizontal = 8.dp, vertical = 10.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            label,
            style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
            color = if (primary) Color.White else colors.text,
            textAlign = TextAlign.Center,
        )
    }
}

/** 列表项（原型 `.st-upd-list li`）：圆点 + 文字。 */
@Composable
internal fun V4SysBullet(text: String, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Row(modifier.fillMaxWidth().padding(vertical = 2.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        Text("•", style = V4Theme.typography.sm, color = colors.textSecondary)
        Text(text, style = V4Theme.typography.sm.copy(lineHeight = 20.sp), color = colors.text, modifier = Modifier.weight(1f))
    }
}

/** 50 高主按钮（原型 `.st-auth .btn` / `.btn.st-wide`）：主色胶囊，加载中显示白色转圈；可设为描边次要样式。 */
@Composable
internal fun V4SysPrimaryButton(
    text: String,
    onClick: () -> Unit,
    tag: String,
    modifier: Modifier = Modifier,
    loading: Boolean = false,
    enabled: Boolean = true,
    ghost: Boolean = false,
    @DrawableRes icon: Int? = null,
) {
    val colors = V4Theme.colors
    val active = enabled && !loading
    val background = if (ghost) colors.neutralFill else colors.accent
    val foreground = if (ghost) colors.text else Color.White
    Row(
        modifier
            .fillMaxWidth()
            .heightIn(min = 50.dp)
            .clip(RoundedCornerShape(25.dp))
            .background(if (enabled) background else background.copy(alpha = 0.5f))
            .clickable(enabled = active, role = Role.Button, onClick = onClick)
            .testTag(tag)
            .padding(horizontal = 16.dp, vertical = 12.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp, Alignment.CenterHorizontally),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (loading) {
            com.redcode.im.androidapp.ui.v4.V4Spinner(size = 18.dp, color = foreground, trackColor = foreground.copy(alpha = 0.3f))
        } else if (icon != null) {
            V4Icon(icon, contentDescription = null, size = 18.dp, tint = foreground)
        }
        Text(text, style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold), color = foreground, textAlign = TextAlign.Center)
    }
}

/** 竖向间距。 */
@Composable
internal fun VSpace(height: Dp) = Spacer(Modifier.size(width = 0.dp, height = height))
