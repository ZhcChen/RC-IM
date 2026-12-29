package com.redcode.im.androidapp.feature.settings.v4

import androidx.annotation.DrawableRes
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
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
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4BackButton
import com.redcode.im.androidapp.ui.v4.V4Button
import com.redcode.im.androidapp.ui.v4.V4ButtonKind
import com.redcode.im.androidapp.ui.v4.V4ButtonSize
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4IconBlock
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle
import com.redcode.im.androidapp.ui.v4.shell.V4ShellChrome

// 账号与安全等设置子页的私有小组件（原型 `settings.css` 的 `.st-*` 与 `kit.css` 的 `.kfield` / `.kfoot`），
// 只在本模块使用；通用组件仍在 `ui/v4/`。

/** 解析 [V4AcctText]。 */
@Composable
internal fun V4AcctText.text(): String =
    when (this) {
        is V4AcctText.Res -> appString(res, *args.toTypedArray())
        is V4AcctText.Raw -> text
    }

/**
 * 子页骨架（原型 `page(back, title, body)`）：分组底色顶栏 + 可滚动内容（避让输入法与导航栏）+ 同层弹层。
 * [onBack] 为 null 时不显示返回钮（强制更新、注销完成）。
 */
@Composable
internal fun V4AcctScaffold(
    title: String,
    onBack: (() -> Unit)?,
    modifier: Modifier = Modifier,
    scrollTag: String? = null,
    backTag: String = "account-v4-back",
    overlay: @Composable BoxScope.() -> Unit = {},
    content: @Composable ColumnScope.() -> Unit,
) {
    val colors = V4Theme.colors
    V4ShellChrome {
        Box(modifier.fillMaxSize().background(colors.groupedBackground)) {
            Column(Modifier.fillMaxSize()) {
                V4TopBar(
                    title = title,
                    style = V4TopBarStyle.Grouped,
                    navigation = if (onBack != null) {
                        { V4BackButton(onBack, Modifier.testTag(backTag)) }
                    } else {
                        null
                    },
                )
                Column(
                    Modifier
                        .weight(1f)
                        .fillMaxWidth()
                        .imePadding()
                        .verticalScroll(rememberScrollState())
                        .then(if (scrollTag != null) Modifier.testTag(scrollTag) else Modifier),
                ) {
                    content()
                    Spacer(Modifier.height(24.dp))
                    Box(Modifier.navigationBarsPadding())
                }
            }
            overlay()
        }
    }
}

/** 说明头（原型 `.st-hero`，含 `.danger` 变体与粗体标题）。 */
@Composable
internal fun V4AcctHero(
    @DrawableRes icon: Int,
    text: String,
    modifier: Modifier = Modifier,
    title: String? = null,
    danger: Boolean = false,
) {
    val colors = V4Theme.colors
    val tint = if (danger) colors.danger else colors.accent
    Column(
        modifier.fillMaxWidth().padding(start = 32.dp, end = 32.dp, top = 12.dp, bottom = 18.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Box(Modifier.size(64.dp).background(if (danger) colors.dangerSoft else colors.accentSoft, CircleShape), contentAlignment = Alignment.Center) {
            V4Icon(icon, contentDescription = null, size = 30.dp, tint = tint)
        }
        if (title != null) {
            Text(
                title,
                style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold),
                color = if (danger) colors.danger else colors.text,
                textAlign = TextAlign.Center,
                modifier = Modifier.padding(top = 12.dp),
            )
        }
        Text(
            text,
            style = V4Theme.typography.sm.copy(lineHeight = V4Theme.typography.sm.fontSize * 1.5f),
            color = colors.textSecondary,
            textAlign = TextAlign.Center,
            modifier = Modifier.padding(top = if (title != null) 6.dp else 12.dp),
        )
    }
}

