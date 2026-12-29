package com.redcode.im.androidapp.ui.v4.shell

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.spring
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.runtime.Composable
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.lerp
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.changedToUp
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChange
import androidx.compose.ui.input.pointer.util.VelocityTracker
import androidx.compose.ui.platform.LocalDensity
import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.floor
import kotlin.math.max
import kotlin.math.min

/**
 * 跟手切页（Telegram 风格）的纯逻辑与可复用组件。聊天顶部分组用它，
 * 第二步底部主 Tab 栏也复用：位置用“小数页号”表示（1.5 = 第 1 页与第 2 页正中间）。
 * 距离、速度都用 dp / dp 每秒，与密度无关。
 */
object V4FollowSwipe {
    /** 松手时越过这个比例（相对一页宽）就吸附到下一页。 */
    const val SETTLE_HALF: Float = 0.5f

    /** 位置接近整数的容差，用来判断一页是否完全停住。 */
    const val EPS: Float = 1e-3f
}

/** 一次手势由谁接手：分组之间跟手，还是交给原有的主 Tab 逻辑（松手后切换）。 */
enum class V4SwipeOwner {
    Follow,
    Parent,

    /** 横向意图明确但外侧没有目标：接手并消费这次拖动，页面保持不动（避免行上的长按被误触发）。 */
    Block,
}

/**
 * 手指按下时所在页 [startIndex] 与滑动方向 [direction]（手指向左 = +1，向右 = -1）决定接手方：
 * 目标页在 0 until [count] 内就跟手，否则（边界页继续往外滑）整次交给上层。判定后整次手势不再改变。
 */
fun v4SwipeOwner(startIndex: Int, direction: Int, count: Int): V4SwipeOwner =
    if (direction != 0 && startIndex + direction in 0 until count) V4SwipeOwner.Follow else V4SwipeOwner.Parent

/** 手指按下时位置为 [startPosition]（可能是吸附动画进行到一半的小数位置），累计水平位移 [dx]（像素，向左为负）对应的小数页位置，限制在 [0, count-1]。 */
fun v4FollowPosition(startPosition: Float, dx: Float, pageWidth: Float, count: Int): Float {
    if (count <= 0 || pageWidth <= 0f) return 0f
    return (startPosition - dx / pageWidth).coerceIn(0f, (count - 1).toFloat())
}

/**
 * 松手后落到哪一页。
 * - [position] 为当前小数页位置，[velocityDpPerSec] 为手指水平速度（向左为负）。
 * - 滑过半页（含）吸附到该方向相邻页；否则位移超过 [V4TabSwipe.FLING_MIN_DISTANCE_DP] 且速度够快、
 *   方向与位移一致也吸附；反向甩（越过半页后又向回甩）则回到起始页。
 */
fun v4SettleTarget(
    startIndex: Int,
    position: Float,
    velocityDpPerSec: Float,
    pageWidthDp: Float,
    count: Int,
): Int {
    if (count <= 0) return 0
    val start = startIndex.coerceIn(0, count - 1)
    val offset = position - start
    if (offset == 0f) return start
    val dir = if (offset > 0f) 1 else -1
    val distanceDp = abs(offset) * pageWidthDp
    val fastEnough = abs(velocityDpPerSec) >= V4TabSwipe.FLING_VELOCITY_DP_PER_SEC
    // 手指向左（速度为负）= 位置增大。
    val velDir = if (velocityDpPerSec < 0f) 1 else -1
    val advance =
        when {
            fastEnough && distanceDp >= V4TabSwipe.FLING_MIN_DISTANCE_DP -> velDir == dir
            else -> abs(offset) >= V4FollowSwipe.SETTLE_HALF
        }
    return if (advance) (start + dir).coerceIn(0, count - 1) else start
}

/** 在 [position] 处激活胶囊的 left / width（按相邻两项等比插值）；数据不全返回 null。 */
fun v4PillBounds(position: Float, lefts: List<Float>, widths: List<Float>): Pair<Float, Float>? {
    val n = min(lefts.size, widths.size)
    if (n == 0) return null
    val p = position.coerceIn(0f, (n - 1).toFloat())
    val lo = floor(p).toInt()
    val hi = min(lo + 1, n - 1)
    val t = p - lo
    return (lefts[lo] + (lefts[hi] - lefts[lo]) * t) to (widths[lo] + (widths[hi] - widths[lo]) * t)
}

/** 第 [index] 项的“激活程度”0..1：位置正好在它上面是 1，离开一整页是 0，中间线性。 */
fun v4ActiveWeight(position: Float, index: Int): Float = max(0f, 1f - abs(position - index))

