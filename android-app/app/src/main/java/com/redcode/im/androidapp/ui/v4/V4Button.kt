package com.redcode.im.androidapp.ui.v4

import androidx.annotation.DrawableRes
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp

/**
 * 按钮类型：
 * - Primary：主色实底白字（原型 `.btn`）
 * - Secondary：主色浅底主色字（原型 `.btn.ghost`）
 * - Danger：危险色实底白字（原型 `.kalert-actions .danger`）
 * - Text：无底色主色字（文字按钮）
 */
enum class V4ButtonKind { Primary, Secondary, Danger, Text }

/** 按钮尺寸：Regular 高 44 / 圆角 12（`.btn`）；Large 高 50 / 全圆角（页面底部主按钮 `.kfoot .btn`）。 */
enum class V4ButtonSize { Regular, Large }

/** 计算按钮底色与文字色（纯函数，便于单测）。 */
fun v4ButtonColors(kind: V4ButtonKind, colors: V4Colors): Pair<Color, Color> =
    when (kind) {
        V4ButtonKind.Primary -> colors.accent to colors.accentText
        V4ButtonKind.Secondary -> colors.accentSoft to colors.accent
        V4ButtonKind.Danger -> colors.danger to Color.White
        V4ButtonKind.Text -> Color.Transparent to colors.accent
    }

@Composable
fun V4Button(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    kind: V4ButtonKind = V4ButtonKind.Primary,
    size: V4ButtonSize = V4ButtonSize.Regular,
    @DrawableRes icon: Int? = null,
    enabled: Boolean = true,
) {
    val colors = V4Theme.colors
    val dimens = V4Theme.dimens
    val (bg, fg) = v4ButtonColors(kind, colors)
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val pressAlpha by animateFloatAsState(if (pressed) 0.75f else 1f, tween(120), label = "btnPress")
    val shape = if (size == V4ButtonSize.Large) RoundedCornerShape(dimens.buttonLargeHeight / 2) else RoundedCornerShape(12.dp)
    Row(
        modifier = modifier
            .height(if (size == V4ButtonSize.Large) dimens.buttonLargeHeight else dimens.buttonHeight)
            .alpha(if (enabled) 1f else 0.4f)
            .graphicsLayer { alpha = pressAlpha }
            .clip(shape)
            .background(bg)
            .clickable(interaction, indication = null, enabled = enabled, role = Role.Button, onClick = onClick)
            .padding(horizontal = if (kind == V4ButtonKind.Text) 12.dp else 20.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(8.dp, Alignment.CenterHorizontally),
    ) {
        if (icon != null) V4Icon(icon, contentDescription = null, size = dimens.iconSm, tint = fg)
        Text(
            text,
            style = if (size == V4ButtonSize.Large) V4Theme.typography.lg.copy(fontWeight = V4Theme.typography.button.fontWeight) else V4Theme.typography.button,
            color = fg,
            maxLines = 1,
        )
    }
}
