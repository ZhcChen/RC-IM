package com.redcode.im.androidapp.ui.components

import android.provider.Settings
import androidx.activity.compose.LocalOnBackPressedDispatcherOwner
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.awaitHorizontalTouchSlopOrCancellation
import androidx.compose.foundation.gestures.horizontalDrag
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.util.VelocityTracker
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

// Keep the semantics lambda outside conditional composition so retained pages keep their slots.
private val CoveredPageSemantics = Modifier.clearAndSetSemantics {}

/** 减速曲线（Telegram 式 push：快出慢停）。 */
private val SubpageEasing = CubicBezierEasing(0.2f, 0.9f, 0.3f, 1f)

/**
 * 子页面栈容器：只销毁滑出的顶层页面，父页面保持在组合中。
 *
 * 转场（011 FR-012 补充，参考 Telegram，参数见 [SubpageTransition]）：新页从右侧滑入、左缘细阴影，
 * 下层页同步左移 1/3 屏宽并加 20% 遮罩，退出反向，约 300ms 减速；系统关闭动画时改为淡入淡出。
 * 顶层页（下面还有页面时）支持全屏右滑返回：跟手移动，松手超过 1/3 屏宽或速度足够则完成，否则回弹；
 * 完成时派发一次系统返回（与返回键、系统返回手势走同一套 BackHandler），未被处理则回弹。
 * 向左拖动、纵向滚动以及子节点先消费的横向滚动（分段、表情面板、轮播）都不触发。
 */