/** 需要同时显示的页范围（滑到一半时是相邻两页，停稳是一页）。 */
fun v4VisiblePages(position: Float, count: Int): IntRange {
    if (count <= 0) return IntRange.EMPTY
    val lo = floor(position + V4FollowSwipe.EPS).toInt().coerceIn(0, count - 1)
    val hi = ceil(position - V4FollowSwipe.EPS).toInt().coerceIn(lo, count - 1)
    return lo..hi
}

/**
 * 聊天页把分组状态交给外壳，外壳据此判断一次横滑归谁：分组之间跟手，还是整页主 Tab 跟手。
 * 只在手势里读，不触发重组，所以用普通字段。[folderBarRect] 为分组栏在根坐标里的区域（不参与切页）。
 */
class V4ChatSwipeInfo {
    var folderPosition: () -> Float = { 0f }
    var folderCount: Int = 0
    var folderBarRect: androidx.compose.ui.geometry.Rect? = null
}

/**
 * 底部主 Tab 整页跟手的接手判定。
 * - [tabPosition] 为主 Tab 当前小数位置；[direction] 手指向左 = +1。
 * - 聊天 Tab（位置落在 0）且分组还能朝该方向走：交给分组（返回 Parent，外壳不动）。
 * - 其余看目标主 Tab 是否存在；首 / 末主 Tab 继续往外滑返回 Parent，且外壳在 Parent 时什么都不做（不拉出空白，也不回弹）。
 * 按下后整次手势不再重新判定。
 */
fun v4TabFollowOwner(tabPosition: Float, direction: Int, folderPosition: Float, folderCount: Int, tabCount: Int): V4SwipeOwner {
    if (direction == 0) return V4SwipeOwner.Parent
    val tabIndex = Math.round(tabPosition)
    if (tabIndex == 0 && folderCount > 0 &&
        v4SwipeOwner(Math.round(folderPosition), direction, folderCount) == V4SwipeOwner.Follow
    ) {
        return V4SwipeOwner.Parent
    }
    // 外侧没有目标（首 / 末主 Tab 往外滑）：横向意图一成立就接手并消费，页面不动。
    return if (v4SwipeOwner(tabIndex, direction, tabCount) == V4SwipeOwner.Follow) V4SwipeOwner.Follow else V4SwipeOwner.Block
}

/** 激活色与未激活色按 [v4ActiveWeight] 渐变。 */
fun v4MixColor(active: Color, inactive: Color, weight: Float): Color = lerp(inactive, active, weight.coerceIn(0f, 1f))

/** 跟手位置的状态：可被手指直接设值，也可带速度动画吸附。第二步底部 Tab 栏直接复用。 */
class V4FollowPositionState(initial: Float) {
    private val anim = Animatable(initial)
    val value: Float get() = anim.value
    var dragging: Boolean = false
        private set

    /** 松手时带给吸附动画的初速度（页/秒），由动画协程消费一次。 */
    var pendingVelocity: Float = 0f

    fun beginDrag() {
        dragging = true
    }

    suspend fun dragTo(position: Float) = anim.snapTo(position)

    fun endDrag() {
        dragging = false
    }

    suspend fun settleTo(target: Float) {
        val v = pendingVelocity
        pendingVelocity = 0f
        anim.animateTo(target, spring(dampingRatio = Spring.DampingRatioNoBouncy, stiffness = 380f), v)
    }
}

@Composable
fun rememberV4FollowPosition(initial: Float): V4FollowPositionState = remember { V4FollowPositionState(initial) }

/**
 * 多页横向布局：按 [position] 平移，滑到一半时相邻两页各露一半。
 * 读位置只发生在布局 / 绘制阶段，逐帧不触发整体重组。
 */
@Composable
fun V4FollowPages(
    position: V4FollowPositionState,
    count: Int,
    pageKey: (Int) -> Any,
    modifier: Modifier = Modifier,
    content: @Composable BoxScope.(Int) -> Unit,
) {
    val range by remember(count) { derivedStateOf { v4VisiblePages(position.value, count) } }
    Box(modifier.fillMaxSize().clipToBounds()) {
        for (i in range) {
            key(pageKey(i)) {
                Box(
                    Modifier
                        .fillMaxSize()
                        .graphicsLayer { translationX = (i - position.value) * size.width },
                ) { content(i) }
            }
        }
    }
}

/**
 * 跟手手势：不消费子节点已消费的手势（竖滚等放弃整次），按下时已被消费（如分组栏）也放弃。
 * - 水平意图达成（超过 touch slop 且水平分量 >= 竖直 [V4TabSwipe.HORIZONTAL_RATIO] 倍）时，
 *   用 [ownerFor] 按方向决定接手方；Follow 则接管并消费后续事件，逐帧回调 [onDrag]，松手回调 [onFollowEnd]。
 * - Parent（边界外滑）或未达意图：松手回调 [onRelease]，语义同 [v4TabSwipeObserver]。
 * [onFollowStart] 在接手瞬间回调（读当前页号、置标志位），[pageWidthPx] 给出一页的像素宽度。
 */
