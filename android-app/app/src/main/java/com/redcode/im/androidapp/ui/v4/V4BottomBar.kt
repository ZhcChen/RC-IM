package com.redcode.im.androidapp.ui.v4

import androidx.annotation.DrawableRes
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.navigationBars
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
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.layout.Layout
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.layout.positionInParent
import com.redcode.im.androidapp.ui.v4.shell.v4ActiveWeight
import com.redcode.im.androidapp.ui.v4.shell.v4MixColor
import com.redcode.im.androidapp.ui.v4.shell.v4PillBounds
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp

/** 底栏项：图标或头像（“我的”用当前用户头像）、标签、可选未读角标。 */
data class V4BottomBarItem(
    val key: String,
    val label: String,
    @param:DrawableRes val icon: Int? = null,
    val badge: String? = null,
    val avatarName: String? = null,
    val avatarColorIndex: Int? = null,
    /** 界面测试 / 自动化用的标签（可选）。 */
    val testTag: String? = null,
)

/**
 * 底栏（原型 `.dock .tabbar.glass`）：距下边 21dp、左右 40dp 的悬浮玻璃胶囊，高 56、圆角 28、内边距 4；
 * 4 项等分，每项高 48、圆角 24。选中项底色为主色浅色（accent-soft），只做底色淡入 + 轻微放大（0.86→1），
 * 不做滑块；文字与图标颜色 220ms 过渡到主色。
 *
 * [avatar] 用来替换头像项的默认首字母头像（例如接入真实头像图片）；内容须自行裁成 24dp 圆形。
 */
@Composable
fun V4BottomBar(
    items: List<V4BottomBarItem>,
    selectedKey: String,
    onSelect: (String) -> Unit,
    modifier: Modifier = Modifier,
    glassState: V4GlassState? = null,
    testTag: String? = null,
    /** 当前页是分组底色（设置 / 我的）时，遮罩渐变到分组底色，避免底部出现色带。 */
    groupedBackdrop: Boolean = false,
    /** 小数页位置（1.5 = 第 1 项与第 2 项正中间）；外壳跟手时传入，缺省按选中项做平滑动画。 */
    position: (() -> Float)? = null,
    avatar: (@Composable (V4BottomBarItem) -> Unit)? = null,
) {
    val dimens = V4Theme.dimens
    val bg = if (groupedBackdrop) V4Theme.colors.groupedBackground else V4Theme.colors.bg
    val density = LocalDensity.current
    val navBottomPx = WindowInsets.navigationBars.getBottom(density)
    val fadePx = with(density) { 28.dp.toPx() }
    val selectedIndex = items.indexOfFirst { it.key == selectedKey }.coerceAtLeast(0)
    val animated by animateFloatAsState(selectedIndex.toFloat(), tween(V4Theme.motion.tabFadeMillis, easing = V4Theme.motion.easing), label = "tabPos")
    val pos: () -> Float = position ?: { animated }
    // 各项在 Row 里的左边界与宽度（像素），用来插值激活胶囊；量到之前按等分。
    val lefts = remember(items.size) { FloatArray(items.size) }
    val widths = remember(items.size) { FloatArray(items.size) }
    val pillColor = V4Theme.colors.accentSoft
    Box(
        modifier = modifier
            .fillMaxWidth()
            // 底栏背后的渐变遮罩（对照顶部分组栏，方向相反）：自下而上由底色渐隐到透明，列表滚到底栏后面时被盖住。
            .drawBehind {
                val top = -fadePx
                val height = size.height + fadePx + navBottomPx
                drawRect(
                    brush = Brush.verticalGradient(
                        colorStops = arrayOf(
                            0f to bg.copy(alpha = 0f),
                            0.4f to bg.copy(alpha = 0.3f),
                            0.8f to bg.copy(alpha = 0.8f),
                            1f to bg,
                        ),
                        startY = top,
                        endY = top + height,
                    ),
                    topLeft = androidx.compose.ui.geometry.Offset(0f, top),
                    size = androidx.compose.ui.geometry.Size(size.width, height),
                )
            }
            .padding(start = dimens.bottomBarSideInset, end = dimens.bottomBarSideInset, bottom = dimens.bottomBarInset),
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .height(dimens.bottomBarHeight)
                .v4Glass(RoundedCornerShape(dimens.bottomBarHeight / 2), state = glassState)
                .then(if (testTag != null) Modifier.testTag(testTag) else Modifier)
                .padding(4.dp)
                // 一枚激活胶囊按位置跟手：左边界与宽度在相邻两项之间插值，只在绘制阶段读位置。
                .drawBehind {
                    val n = items.size
                    if (n == 0) return@drawBehind
                    val measured = widths.all { it > 0f }
                    val bounds =
                        v4PillBounds(
                            pos(),
                            if (measured) lefts.toList() else List(n) { size.width * it / n },
                            if (measured) widths.toList() else List(n) { size.width / n },
                        ) ?: return@drawBehind
                    val h = dimens.bottomBarItemHeight.toPx()
                    drawRoundRect(
                        pillColor,
                        topLeft = androidx.compose.ui.geometry.Offset(bounds.first, (size.height - h) / 2f),
                        size = androidx.compose.ui.geometry.Size(bounds.second, h),
                        cornerRadius = androidx.compose.ui.geometry.CornerRadius(h / 2f),
                    )
                },
            verticalAlignment = Alignment.CenterVertically,
        ) {
            items.forEachIndexed { index, item ->
                V4BottomBarTab(
                    item,
                    weight = { v4ActiveWeight(pos(), index) },
                    modifier = Modifier.weight(1f).onGloballyPositioned {
                        lefts[index] = it.positionInParent().x
                        widths[index] = it.size.width.toFloat()
                    },
                    avatar = avatar,
                ) { onSelect(item.key) }
            }
        }
    }
}

