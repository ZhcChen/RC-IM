package com.redcode.im.androidapp.ui.v4

import androidx.annotation.DrawableRes
import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.graphics.vector.VectorGroup
import androidx.compose.ui.graphics.vector.VectorNode
import androidx.compose.ui.graphics.vector.VectorPath
import androidx.compose.ui.graphics.vector.rememberVectorPainter
import androidx.compose.ui.res.vectorResource
import androidx.compose.ui.unit.Dp
import com.redcode.im.androidapp.ui.theme.V4Tokens

/** 原型图标线宽：屏幕固定 1.7px（`vector-effect: non-scaling-stroke`）。 */
const val V4_ICON_BASE_STROKE: Float = 1.7f

/** 导出的 `v4_ic_*` 视口边长。 */
const val V4_ICON_VIEWPORT: Float = 24f

/**
 * 导出资产在 [sizeDp] 尺寸显示时应写入的视口线宽：`1.7 × 24 / sizeDp`（20 → 2.04，16 → 2.55，24 → 1.7），
 * 这样屏幕上的线宽恒为 1.7dp，与原型一致（T019 接入注意）。
 */
fun v4IconStrokeWidth(sizeDp: Float, baseStroke: Float = V4_ICON_BASE_STROKE, viewport: Float = V4_ICON_VIEWPORT): Float {
    require(sizeDp > 0f) { "icon size must be positive" }
    return baseStroke * viewport / sizeDp
}

/** 资产里每条路径线宽的缩放系数（资产线宽可能不是 1.7，例如原型特例加粗的图标，按比例一起修正）。 */
fun v4IconStrokeFactor(sizeDp: Float, viewport: Float = V4_ICON_VIEWPORT): Float =
    v4IconStrokeWidth(sizeDp, baseStroke = V4_ICON_BASE_STROKE, viewport = viewport) / V4_ICON_BASE_STROKE

/** 复制矢量并按 [factor] 缩放所有路径线宽（填充、几何不变）。 */
fun ImageVector.withStrokeFactor(factor: Float): ImageVector {
    if (factor == 1f) return this
    val builder = ImageVector.Builder(
        name = name,
        defaultWidth = defaultWidth,
        defaultHeight = defaultHeight,
        viewportWidth = viewportWidth,
        viewportHeight = viewportHeight,
        tintColor = tintColor,
        tintBlendMode = tintBlendMode,
        autoMirror = autoMirror,
    )
    fun add(node: VectorNode) {
        when (node) {
            is VectorGroup -> {
                builder.addGroup(
                    name = node.name,
                    rotate = node.rotation,
                    pivotX = node.pivotX,
                    pivotY = node.pivotY,
                    scaleX = node.scaleX,
                    scaleY = node.scaleY,
                    translationX = node.translationX,
                    translationY = node.translationY,
                    clipPathData = node.clipPathData,
                )
                node.forEach(::add)
                builder.clearGroup()
            }
            is VectorPath -> builder.addPath(
                pathData = node.pathData,
                pathFillType = node.pathFillType,
                name = node.name,
                fill = node.fill,
                fillAlpha = node.fillAlpha,
                stroke = node.stroke,
                strokeAlpha = node.strokeAlpha,
                strokeLineWidth = node.strokeLineWidth * factor,
                strokeLineCap = node.strokeLineCap,
                strokeLineJoin = node.strokeLineJoin,
                strokeLineMiter = node.strokeLineMiter,
                trimPathStart = node.trimPathStart,
                trimPathEnd = node.trimPathEnd,
                trimPathOffset = node.trimPathOffset,
            )
        }
    }
    root.forEach(::add)
    return builder.build()
}

/**
 * v4 线性图标：加载 `R.drawable.v4_ic_*`，按显示尺寸修正线宽，并用 [tint] 着色。
 * 尺寸只用 4 档：16（行内）、20（搜索框 / 菜单 / 设置行）、24（默认，工具栏 / Tab）、特例。
 */
@Composable
fun V4Icon(
    @DrawableRes icon: Int,
    contentDescription: String?,
    modifier: Modifier = Modifier,
    size: Dp = V4Tokens.Icon.Md,
    tint: Color = V4Theme.colors.icon,
) {
    val source = ImageVector.vectorResource(icon)
    val vector = remember(source, size) { source.withStrokeFactor(v4IconStrokeFactor(size.value, source.viewportWidth)) }
    Image(
        painter = rememberVectorPainter(vector),
        contentDescription = contentDescription,
        modifier = modifier.size(size),
        colorFilter = if (tint == Color.Unspecified) null else ColorFilter.tint(tint),
    )
}
