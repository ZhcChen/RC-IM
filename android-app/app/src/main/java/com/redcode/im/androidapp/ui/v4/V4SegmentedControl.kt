package com.redcode.im.androidapp.ui.v4

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectHorizontalDragGestures
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.dropShadow
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.shadow.Shadow
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.layout.positionInParent
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.DpOffset
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import kotlin.math.roundToInt
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.launch

/** 分段样式：胶囊（原型 `.kseg`）与下划线（原型 `.media-tabs`）。 */
enum class V4SegmentStyle { Pill, Underline }

data class V4SegmentItem(val label: String, val badge: String? = null)

/** 分段选中下标归一化：空列表为 -1，越界夹到两端。 */
fun v4CoerceSegmentIndex(index: Int, count: Int): Int = if (count <= 0) -1 else index.coerceIn(0, count - 1)

/**
 * 内容区左右滑动后的目标下标（原型 `ChatlySeg.enableSwipe`）：向左滑超过阈值切到下一项，向右滑切到上一项，
 * 两端不循环；未超过阈值保持不变。
 */
fun v4SegmentSwipeTarget(current: Int, count: Int, dragX: Float, thresholdPx: Float): Int {
    if (count <= 0) return -1
    val base = v4CoerceSegmentIndex(current, count)
    return when {
        dragX <= -thresholdPx -> (base + 1).coerceAtMost(count - 1)
        dragX >= thresholdPx -> (base - 1).coerceAtLeast(0)
        else -> base
    }
}

/** 滑块几何：胶囊型取选中项整格；下划线型左右各缩进 [underlineInset]、贴底高 3。 */
data class V4SegmentIndicator(val left: Float, val width: Float)

fun v4SegmentIndicator(itemLeft: Float, itemWidth: Float, style: V4SegmentStyle, underlineInset: Float): V4SegmentIndicator =
    when (style) {
        V4SegmentStyle.Pill -> V4SegmentIndicator(itemLeft, itemWidth)
        V4SegmentStyle.Underline -> {
            val inset = underlineInset.coerceAtMost(itemWidth / 2f)
            V4SegmentIndicator(itemLeft + inset, itemWidth - inset * 2f)
        }
    }

/**
 * 分段控件：独立滑块从旧位置滑到新位置（340ms 轻回弹），选中文字颜色 240ms 过渡。
 * 内容区配合 [v4SegmentSwipe] 支持左右滑动切换，配合 [V4SegmentContent] 让内容按方向滑入。
 */