@Composable
fun RedCodeSubpageStack(
    stack: List<SubpageRoute>,
    modifier: Modifier = Modifier,
    baseContent: (@Composable () -> Unit)? = null,
    contentModifier: (SubpageRoute) -> Modifier = { Modifier },
    onTopRouteSettled: (SubpageRoute?) -> Unit = {},
    content: @Composable (SubpageRoute) -> Unit,
) {
    val backgroundColor = MaterialTheme.colorScheme.background
    val context = LocalContext.current
    val reduceMotion =
        remember(context) {
            runCatching { Settings.Global.getFloat(context.contentResolver, Settings.Global.ANIMATOR_DURATION_SCALE, 1f) == 0f }.getOrDefault(false)
        }
    var renderedStack by remember { mutableStateOf(listOf<SubpageRoute>()) }
    val topProgress = remember { Animatable(0f) }
    // 右滑返回已经把顶层页移出屏幕：随后的出栈不再重复播放退出动画。
    var swipeDismissedToken by remember { mutableStateOf<String?>(null) }
    // 手指拖动中的进度（null = 不在拖动）。
    var dragProgress by remember { mutableStateOf<Float?>(null) }
    val currentOnTopRouteSettled by rememberUpdatedState(onTopRouteSettled)
    val scope = rememberCoroutineScope()
    val backDispatcher = LocalOnBackPressedDispatcherOwner.current?.onBackPressedDispatcher
    val spec = tween<Float>(SubpageTransition.DURATION_MILLIS, easing = SubpageEasing)

    suspend fun exitTop(token: String?) {
        if (token != null && swipeDismissedToken == token) {
            swipeDismissedToken = null
            topProgress.snapTo(1f)
        } else {
            topProgress.snapTo(0f)
            topProgress.animateTo(1f, spec)
        }
    }

    suspend fun enterTop() {
        topProgress.snapTo(1f)
        withFrameNanos { }
        withFrameNanos { }
        topProgress.animateTo(0f, spec)
    }

    LaunchedEffect(stack) {
        val desiredTop = stack.lastOrNull()
        val currentTop = renderedStack.lastOrNull()
        currentOnTopRouteSettled(null)
        when {
            desiredTop == null -> {
                if (currentTop != null) {
                    exitTop(currentTop.token)
                    renderedStack = emptyList()
                    topProgress.snapTo(0f)
                }
            }
            currentTop == null -> {
                renderedStack = listOf(desiredTop)
                topProgress.snapTo(0f)
                // 根页首次出现直接展示，不重复子页面右滑动画。
                if (desiredTop.depth > 0) enterTop()
            }
            desiredTop.token == currentTop.token -> {
                renderedStack = renderedStack.dropLast(1) + desiredTop
                topProgress.snapTo(0f)
            }
            desiredTop.depth > currentTop.depth -> {
                renderedStack = renderedStack + desiredTop
                enterTop()
            }
            desiredTop.depth < currentTop.depth -> {
                val existingIndex = renderedStack.indexOfFirst { it.token == desiredTop.token }
                exitTop(currentTop.token)
                if (existingIndex != -1) {
                    renderedStack = renderedStack.take(existingIndex + 1)
                    topProgress.snapTo(0f)
                } else {
                    val baseIndex = renderedStack.indexOfLast { it.depth < desiredTop.depth }
                    val base = if (baseIndex == -1) emptyList() else renderedStack.take(baseIndex + 1)
                    renderedStack = base + desiredTop
                    enterTop()
                }
            }
            else -> {
                // 同级换页：顶层先滑出，再滑入新页面。
                exitTop(currentTop.token)
                renderedStack = renderedStack.dropLast(1) + desiredTop
                enterTop()
            }
        }
        currentOnTopRouteSettled(renderedStack.lastOrNull())
    }

    BoxWithConstraints(modifier = modifier) {
        val widthPx = constraints.maxWidth.toFloat()
        val progressNow = dragProgress ?: topProgress.value
        val hasBase = baseContent != null
        if (baseContent != null) {
            val layer =
                when {
                    renderedStack.isEmpty() -> null
                    renderedStack.size == 1 -> SubpageTransition.underlay(progressNow, reduceMotion)
                    else -> SubpageTransition.underlay(0f, reduceMotion)
                }
            Box(
                modifier =
                    Modifier
                        .fillMaxSize()
                        .layerTransform(layer, widthPx)
                        .background(backgroundColor)
                        .then(if (renderedStack.isNotEmpty()) CoveredPageSemantics else Modifier),
            ) {
                baseContent()
            }
        }
        renderedStack.forEachIndexed { index, route ->
            key(route.token) {
                val isTop = index == renderedStack.lastIndex
                val layer =
                    when {
                        isTop -> SubpageTransition.top(progressNow, reduceMotion)
                        index == renderedStack.lastIndex - 1 -> SubpageTransition.underlay(progressNow, reduceMotion)
                        else -> SubpageTransition.underlay(0f, reduceMotion)
                    }
                val swipeEnabled = isTop && (index > 0 || hasBase) && backDispatcher != null
                Box(
                    modifier =
                        Modifier
                            .fillMaxSize()
                            .layerTransform(layer, widthPx)
                            .background(backgroundColor)
                            .then(contentModifier(route))
                            .then(
                                if (swipeEnabled) {
                                    val latestWidthPx by androidx.compose.runtime.rememberUpdatedState(widthPx)
                                    val latestBackDispatcher by androidx.compose.runtime.rememberUpdatedState(backDispatcher)
                                    val latestSpec by androidx.compose.runtime.rememberUpdatedState(spec)
                                    Modifier.pointerInput(route.token) {
                                        val velocityTracker = VelocityTracker()
                                        awaitEachGesture {
                                            val down = awaitFirstDown(requireUnconsumed = false)
                                            if (topProgress.isRunning) return@awaitEachGesture
                                            var accepted = false
                                            velocityTracker.resetTracking()
                                            val slopChange =
                                                awaitHorizontalTouchSlopOrCancellation(down.id) { change, over ->
                                                    val total = change.position - down.position
                                                    if (over > 0f && SubpageTransition.acceptsDrag(total.x, total.y)) {
                                                        change.consume()
                                                        accepted = true
                                                    }
                                                } ?: return@awaitEachGesture
                                            if (!accepted) return@awaitEachGesture
                                            var progress = SubpageTransition.dragProgress(0f, slopChange.position.x - down.position.x, latestWidthPx)
                                            dragProgress = progress
                                            velocityTracker.addPosition(slopChange.uptimeMillis, slopChange.position)
                                            val completed =
                                                horizontalDrag(slopChange.id) { change ->
                                                    val dx = change.position.x - change.previousPosition.x
                                                    progress = SubpageTransition.dragProgress(progress, dx, latestWidthPx)
                                                    dragProgress = progress
                                                    velocityTracker.addPosition(change.uptimeMillis, change.position)
                                                    change.consume()
                                                }
                                            val velocityDp = if (completed) velocityTracker.calculateVelocity().x / density else 0f
                                            val finish = completed && SubpageTransition.shouldComplete(progress, velocityDp)
                                            val token = route.token
                                            scope.launch {
                                                topProgress.snapTo(progress)
                                                dragProgress = null
                                                if (finish) {
                                                    topProgress.animateTo(1f, tween(SubpageTransition.remainingDuration(progress, 1f), easing = SubpageEasing))
                                                    swipeDismissedToken = token
                                                    latestBackDispatcher?.onBackPressed()
                                                    // 返回没有被任何页面处理（栈未变化）：回弹。
                                                    delay(400)
                                                    if (swipeDismissedToken == token && renderedStack.lastOrNull()?.token == token) {
                                                        swipeDismissedToken = null
                                                        topProgress.animateTo(0f, latestSpec)
                                                    }
                                                } else {
                                                    topProgress.animateTo(0f, tween(SubpageTransition.remainingDuration(progress, 0f), easing = SubpageEasing))
                                                }
                                            }
                                        }
                                    }
                                } else {
                                    Modifier
                                },
                            )
                            .then(if (!isTop) CoveredPageSemantics else Modifier),
                ) {
                    content(route)
                }
            }
        }
    }
}

/** 按 [SubpageTransition.Layer] 平移、淡出、加遮罩，并在左缘外侧画细阴影。 */
private fun Modifier.layerTransform(layer: SubpageTransition.Layer?, widthPx: Float): Modifier {
    if (layer == null) return this
    return this
        .graphicsLayer {
            translationX = layer.offsetFraction * widthPx
            alpha = layer.alpha
        }
        .drawBehind {
            if (layer.shadowAlpha > 0f) {
                val shadow = SubpageTransition.SHADOW_WIDTH_DP.dp.toPx()
                drawRect(
                    brush = Brush.horizontalGradient(listOf(Color.Transparent, Color.Black.copy(alpha = layer.shadowAlpha)), startX = -shadow, endX = 0f),
                    topLeft = Offset(-shadow, 0f),
                    size = Size(shadow, size.height),
                )
            }
        }
        .drawWithContent {
            drawContent()
            if (layer.dimAlpha > 0f) drawRect(Color.Black.copy(alpha = layer.dimAlpha))
        }
}