/** 说明条（原型 `.st-note` / `.st-note.warn`）：图标 + 文字 + 可选链接。 */
@Composable
internal fun V4AcctNote(
    text: String,
    modifier: Modifier = Modifier,
    warn: Boolean = false,
    textTag: String? = null,
    linkLabel: String? = null,
    linkTag: String? = null,
    onLink: (() -> Unit)? = null,
) {
    val colors = V4Theme.colors
    val tint = if (warn) colors.danger else colors.accent
    Row(
        modifier
            .padding(horizontal = 16.dp, vertical = 8.dp)
            .fillMaxWidth()
            .background(if (warn) colors.dangerSoft else colors.accentSoft, RoundedCornerShape(12.dp))
            .padding(horizontal = 14.dp, vertical = 12.dp),
        horizontalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        V4Icon(if (warn) R.drawable.v4_ic_alert else R.drawable.v4_ic_info, contentDescription = null, size = 18.dp, tint = tint)
        Column(Modifier.weight(1f)) {
            Text(
                text,
                style = V4Theme.typography.sm,
                color = colors.text,
                modifier = if (textTag != null) Modifier.testTag(textTag) else Modifier,
            )
            if (linkLabel != null && onLink != null) {
                Text(
                    linkLabel,
                    style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
                    color = tint,
                    modifier = Modifier
                        .padding(top = 4.dp)
                        .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onLink)
                        .then(if (linkTag != null) Modifier.testTag(linkTag) else Modifier),
                )
            }
        }
    }
}

enum class V4AcctTagKind { Ok, Bad, Accent }

/** 小标签（原型 `.st-tag ok/bad`、`.st-cur`）。 */
@Composable
internal fun V4AcctTag(text: String, kind: V4AcctTagKind, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    val fg = when (kind) {
        V4AcctTagKind.Ok -> colors.success
        V4AcctTagKind.Bad -> colors.danger
        V4AcctTagKind.Accent -> colors.accent
    }
    Box(modifier.background(fg.copy(alpha = 0.13f), CircleShape).padding(horizontal = 7.dp, vertical = 2.dp)) {
        Text(text, style = V4Theme.typography.xs.copy(fontSize = 11.sp, fontWeight = FontWeight.SemiBold), color = fg, maxLines = 1)
    }
}

/** 图标块 + 标题（可带标签）/ 多行副标题 + 自定义行尾（原型 `K.cell({ avatar: devIc(d) })`）。 */
@Composable
internal fun V4AcctItemRow(
    @DrawableRes icon: Int,
    tint: V4IconTint,
    title: String,
    modifier: Modifier = Modifier,
    subtitles: List<String> = emptyList(),
    titleTag: String? = null,
    subtitleDanger: Boolean = false,
    divider: Boolean = false,
    extra: (@Composable ColumnScope.() -> Unit)? = null,
    trailing: (@Composable () -> Unit)? = null,
) {
    val colors = V4Theme.colors
    Row(
        modifier
            .fillMaxWidth()
            .heightIn(min = 58.dp)
            .v4AcctDivider(divider, colors.separator, 56.dp)
            .padding(horizontal = 14.dp, vertical = 9.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        V4IconBlock(icon, tint)
        Column(Modifier.weight(1f)) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(
                    title,
                    style = V4Theme.typography.md,
                    color = colors.text,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f, fill = false),
                )
                if (titleTag != null) V4AcctTag(titleTag, V4AcctTagKind.Accent)
            }
            subtitles.forEach { line ->
                Text(line, style = V4Theme.typography.sm, color = if (subtitleDanger) colors.danger else colors.textSecondary)
            }
            extra?.invoke(this)
        }
        trailing?.invoke()
    }
}

internal fun Modifier.v4AcctDivider(show: Boolean, color: Color, inset: Dp): Modifier =
    if (!show) this else drawBehind {
        drawLine(color, Offset(inset.toPx(), 0.5.dp.toPx()), Offset(size.width, 0.5.dp.toPx()), 1.dp.toPx())
    }

/** 行内小胶囊按钮（原型 `.btn` 小号 / 下线、批准）。 */
@Composable
internal fun V4AcctPill(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    primary: Boolean = false,
    danger: Boolean = false,
    enabled: Boolean = true,
    busy: Boolean = false,
) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val (bg, fg) = when {
        primary -> colors.accent to colors.accentText
        danger -> colors.dangerSoft to colors.danger
        else -> colors.accentSoft to colors.accent
    }
    Row(
        modifier
            .height(30.dp)
            .clip(CircleShape)
            .background(bg.copy(alpha = bg.alpha * if (!enabled) 0.5f else if (pressed) 0.8f else 1f))
            .clickable(interaction, indication = null, enabled = enabled && !busy, role = Role.Button, onClick = onClick)
            .padding(horizontal = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        if (busy) V4Spinner(size = 14.dp)
        Text(text, style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold), color = fg, maxLines = 1)
    }
}