@Composable
fun V4SegmentedControl(
    items: List<V4SegmentItem>,
    selectedIndex: Int,
    onSelect: (Int) -> Unit,
    modifier: Modifier = Modifier,
    style: V4SegmentStyle = V4SegmentStyle.Pill,
) {
    val colors = V4Theme.colors
    val dimens = V4Theme.dimens
    val motion = V4Theme.motion
    val density = LocalDensity.current
    val selected = v4CoerceSegmentIndex(selectedIndex, items.size)
    val bounds = remember { mutableStateMapOf<Int, Pair<Float, Float>>() }
    val left = remember { Animatable(0f) }
    val width = remember { Animatable(0f) }
    val placed = remember { mutableStateMapOf<String, Boolean>() }
    val insetPx = with(density) { 6.dp.toPx() }
    // 下划线型的 Row 左右有 12dp 内边距，子项坐标相对 Row 内容区，换算到外层 Box 需加回。
    val rowInsetPx = if (style == V4SegmentStyle.Underline) with(density) { 12.dp.toPx() } else 0f
    val target = bounds[selected]?.let { (x, w) -> v4SegmentIndicator(x, w, style, insetPx) }
    LaunchedEffect(target) {
        if (target == null) return@LaunchedEffect
        if (placed["init"] != true) {
            left.snapTo(target.left)
            width.snapTo(target.width)
            placed["init"] = true
        } else {
            val spec = tween<Float>(motion.sliderMillis, easing = motion.sliderEasing)
            coroutineScope {
                launch { left.animateTo(target.left, spec) }
                launch { width.animateTo(target.width, spec) }
            }
        }
    }
    val pill = style == V4SegmentStyle.Pill
    Box(
        modifier = modifier
            .then(
                if (pill) {
                    Modifier
                        .background(colors.controlTrack, CircleShape)
                        .padding(dimens.segmentPadding)
                } else {
                    Modifier.v4BottomDivider(colors.separator)
                },
            ),
    ) {
        if (target != null && placed["init"] == true) {
            val indicatorModifier = Modifier
                .offset { IntOffset(left.value.roundToInt(), 0) }
                .width(with(density) { width.value.toDp() })
            if (pill) {
                Box(
                    indicatorModifier
                        .height(dimens.segmentItemHeight)
                        .dropShadow(CircleShape, Shadow(radius = 4.dp, color = Color.Black.copy(alpha = 0.10f), offset = DpOffset(0.dp, 1.dp)))
                        .background(colors.segmentThumb, CircleShape),
                )
            } else {
                Box(
                    indicatorModifier
                        .align(Alignment.BottomStart)
                        .height(3.dp)
                        .background(colors.accent, RoundedCornerShape(topStart = 3.dp, topEnd = 3.dp)),
                )
            }
        }
        Row(
            modifier = if (pill) Modifier.fillMaxWidth() else Modifier.padding(horizontal = 12.dp),
            horizontalArrangement = Arrangement.spacedBy(if (pill) 2.dp else 4.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            items.forEachIndexed { index, item ->
                val on = index == selected
                val textColor by animateColorAsState(if (on) colors.accent else colors.textSecondary, tween(240), label = "segText")
                Row(
                    modifier = Modifier
                        .then(if (pill) Modifier.weight(1f).height(dimens.segmentItemHeight) else Modifier)
                        .onGloballyPositioned { bounds[index] = (it.positionInParent().x + rowInsetPx) to it.size.width.toFloat() }
                        .semantics { this.selected = on }
                        .clickable(
                            interactionSource = remember { MutableInteractionSource() },
                            indication = null,
                            role = Role.Tab,
                        ) { onSelect(index) }
                        .padding(if (pill) 0.dp else 10.dp),
                    horizontalArrangement = Arrangement.Center,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(
                        item.label,
                        style = if (pill) V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold) else V4Theme.typography.md.copy(fontWeight = FontWeight.Medium),
                        color = textColor,
                        maxLines = 1,
                    )
                    if (item.badge != null) {
                        V4Badge(item.badge, small = true, modifier = Modifier.padding(start = 6.dp))
                    }
                }
            }
        }
    }
}

private fun Modifier.v4BottomDivider(color: Color): Modifier =
    drawBehind {
        val px = 1.dp.toPx()
        drawLine(color, Offset(0f, size.height - px / 2), Offset(size.width, size.height - px / 2), px)
    }

/** 内容区左右滑动切换分段（阈值 48dp，两端不循环）。 */
fun Modifier.v4SegmentSwipe(selectedIndex: Int, count: Int, onSelect: (Int) -> Unit): Modifier =
    composed {
        val current by rememberUpdatedState(selectedIndex)
        val select by rememberUpdatedState(onSelect)
        pointerInput(count) {
            val threshold = 48.dp.toPx()
            var drag = 0f
            detectHorizontalDragGestures(
                onDragStart = { drag = 0f },
                onHorizontalDrag = { change, amount ->
                    drag += amount
                    change.consume()
                },
                onDragEnd = {
                    val target = v4SegmentSwipeTarget(current, count, drag, threshold)
                    if (target >= 0 && target != current) select(target)
                },
            )
        }
    }

/** 切换后内容按方向滑入（原型 `.seg-in-r/.seg-in-l`：位移 28dp、透明度从 0.2 起，300ms）。 */
@Composable
fun V4SegmentContent(
    selectedIndex: Int,
    modifier: Modifier = Modifier,
    content: @Composable (Int) -> Unit,
) {
    val density = LocalDensity.current
    val shift = with(density) { 28.dp.roundToPx() }
    val easing = V4Theme.motion.easing
    AnimatedContent(
        targetState = selectedIndex,
        modifier = modifier,
        transitionSpec = {
            val dir = if (targetState > initialState) 1 else -1
            (slideInHorizontally(tween(300, easing = easing)) { dir * shift } + fadeIn(tween(300, easing = easing), initialAlpha = 0.2f))
                .togetherWith(fadeOut(tween(120)))
        },
        label = "segContent",
    ) { index -> content(index) }
}
