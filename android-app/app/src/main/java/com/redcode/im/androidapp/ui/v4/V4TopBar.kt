package com.redcode.im.androidapp.ui.v4

import androidx.annotation.DrawableRes
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.RectangleShape
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.layout.Layout
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import kotlin.math.max

/** 顶栏底色：普通页面白底；设置 / 资料类页面用分组底色（原型 `.topbar.grouped`）。 */
enum class V4TopBarStyle { Plain, Grouped }

/**
 * 顶栏圆钮（原型 `.gbtn.glass`）：可见 36dp 浅灰圆，触控槽 44dp。带文字或数字时为胶囊。
 * 实底顶栏上不做玻璃（无模糊、无投影）。
 */
@Composable
fun V4RoundButton(
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    @DrawableRes icon: Int? = null,
    text: String? = null,
    contentDescription: String? = null,
    count: String? = null,
) {
    val colors = V4Theme.colors
    val dimens = V4Theme.dimens
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val scale by animateFloatAsState(if (pressed) 0.94f else 1f, tween(160, easing = V4Theme.motion.easing), label = "gbtn")
    Box(
        modifier = modifier
            .heightIn(min = dimens.roundButtonTouch)
            .widthIn(min = dimens.roundButtonTouch)
            .clickable(interactionSource = interaction, indication = null, role = Role.Button, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Row(
            modifier = Modifier
                .graphicsLayer { scaleX = scale; scaleY = scale }
                .height(dimens.roundButton)
                .widthIn(min = dimens.roundButton)
                .clip(RoundedCornerShape(dimens.roundButton / 2))
                .background(colors.roundButtonFill)
                .padding(v4RoundButtonPadding(hasIcon = icon != null, hasText = text != null, hasCount = count != null)),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(2.dp, Alignment.CenterHorizontally),
        ) {
            if (icon != null) {
                V4Icon(icon, contentDescription = contentDescription, size = dimens.roundButtonIcon, tint = colors.text)
            }
            if (count != null) {
                Text(count, style = V4Theme.typography.button, color = colors.text)
            }
            if (text != null) {
                Text(text, style = V4Theme.typography.md.copy(fontWeight = androidx.compose.ui.text.font.FontWeight.Medium), color = colors.text, maxLines = 1)
            }
        }
    }
}

/** 圆钮内边距（原型 `.gbtn`：纯图标无内边距；`.text` 左右 14；返回 + 数字 `.has-count` 左 6 右 12）。 */
internal fun v4RoundButtonPadding(hasIcon: Boolean, hasText: Boolean, hasCount: Boolean): androidx.compose.foundation.layout.PaddingValues =
    when {
        !hasText && !hasCount -> androidx.compose.foundation.layout.PaddingValues(0.dp)
        hasIcon && !hasText -> androidx.compose.foundation.layout.PaddingValues(start = 6.dp, end = 12.dp)
        hasIcon -> androidx.compose.foundation.layout.PaddingValues(start = 10.dp, end = 14.dp)
        else -> androidx.compose.foundation.layout.PaddingValues(horizontal = 14.dp)
    }

/** 返回圆钮；[count] 为可选的未读数（原型 `gBack(to, count)`）。 */
@Composable
fun V4BackButton(onClick: () -> Unit, modifier: Modifier = Modifier, count: String? = null) {
    V4RoundButton(
        onClick = onClick,
        modifier = modifier,
        icon = R.drawable.v4_ic_back,
        contentDescription = stringResource(R.string.v4_action_back),
        count = count,
    )
}

/**
 * 顶栏（原型 `.topbar`）：高 56dp，三栏网格（左右等宽、标题居中最多 230dp），左右放 36dp 圆钮。
 * [scrolled] 为 true（内容已滚到顶栏下）时切换为玻璃材质并显示分隔线；传入 [glassState] 时背后内容实时模糊。
 * 圆钮触控槽 44dp、两侧不可见边距 4dp，所以水平内边距取 12 − 4 = 8dp，可见位置与原型一致。
 */
@Composable
fun V4TopBar(
    title: String?,
    modifier: Modifier = Modifier,
    subtitle: String? = null,
    subtitleAccent: Boolean = false,
    style: V4TopBarStyle = V4TopBarStyle.Plain,
    scrolled: Boolean = false,
    bordered: Boolean = false,
    glassState: V4GlassState? = null,
    navigation: (@Composable RowScope.() -> Unit)? = null,
    actions: (@Composable RowScope.() -> Unit)? = null,
    center: (@Composable () -> Unit)? = null,
) {
    val colors = V4Theme.colors
    val dimens = V4Theme.dimens
    val solid = if (style == V4TopBarStyle.Grouped) colors.groupedBackground else colors.bg
    val glassAlpha by animateFloatAsState(if (scrolled) 1f else 0f, tween(V4Theme.motion.durationMillis), label = "topbarGlass")
    val background by animateColorAsState(if (scrolled) solid.copy(alpha = 0f) else solid, tween(V4Theme.motion.durationMillis), label = "topbarBg")
    val showDivider = bordered || scrolled
    val separator = colors.separator
    val sidePadding = dimens.topBarPadding - (dimens.roundButtonTouch - dimens.roundButton) / 2
    Box(
        modifier = modifier
            .fillMaxWidth()
            .height(dimens.topBarHeight),
    ) {
        if (glassAlpha > 0f) {
            Box(
                Modifier
                    .matchParentSize()
                    .graphicsLayer { alpha = glassAlpha }
                    .v4Glass(RectangleShape, state = glassState, elevated = false, bordered = false),
            )
        }
        Box(
            Modifier
                .matchParentSize()
                .background(background)
                .drawBehind {
                    if (showDivider) {
                        drawLine(separator, Offset(0f, size.height - 0.5.dp.toPx()), Offset(size.width, size.height - 0.5.dp.toPx()), 1.dp.toPx())
                    }
                },
        )
        V4TopBarLayout(
            modifier = Modifier
                .fillMaxWidth()
                .height(dimens.topBarHeight)
                .padding(horizontal = sidePadding),
            start = { Row(verticalAlignment = Alignment.CenterVertically, content = { navigation?.invoke(this) }) },
            middle = {
                if (center != null) {
                    center()
                } else {
                    Column(horizontalAlignment = Alignment.CenterHorizontally) {
                        if (title != null) {
                            Text(title, style = V4Theme.typography.title, color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center)
                        }
                        if (subtitle != null) {
                            Text(
                                subtitle,
                                style = V4Theme.typography.subtitle,
                                color = if (subtitleAccent) colors.accent else colors.textSecondary,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                            )
                        }
                    }
                }
            },
            end = { Row(verticalAlignment = Alignment.CenterVertically, content = { actions?.invoke(this) }) },
        )
    }
}

/** 三栏布局：左右两栏取较宽者等宽（CSS `grid-template-columns: 1fr auto 1fr`），标题严格居中，最宽 230dp。 */
@Composable
private fun V4TopBarLayout(
    modifier: Modifier,
    start: @Composable () -> Unit,
    middle: @Composable () -> Unit,
    end: @Composable () -> Unit,
) {
    val gap = 8.dp
    val maxCenter = 230.dp
    Layout(contents = listOf(start, middle, end), modifier = modifier) { (s, m, e), constraints ->
        val loose = constraints.copy(minWidth = 0, minHeight = 0)
        val sp = s.map { it.measure(loose) }
        val ep = e.map { it.measure(loose) }
        val sideW = max(sp.maxOfOrNull { it.width } ?: 0, ep.maxOfOrNull { it.width } ?: 0)
        val centerMax = (constraints.maxWidth - sideW * 2 - gap.roundToPx() * 2).coerceAtLeast(0).coerceAtMost(maxCenter.roundToPx())
        val mp = m.map { it.measure(loose.copy(maxWidth = centerMax)) }
        val h = constraints.maxHeight
        layout(constraints.maxWidth, h) {
            sp.forEach { it.place(0, (h - it.height) / 2) }
            ep.forEach { it.place(constraints.maxWidth - it.width, (h - it.height) / 2) }
            mp.forEach { it.place((constraints.maxWidth - it.width) / 2, (h - it.height) / 2) }
        }
    }
}
