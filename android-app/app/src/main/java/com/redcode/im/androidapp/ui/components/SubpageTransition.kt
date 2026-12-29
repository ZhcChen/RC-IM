package com.redcode.im.androidapp.ui.components

import kotlin.math.abs

/**
 * 子页面进出与右滑返回的纯逻辑（011 FR-012 补充，参考 Telegram）。
 *
 * 进度约定同 [RedCodeSubpageStack]：`progress = 0` 顶层页完全展示，`progress = 1` 顶层页完全移出（在屏幕右侧外）。
 * - 顶层页：从右侧滑入 / 滑出，左缘带细阴影（随进度变淡）。
 * - 下层页：顶层页完全展示时左移 1/3 屏宽并加 20% 遮罩，随进度回到原位、遮罩消失。
 * - 系统关闭动画（“减少动态效果”）时：不平移，顶层页淡入淡出，下层页不加遮罩。
 */
object SubpageTransition {
    /** 进出时长（约 300ms，减速曲线）。 */
    const val DURATION_MILLIS = 300

    /** 下层页最大左移比例（屏宽的 1/3）。 */
    const val UNDERLAY_SHIFT = 1f / 3f

    /** 下层页最大遮罩不透明度。 */
    const val UNDERLAY_DIM = 0.2f

    /** 松手时拖过该比例即完成返回。 */
    const val COMPLETE_FRACTION = 1f / 3f

    /** 松手速度（dp/s）超过该值按方向直接完成 / 取消。 */
    const val FLING_VELOCITY_DP = 600f

    /** 左缘阴影宽度（dp）与最大不透明度。 */
    const val SHADOW_WIDTH_DP = 10f
    const val SHADOW_ALPHA = 0.14f

    data class Layer(
        /** 横向位移，单位为屏宽（正数向右）。 */
        val offsetFraction: Float,
        /** 页面整体透明度。 */
        val alpha: Float,
        /** 盖在页面上的黑色遮罩不透明度。 */
        val dimAlpha: Float,
        /** 左缘阴影不透明度（只用于顶层页）。 */
        val shadowAlpha: Float,
    )

    fun top(progress: Float, reduceMotion: Boolean): Layer {
        val p = progress.coerceIn(0f, 1f)
        return if (reduceMotion) {
            Layer(offsetFraction = 0f, alpha = 1f - p, dimAlpha = 0f, shadowAlpha = 0f)
        } else {
            Layer(offsetFraction = p, alpha = 1f, dimAlpha = 0f, shadowAlpha = SHADOW_ALPHA * (1f - p))
        }
    }

    /** 顶层页之下的那一页（或主界面）。[topProgress] 为顶层页进度。 */
    fun underlay(topProgress: Float, reduceMotion: Boolean): Layer {
        val p = topProgress.coerceIn(0f, 1f)
        return if (reduceMotion) {
            Layer(offsetFraction = 0f, alpha = 1f, dimAlpha = 0f, shadowAlpha = 0f)
        } else {
            Layer(offsetFraction = -UNDERLAY_SHIFT * (1f - p), alpha = 1f, dimAlpha = UNDERLAY_DIM * (1f - p), shadowAlpha = 0f)
        }
    }

    /**
     * 越过触摸阈值时是否接管为“右滑返回”：只认向右、且横向分量大于纵向的拖动；
     * 向左（聊天消息左滑回复）与纵向滚动都不接管。横向滚动内容在子节点先消费，轮不到这里。
     */
    fun acceptsDrag(dx: Float, dy: Float): Boolean = dx > 0f && abs(dx) > abs(dy)

    /** 拖动中的进度：按屏宽换算并限制在 0..1。 */
    fun dragProgress(start: Float, dragPx: Float, widthPx: Float): Float =
        if (widthPx <= 0f) start else (start + dragPx / widthPx).coerceIn(0f, 1f)

    /** 松手后是否完成返回：快速右甩直接完成，快速左甩回弹；否则看是否拖过 1/3 屏宽。 */
    fun shouldComplete(progress: Float, velocityDpPerSecond: Float): Boolean =
        when {
            velocityDpPerSecond >= FLING_VELOCITY_DP -> true
            velocityDpPerSecond <= -FLING_VELOCITY_DP -> false
            else -> progress >= COMPLETE_FRACTION
        }

    /** 从当前进度动画到终点的时长：按剩余距离比例缩短，至少 120ms。 */
    fun remainingDuration(from: Float, to: Float): Int =
        (DURATION_MILLIS * abs(to - from)).toInt().coerceIn(120, DURATION_MILLIS)
}
