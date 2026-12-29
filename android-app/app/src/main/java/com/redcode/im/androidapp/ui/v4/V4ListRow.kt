package com.redcode.im.androidapp.ui.v4

import androidx.annotation.DrawableRes
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.dropShadow
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.shadow.Shadow
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.DpOffset
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R

/** 行尾：值文字 / 开关 / 复选 / 箭头（值与箭头可同时出现）。 */
sealed interface V4RowTrailing {
    data class Value(val text: String, val chevron: Boolean = false) : V4RowTrailing
    data object Chevron : V4RowTrailing
    data class Switch(val checked: Boolean, val onCheckedChange: (Boolean) -> Unit) : V4RowTrailing
    data class Check(val checked: Boolean) : V4RowTrailing

    /** 角标 + 箭头（如联系人页“好友申请”待处理数）。 */
    data class Badge(val text: String) : V4RowTrailing
}

/** 行文字色调（原型 `.cell.accent` / `.cell.danger`）。 */
enum class V4RowTone { Normal, Accent, Danger }

/**
 * 开关（原型 `.toggle`）：51×31，关时灰（`--badge-muted`）、开时跟随主色；白色圆钮 27dp 带投影，180ms 滑动。
 */
@Composable
fun V4Switch(
    checked: Boolean,
    onCheckedChange: ((Boolean) -> Unit)?,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
) {
    val colors = V4Theme.colors
    val dimens = V4Theme.dimens
    val motion = V4Theme.motion
    val track by animateColorAsState(if (checked) colors.accent else colors.badgeMuted, tween(motion.durationMillis, easing = motion.easing), label = "switchTrack")
    val thumbX by animateDpAsState(if (checked) dimens.switchWidth - dimens.switchThumb - 2.dp else 2.dp, tween(motion.durationMillis, easing = motion.easing), label = "switchThumb")
    Box(
        modifier = modifier
            .size(dimens.switchWidth, dimens.switchHeight)
            .alpha(if (enabled) 1f else 0.45f)
            .clip(RoundedCornerShape(dimens.switchHeight / 2))
            .background(track)
            .then(
                if (onCheckedChange != null && enabled) {
                    Modifier.clickable(
                        interactionSource = remember { MutableInteractionSource() },
                        indication = null,
                        role = Role.Switch,
                    ) { onCheckedChange(!checked) }
                } else {
                    Modifier
                },
            ),
    ) {
        Box(
            Modifier
                .offset { IntOffset(thumbX.roundToPx(), 2.dp.roundToPx()) }
                .size(dimens.switchThumb)
                .dropShadow(CircleShape, Shadow(radius = 4.dp, color = Color.Black.copy(alpha = 0.2f), offset = DpOffset(0.dp, 2.dp)))
                .background(Color.White, CircleShape),
        )
    }
}

/** 复选圈（原型 `.kcheck`）：24dp，未选灰描边，选中主色实底 + 白勾。 */
@Composable
fun V4Check(checked: Boolean, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    val bg by animateColorAsState(if (checked) colors.accent else Color.Transparent, tween(160), label = "checkBg")
    val border by animateColorAsState(if (checked) colors.accent else colors.badgeMuted, tween(160), label = "checkBorder")
    Box(
        modifier
            .size(24.dp)
            .border(1.6.dp, border, CircleShape)
            .background(bg, CircleShape),
        contentAlignment = Alignment.Center,
    ) {
        if (checked) V4Icon(R.drawable.v4_ic_check, contentDescription = null, size = 14.dp, tint = Color.White)
    }
}

/** 彩色图标块（原型 `.ic.<color>`）：30dp、圆角 8，白色 20dp 图标。 */
@Composable
fun V4IconBlock(@DrawableRes icon: Int, tint: V4IconTint, modifier: Modifier = Modifier) {
    val dimens = V4Theme.dimens
    Box(
        modifier
            .size(dimens.iconBlock)
            .background(tint.color, RoundedCornerShape(dimens.iconBlockRadius)),
        contentAlignment = Alignment.Center,
    ) {
        V4Icon(icon, contentDescription = null, size = dimens.iconSm, tint = Color.White)
    }
}

/**
 * 通用列表行（原型 `.cell`）：最小高 46，左右内边距 14，元素间距 12；按下时 `--bg-hover`。
 * [divider] 为 true 时在顶部画分隔线：有前导元素从 [dividerInset]（默认 56dp）开始，否则从 14dp 开始。
 */