@Composable
private fun V4BottomBarTab(
    item: V4BottomBarItem,
    weight: () -> Float,
    modifier: Modifier,
    avatar: (@Composable (V4BottomBarItem) -> Unit)?,
    onClick: () -> Unit,
) {
    val colors = V4Theme.colors
    val dimens = V4Theme.dimens
    val motion = V4Theme.motion
    // 图标 / 文字颜色按激活程度渐变；读位置发生在这里（每帧只重组这四个小项）。
    val w = weight()
    val active = w >= 0.5f
    val content = v4MixColor(colors.accent, colors.text, w)
    Box(
        modifier = modifier
            .height(dimens.bottomBarItemHeight)
            .then(if (item.testTag != null) Modifier.testTag(item.testTag) else Modifier)
            .semantics { selected = active }
            .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null, role = Role.Tab, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(1.dp)) {
            if (item.avatarName != null) {
                Box(
                    Modifier
                        .size(24.dp)
                        .border(2.dp, colors.accent.copy(alpha = colors.accent.alpha * w), CircleShape),
                    contentAlignment = Alignment.Center,
                ) {
                    if (avatar != null) {
                        avatar(item)
                    } else {
                        V4Avatar(
                            item.avatarName,
                            size = 24.dp,
                            colorIndex = item.avatarColorIndex ?: v4AvatarColorIndex(item.avatarName),
                        )
                    }
                }
            } else if (item.icon != null) {
                V4Icon(item.icon, contentDescription = null, size = dimens.iconMd, tint = content)
            }
            Text(item.label, style = V4Theme.typography.tabLabel, color = content, maxLines = 1)
        }
        if (item.badge != null) {
            // 原型：top 1px，left = 50% + 5px。
            BadgeAnchor { V4Badge(item.badge, small = true, outline = colors.bg) }
        }
    }
}

/** 把角标左上角放在 (中线 + 5dp, 1dp)。 */
@Composable
private fun BadgeAnchor(content: @Composable () -> Unit) {
    Layout(content = content) { measurables, constraints ->
        val placeable = measurables.first().measure(constraints.copy(minWidth = 0, minHeight = 0))
        val w = constraints.maxWidth
        val h = constraints.maxHeight
        layout(w, h) {
            // 外描边占 2dp，减去以保证角标本体位置与原型一致。
            val ring = 2.dp.roundToPx()
            placeable.place(w / 2 + 5.dp.roundToPx() - ring, 1.dp.roundToPx() - ring)
        }
    }
}