/**
 * 输入框（原型 `K.field`）：大写小标题、圆角 12 分组底色框、可选密码显示切换、提示 / 错误文字。
 * [tag] 打在可输入的文本框上（插桩测试 `performTextInput` 依赖）。
 */
@Composable
internal fun V4AcctField(
    value: String,
    onValueChange: (String) -> Unit,
    tag: String,
    modifier: Modifier = Modifier,
    label: String? = null,
    placeholder: String? = null,
    hint: String? = null,
    error: String? = null,
    errorTag: String? = null,
    password: Boolean = false,
    minLines: Int = 1,
    keyboardType: KeyboardType = KeyboardType.Text,
    enabled: Boolean = true,
) {
    val colors = V4Theme.colors
    var revealed by rememberSaveable { mutableStateOf(false) }
    val singleLine = minLines <= 1
    Column(modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 6.dp)) {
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
                .padding(start = 14.dp, end = if (password) 4.dp else 14.dp, top = 10.dp, bottom = 10.dp),
            verticalAlignment = if (singleLine) Alignment.CenterVertically else Alignment.Top,
        ) {
            Box(Modifier.weight(1f)) {
                if (value.isEmpty() && placeholder != null) {
                    Text(placeholder, style = V4Theme.typography.md, color = colors.textTertiary, maxLines = if (singleLine) 1 else minLines)
                }
                BasicTextField(
                    value = value,
                    onValueChange = onValueChange,
                    enabled = enabled,
                    singleLine = singleLine,
                    minLines = minLines,
                    textStyle = V4Theme.typography.md.copy(color = colors.text),
                    cursorBrush = SolidColor(colors.accent),
                    visualTransformation = if (password && !revealed) PasswordVisualTransformation() else VisualTransformation.None,
                    keyboardOptions = KeyboardOptions(keyboardType = if (password) KeyboardType.Password else keyboardType),
                    modifier = Modifier.fillMaxWidth().testTag(tag),
                )
            }
            if (password) {
                Box(
                    Modifier
                        .size(36.dp)
                        .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { revealed = !revealed }
                        .testTag("$tag-visibility"),
                    contentAlignment = Alignment.Center,
                ) {
                    V4Icon(
                        if (revealed) R.drawable.v4_ic_eye_off else R.drawable.v4_ic_eye,
                        contentDescription = appString(if (revealed) R.string.v4_acct_password_hide else R.string.v4_acct_password_show),
                        size = 18.dp,
                        tint = colors.textSecondary,
                    )
                }
            }
        }
        val foot = error ?: hint
        if (foot != null) {
            Text(
                foot,
                style = V4Theme.typography.xs,
                color = if (error != null) colors.danger else colors.textSecondary,
                modifier = Modifier
                    .padding(start = 16.dp, end = 16.dp, top = 6.dp)
                    .then(if (error != null && errorTag != null) Modifier.testTag(errorTag) else Modifier),
            )
        }
    }
}

/** 页面主按钮（原型 `.kfoot .btn`）：左右 16、高 50 全宽胶囊。 */
@Composable
internal fun V4AcctFootButton(
    text: String,
    onClick: () -> Unit,
    tag: String,
    enabled: Boolean = true,
    kind: V4ButtonKind = V4ButtonKind.Primary,
) {
    V4Button(
        text = text,
        onClick = onClick,
        modifier = Modifier.padding(horizontal = 16.dp, vertical = 12.dp).fillMaxWidth().testTag(tag),
        kind = kind,
        size = V4ButtonSize.Large,
        enabled = enabled,
    )
}