fun Modifier.v4FollowSwipe(
    enabled: Boolean,
    pageWidthPx: () -> Float,
    ownerFor: (direction: Int) -> V4SwipeOwner,
    onFollowStart: () -> Unit,
    onDrag: (dxPx: Float) -> Unit,
    onFollowEnd: (dxPx: Float, velocityXDpPerSec: Float) -> Unit,
    onRelease: (dxDp: Float, dyDp: Float, velocityXDpPerSec: Float) -> Unit,
    ignoreDownAt: (Offset) -> Boolean = { false },
): Modifier =
    if (!enabled) {
        this
    } else {
        composed {
            val density = LocalDensity.current.density
            val owner = rememberUpdatedState(ownerFor)
            val start = rememberUpdatedState(onFollowStart)
            val drag = rememberUpdatedState(onDrag)
            val followEnd = rememberUpdatedState(onFollowEnd)
            val release = rememberUpdatedState(onRelease)
            val width = rememberUpdatedState(pageWidthPx)
            val ignore = rememberUpdatedState(ignoreDownAt)
            pointerInput(density) {
                val slop = viewConfiguration.touchSlop
                awaitEachGesture {
                    // 在 Initial 通道取按下：会话行的点击 / 长按会在 Main 通道消费按下，不能据此放弃；
                    // 分组栏等不参与切页的区域由 [ignoreDownAt] 明确排除。
                    val down = awaitFirstDown(requireUnconsumed = false, pass = PointerEventPass.Initial)
                    if (ignore.value(down.position)) return@awaitEachGesture
                    val tracker = VelocityTracker()
                    tracker.addPosition(down.uptimeMillis, down.position)
                    val origin = down.position
                    var last = origin
                    var aborted = false
                    var following = false
                    var blocking = false
                    var decided = false
                    var anchorX = 0f
                    try {
                        while (true) {
                            val event = awaitPointerEvent(PointerEventPass.Initial)
                            if (event.changes.size > 1) aborted = true
                            val change = event.changes.firstOrNull { it.id == down.id } ?: break
                            if (change.changedToUp()) {
                                tracker.addPosition(change.uptimeMillis, change.position)
                                last = change.position
                                if (following || blocking) change.consume()
                                break
                            }
                            if (!change.pressed) {
                                aborted = true
                                break
                            }
                            tracker.addPosition(change.uptimeMillis, change.position)
                            last = change.position
                            val dx = last.x - origin.x
                            val dy = last.y - origin.y
                            if (!aborted && !decided && abs(dx) >= slop && abs(dx) >= abs(dy) * V4TabSwipe.HORIZONTAL_RATIO) {
                                decided = true
                                when (owner.value(if (dx < 0f) 1 else -1)) {
                                    V4SwipeOwner.Follow -> {
                                        following = true
                                        // 从越过 slop 的那一刻开始算，避免接手瞬间位置跳一下。
                                        anchorX = if (dx < 0f) -slop else slop
                                        start.value()
                                    }
                                    V4SwipeOwner.Block -> blocking = true
                                    V4SwipeOwner.Parent -> Unit
                                }
                            }
                            if (blocking) {
                                change.consume()
                                if (aborted) break
                            } else if (following) {
                                change.consume()
                                if (aborted) break
                                drag.value(dx - anchorX)
                            } else {
                                if (aborted) break
                                // 未接手：等 Main 通道，子节点（列表竖滚等）已消费位移就放弃整次手势。
                                val main = awaitPointerEvent(PointerEventPass.Main)
                                val c = main.changes.firstOrNull { it.id == down.id }
                                if (c != null && c.positionChange() != Offset.Zero && c.isConsumed) {
                                    aborted = true
                                    break
                                }
                            }
                        }
                    } finally {
                        // 拖动途中若 enabled 变假、页面被卸载或手势被协程取消，必须通知上层结束 dragging 状态，
                        // 否则 V4FollowPositionState.dragging 永久为 true 会冻结所有点击切 Tab / 分组动画。
                        if (following) {
                            val dxPx = last.x - origin.x
                            val vx = tracker.calculateVelocity().x / density
                            following = false
                            followEnd.value(dxPx - anchorX, vx)
                        }
                    }
                    if (!blocking && !aborted) {
                        val dxPx = last.x - origin.x
                        val vx = tracker.calculateVelocity().x / density
                        release.value(dxPx / density, (last.y - origin.y) / density, vx)
                    }
                }
            }
        }
    }
