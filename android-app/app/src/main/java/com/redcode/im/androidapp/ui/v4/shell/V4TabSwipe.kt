package com.redcode.im.androidapp.ui.v4.shell

import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.changedToUp
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChange
import androidx.compose.ui.input.pointer.util.VelocityTracker
import androidx.compose.ui.platform.LocalDensity
import kotlin.math.abs

/**
 * Tab 根页左右滑切页（对齐 Telegram：手指向左滑 = 下一个）的纯逻辑，JVM 可测。
 * 距离、速度都用 dp / dp 每秒，与屏幕密度无关。
 */
sealed interface V4TabSwipeAction {
    /** 不处理。 */
    data object None : V4TabSwipeAction

    /** 切换聊天顶部分组：[delta] 为 +1（下一个）或 -1（上一个）。 */
    data class SwitchFolder(val delta: Int) : V4TabSwipeAction

    /** 切换到另一个底部 Tab。 */
    data class SwitchTab(val target: V4ShellTab) : V4TabSwipeAction
}

object V4TabSwipe {
    /** 水平位移阈值。 */
    const val DISTANCE_DP: Float = 60f

    /** 快速轻扫：位移至少这么多，且速度够大时也算。 */
    const val FLING_MIN_DISTANCE_DP: Float = 24f
    const val FLING_VELOCITY_DP_PER_SEC: Float = 700f

    /** 水平分量至少是竖直分量的这么多倍。 */
    const val HORIZONTAL_RATIO: Float = 1.5f
}

/** 是否构成明确的水平意图（斜向、位移太小都不算）。 */
fun v4IsHorizontalSwipe(dxDp: Float, dyDp: Float, velocityXDpPerSec: Float): Boolean {
    val adx = abs(dxDp)
    if (adx < abs(dyDp) * V4TabSwipe.HORIZONTAL_RATIO) return false
    if (adx >= V4TabSwipe.DISTANCE_DP) return true
    return adx >= V4TabSwipe.FLING_MIN_DISTANCE_DP &&
        abs(velocityXDpPerSec) >= V4TabSwipe.FLING_VELOCITY_DP_PER_SEC &&
        // 速度方向要与位移方向一致。
        (velocityXDpPerSec > 0f) == (dxDp > 0f)
}

/** 底部 Tab 顺序中相邻的 Tab；越界返回 null。 */
fun v4AdjacentTab(tab: V4ShellTab, delta: Int): V4ShellTab? = V4ShellTab.entries.getOrNull(tab.ordinal + delta)

/**
 * 决定一次水平滑动做什么。
 * - [dxDp] < 0（手指向左）= 下一个，> 0 = 上一个。
 * - 聊天 Tab：先切分组，到头了再切 Tab；其它 Tab 直接切 Tab；Tab 到头不动。
 * - [selectionMode]（会话多选）或 [enabled] 为 false（子页、搜索、弹层、键盘等）一律不动。
 */
fun v4TabSwipeDecision(
    dxDp: Float,
    dyDp: Float,
    velocityXDpPerSec: Float,
    tab: V4ShellTab,
    folderIndex: Int,
    folderCount: Int,
    selectionMode: Boolean,
    enabled: Boolean = true,
): V4TabSwipeAction {
    if (!enabled || selectionMode) return V4TabSwipeAction.None
    if (!v4IsHorizontalSwipe(dxDp, dyDp, velocityXDpPerSec)) return V4TabSwipeAction.None
    val delta = if (dxDp < 0f) 1 else -1
    if (tab == V4ShellTab.Chats && folderCount > 0) {
        val next = folderIndex + delta
        if (next in 0 until folderCount) return V4TabSwipeAction.SwitchFolder(delta)
    }
    return v4AdjacentTab(tab, delta)?.let { V4TabSwipeAction.SwitchTab(it) } ?: V4TabSwipeAction.None
}

/**
 * 观察手势、松手时回调 (dxDp, dyDp, velocityXDpPerSec)。在 Main 通道只观察、从不消费：
 * 子节点（列表竖滚、分组栏横滚）一旦消费了位移，就放弃本次手势，所以不会抢它们的事件，也不影响点击。
 * 按下已被子节点消费的手势（如分组栏标记“此区域不切页”）、多指、取消同样放弃。[enabled] 为 false 时不装手势。
 */
fun Modifier.v4TabSwipeObserver(
    enabled: Boolean,
    onSwipeEnd: (dxDp: Float, dyDp: Float, velocityXDpPerSec: Float) -> Unit,
): Modifier =
    if (!enabled) {
        this
    } else {
        composed {
            val density = LocalDensity.current.density
            val latest = rememberUpdatedState(onSwipeEnd)
            pointerInput(density) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = true, pass = PointerEventPass.Main)
                    val tracker = VelocityTracker()
                    tracker.addPosition(down.uptimeMillis, down.position)
                    val start = down.position
                    var last = start
                    var aborted = false
                    while (true) {
                        val event = awaitPointerEvent(PointerEventPass.Main)
                        if (event.changes.size > 1) aborted = true
                        val change = event.changes.firstOrNull { it.id == down.id } ?: break
                        if (change.changedToUp()) {
                            tracker.addPosition(change.uptimeMillis, change.position)
                            last = change.position
                            break
                        }
                        if (!change.pressed) {
                            aborted = true
                            break
                        }
                        // 子节点已经消费了位移（滚动 / 拖动），这次手势不归我们。
                        if (change.positionChange() != androidx.compose.ui.geometry.Offset.Zero && change.isConsumed) aborted = true
                        tracker.addPosition(change.uptimeMillis, change.position)
                        last = change.position
                    }
                    if (!aborted) {
                        val vx = tracker.calculateVelocity().x / density
                        latest.value((last.x - start.x) / density, (last.y - start.y) / density, vx)
                    }
                }
            }
        }
    }