/** 完成态（原型 `K.empty({ ic: "check" })`）：图标圆 + 标题 + 说明 + 主按钮，各自带测试标签。 */
@Composable
internal fun V4AcctResult(
    title: String,
    text: String,
    actionLabel: String,
    onAction: () -> Unit,
    modifier: Modifier = Modifier,
    titleTag: String? = null,
    textTag: String? = null,
    iconTag: String? = null,
    actionTag: String? = null,
) {
    val colors = V4Theme.colors
    Column(
        modifier.fillMaxWidth().padding(horizontal = 40.dp, vertical = 60.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Box(
            Modifier
                .padding(bottom = 8.dp)
                .size(84.dp)
                .background(colors.accentSoft, CircleShape)
                .then(if (iconTag != null) Modifier.testTag(iconTag) else Modifier),
            contentAlignment = Alignment.Center,
        ) {
            V4Icon(R.drawable.v4_ic_check, contentDescription = null, size = 40.dp, tint = colors.accent)
        }
        Text(
            title,
            style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold),
            color = colors.text,
            textAlign = TextAlign.Center,
            modifier = if (titleTag != null) Modifier.testTag(titleTag) else Modifier,
        )
        Text(
            text,
            style = V4Theme.typography.md.copy(lineHeight = V4Theme.typography.md.fontSize * 1.5f),
            color = colors.textSecondary,
            textAlign = TextAlign.Center,
            modifier = Modifier.padding(bottom = 8.dp).then(if (textTag != null) Modifier.testTag(textTag) else Modifier),
        )
        V4Button(
            actionLabel,
            onClick = onAction,
            modifier = if (actionTag != null) Modifier.testTag(actionTag) else Modifier,
        )
    }
}

/** 列表页状态切换：加载 / 错误 / 空态，内容态交给调用方。 */
@Composable
internal fun V4AcctPhaseContent(
    phase: V4AcctListPhase,
    loadingText: String,
    errorTitle: String,
    errorMessage: String?,
    emptyTitle: String,
    onRetry: () -> Unit,
    @DrawableRes emptyIcon: Int,
    loadingTag: String,
    errorTag: String,
    retryTag: String,
    emptyTag: String,
    emptyText: String? = null,
    content: @Composable () -> Unit,
) {
    // 011 T031：统一走全局空 / 错 / 加载态组件。
    com.redcode.im.androidapp.ui.v4.V4ContentStateView(
        phase = phase.toContentPhase(errorMessage ?: errorTitle),
        emptyTitle = emptyTitle,
        emptyIcon = emptyIcon,
        emptyText = emptyText,
        errorTitle = errorTitle,
        onRetry = onRetry,
        loadingText = loadingText,
        loadingTag = loadingTag,
        errorTag = errorTag,
        retryTag = retryTag,
        emptyTag = emptyTag,
        content = content,
    )
}

/** 下载进度条（原型 `.st-progress`）：主色细条，总大小未知时显示加载圈。 */
@Composable
internal fun V4AcctProgress(percent: Int?, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    if (percent == null) {
        Box(modifier.fillMaxWidth(), contentAlignment = Alignment.Center) { V4Spinner(size = 18.dp) }
        return
    }
    Box(
        modifier
            .fillMaxWidth()
            .height(6.dp)
            .clip(CircleShape)
            .background(colors.separator),
    ) {
        Box(Modifier.fillMaxWidth(percent.coerceIn(0, 100) / 100f).height(6.dp).background(colors.accent, CircleShape))
    }
}

/** 分组卡片内的居中操作行（原型 `K.cell({ accent: true, center: true })`）。 */
@Composable
internal fun V4AcctCenterAction(text: String, onClick: () -> Unit, modifier: Modifier = Modifier, divider: Boolean = true) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    Box(
        modifier
            .fillMaxWidth()
            .heightIn(min = 46.dp)
            .background(if (pressed) colors.bgHover else Color.Transparent)
            .v4AcctDivider(divider, colors.separator, 14.dp)
            .clickable(interaction, indication = null, role = Role.Button, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Text(text, style = V4Theme.typography.md.copy(fontWeight = FontWeight.Medium), color = colors.accent)
    }
}

/** 账号类列表页状态 → 全局 [com.redcode.im.androidapp.ui.v4.V4ContentPhase]。 */
internal fun V4AcctListPhase.toContentPhase(errorMessage: String): com.redcode.im.androidapp.ui.v4.V4ContentPhase =
    when (this) {
        V4AcctListPhase.Loading -> com.redcode.im.androidapp.ui.v4.V4ContentPhase.Loading
        V4AcctListPhase.Error -> com.redcode.im.androidapp.ui.v4.V4ContentPhase.Error(errorMessage)
        V4AcctListPhase.Empty -> com.redcode.im.androidapp.ui.v4.V4ContentPhase.Empty
        V4AcctListPhase.Content -> com.redcode.im.androidapp.ui.v4.V4ContentPhase.Content
    }
