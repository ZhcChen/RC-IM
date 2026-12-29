package com.redcode.im.androidapp.feature.chat

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.AnimationVector1D
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.tween

private val MessageEntryEasing = CubicBezierEasing(0.2f, 0.8f, 0.2f, 1f)
private const val MESSAGE_ENTRY_DURATION_MS = 260

/**
 * 新消息入场动画（透明度/位移进度 0→1）。
 *
 * `freshEntry` 由时间线在跟随到底部后清除；若清除发生在入场动画进行中，
 * `LaunchedEffect(freshEntry)` 会取消正在执行的动画。此时进度必须继续补到 1，
 * 否则消息停留在透明状态（占位存在但看不见，重新进入会话才恢复）。
 */
internal suspend fun runMessageEntryAnimation(
    progress: Animatable<Float, AnimationVector1D>,
    freshEntry: Boolean,
) {
    if (freshEntry) {
        progress.snapTo(0f)
    } else if (progress.value >= 1f) {
        return
    }
    progress.animateTo(
        targetValue = 1f,
        animationSpec = tween(durationMillis = MESSAGE_ENTRY_DURATION_MS, easing = MessageEntryEasing),
    )
}