@Composable
fun V4ListRow(
    label: String,
    modifier: Modifier = Modifier,
    subtitle: String? = null,
    leading: (@Composable () -> Unit)? = null,
    trailing: V4RowTrailing? = null,
    tone: V4RowTone = V4RowTone.Normal,
    divider: Boolean = false,
    dividerInset: Dp? = null,
    enabled: Boolean = true,
    onClick: (() -> Unit)? = null,
) {
    val colors = V4Theme.colors
    val dimens = V4Theme.dimens
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val separator = colors.separator
    val inset = dividerInset ?: if (leading != null) dimens.separatorInsetWithIcon else dimens.cellPadding
    val labelColor = when (tone) {
        V4RowTone.Normal -> colors.text
        V4RowTone.Accent -> colors.accent
        V4RowTone.Danger -> colors.danger
    }
    val clickModifier = when {
        trailing is V4RowTrailing.Switch && onClick == null && enabled ->
            Modifier.clickable(interaction, indication = null, role = Role.Switch) { trailing.onCheckedChange(!trailing.checked) }
        onClick != null && enabled -> Modifier.clickable(interaction, indication = null, role = Role.Button, onClick = onClick)
        else -> Modifier
    }
    Row(
        modifier = modifier
            .fillMaxWidth()
            .heightIn(min = dimens.cellMinHeight)
            .background(if (pressed) colors.bgHover else Color.Transparent)
            .drawBehind {
                if (divider) {
                    val x = inset.toPx()
                    drawLine(separator, Offset(x, 0.5.dp.toPx()), Offset(size.width, 0.5.dp.toPx()), 1.dp.toPx())
                }
            }
            .then(clickModifier)
            .alpha(if (enabled) 1f else 0.45f)
            .padding(horizontal = dimens.cellPadding),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(dimens.cellGap),
    ) {
        leading?.invoke()
        Column(
            Modifier
                .weight(1f)
                .padding(vertical = 10.dp),
        ) {
            Text(label, style = V4Theme.typography.md, color = labelColor, maxLines = 2, overflow = TextOverflow.Ellipsis)
            if (subtitle != null) {
                Text(subtitle, style = V4Theme.typography.sm, color = colors.textSecondary)
            }
        }
        when (trailing) {
            is V4RowTrailing.Value -> Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(trailing.text, style = V4Theme.typography.md, color = colors.textSecondary, maxLines = 1)
                if (trailing.chevron) V4Icon(R.drawable.v4_ic_next, contentDescription = null, size = dimens.iconXs, tint = colors.textTertiary)
            }
            V4RowTrailing.Chevron -> V4Icon(R.drawable.v4_ic_next, contentDescription = null, size = dimens.iconXs, tint = colors.textTertiary)
            is V4RowTrailing.Switch -> V4Switch(trailing.checked, onCheckedChange = trailing.onCheckedChange, enabled = enabled)
            is V4RowTrailing.Check -> V4Check(trailing.checked)
            is V4RowTrailing.Badge -> Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                V4Badge(trailing.text)
                V4Icon(R.drawable.v4_ic_next, contentDescription = null, size = dimens.iconXs, tint = colors.textTertiary)
            }
            null -> Unit
        }
    }
}

/** 设置行（移动端彩色图标分组）：彩色图标块 + 标题 / 副标题 + 值 / 开关 / 箭头。 */
@Composable
fun V4SettingsRow(
    @DrawableRes icon: Int,
    tint: V4IconTint,
    label: String,
    modifier: Modifier = Modifier,
    subtitle: String? = null,
    trailing: V4RowTrailing? = V4RowTrailing.Chevron,
    tone: V4RowTone = V4RowTone.Normal,
    divider: Boolean = false,
    enabled: Boolean = true,
    onClick: (() -> Unit)? = null,
) {
    V4ListRow(
        label = label,
        modifier = modifier,
        subtitle = subtitle,
        leading = { V4IconBlock(icon, tint) },
        trailing = trailing,
        tone = tone,
        divider = divider,
        enabled = enabled,
        onClick = onClick,
    )
}

/** 分组卡片（原型 `K.section`）：可选标题（大写、小号灰字）+ 圆角 12 卡片 + 可选脚注。 */
@Composable
fun V4Section(
    modifier: Modifier = Modifier,
    title: String? = null,
    footer: String? = null,
    content: @Composable ColumnScope.() -> Unit,
) {
    val colors = V4Theme.colors
    val dimens = V4Theme.dimens
    Column(modifier.fillMaxWidth()) {
        if (title != null) {
            Text(
                title.uppercase(),
                style = V4Theme.typography.sectionTitle,
                color = colors.textSecondary,
                modifier = Modifier.padding(start = 32.dp, end = 32.dp, top = 14.dp, bottom = 6.dp),
            )
        }
        Column(
            Modifier
                .padding(horizontal = dimens.sectionMargin)
                .fillMaxWidth()
                .clip(RoundedCornerShape(12.dp))
                .background(colors.sectionBackground),
            content = content,
        )
        if (footer != null) {
            Text(
                footer,
                style = V4Theme.typography.xs,
                color = colors.textSecondary,
                modifier = Modifier.padding(start = 32.dp, end = 32.dp, top = 6.dp, bottom = 14.dp),
            )
        } else {
            Box(Modifier.padding(bottom = dimens.sectionSpacing))
        }
    }
}
