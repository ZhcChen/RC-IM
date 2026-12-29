package com.redcode.im.androidapp.ui.v4

import android.graphics.ColorMatrix
import android.graphics.ColorMatrixColorFilter
import android.graphics.RenderEffect
import android.graphics.Shader
import android.os.Build
import androidx.annotation.RequiresApi
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.runtime.Composable
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.draw.dropShadow
import androidx.compose.ui.draw.innerShadow
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.asComposeRenderEffect
import androidx.compose.ui.graphics.drawscope.translate
import androidx.compose.ui.graphics.layer.GraphicsLayer
import androidx.compose.ui.graphics.layer.drawLayer
import androidx.compose.ui.graphics.rememberGraphicsLayer
import androidx.compose.ui.graphics.shadow.Shadow
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.layout.positionInRoot
import androidx.compose.ui.unit.DpOffset
import androidx.compose.ui.unit.dp

/**
 * Liquid Glass 材质（FR-011，自绘，不依赖系统玻璃组件）。原型 `.glass`：
 * `background: bg 80%` + `backdrop-filter: blur(24px) saturate(180%)` + 1px 白色描边 + 顶部内高光 + 投影。
 *
 * 用法：被压在下面滚动的内容加 [v4GlassSource]，玻璃元素加 [v4Glass] 并传同一个 [V4GlassState]。
 * 二者须是兄弟节点（玻璃不能是来源的子节点，否则会把自己录进去）。
 *
 * 降级策略：
 * - API 31+：把来源内容录到 GraphicsLayer，按玻璃位置平移后用 RenderEffect（饱和度 180% + 高斯模糊 24dp）
 *   绘制，再叠 80% 半透明底、描边、顶部高光与投影，效果与原型一致。
 * - API 24～30：系统没有 RenderEffect，不做实时模糊；改为 96% 近不透明底 + 同样的描边、高光与投影
 *   （“不透明高斯近似”），背后内容只透出很淡的轮廓。
 * - 没有来源（玻璃压在静态底色上）时只画半透明底，与原型在纯色上的观感相同。
 */
@Stable
class V4GlassState {
    internal var sourceLayer: GraphicsLayer? = null
    internal var sourceOffset by mutableStateOf(Offset.Zero)

    /** 来源每次重录递增，玻璃读取它以便随滚动重绘。 */
    internal var version by mutableIntStateOf(0)
}

@Composable
fun rememberV4GlassState(): V4GlassState = remember { V4GlassState() }

/** 当前系统是否支持实时背景模糊（RenderEffect，API 31+）。 */
fun v4GlassSupportsBlur(sdkInt: Int = Build.VERSION.SDK_INT): Boolean = sdkInt >= Build.VERSION_CODES.S

/** 标记被玻璃压住的内容：每次绘制时录到图层，供 [v4Glass] 取样。 */
fun Modifier.v4GlassSource(state: V4GlassState): Modifier =
    composed {
        val layer = rememberGraphicsLayer()
        state.sourceLayer = layer
        this
            .onGloballyPositioned { state.sourceOffset = it.positionInRoot() }
            .drawWithContent {
                layer.record { this@drawWithContent.drawContent() }
                drawLayer(layer)
                state.version++
            }
    }

@RequiresApi(Build.VERSION_CODES.S)
private fun glassRenderEffect(blurPx: Float): androidx.compose.ui.graphics.RenderEffect {
    val saturate = ColorMatrix().apply { setSaturation(1.8f) }
    val blur = RenderEffect.createBlurEffect(blurPx, blurPx, Shader.TileMode.CLAMP)
    return RenderEffect.createChainEffect(RenderEffect.createColorFilterEffect(ColorMatrixColorFilter(saturate)), blur)
        .asComposeRenderEffect()
}

/**
 * 玻璃材质修饰器。[state] 为空或系统不支持模糊时按降级策略绘制。
 * [elevated] = false 时不画投影（例如顶栏滚动玻璃化只需模糊 + 分隔，不需要浮起感）。
 */
fun Modifier.v4Glass(
    shape: Shape,
    state: V4GlassState? = null,
    elevated: Boolean = true,
    bordered: Boolean = true,
    opaqueWithoutSource: Boolean = false,
): Modifier =
    composed {
        val colors = V4Theme.colors
        val blurLayer = rememberGraphicsLayer()
        var selfOffset by remember { mutableStateOf(Offset.Zero) }
        val blurRadius = V4Theme.dimens.glassBlur
        val tint = v4GlassTint(colors, hasSource = state != null, sdkInt = Build.VERSION.SDK_INT, opaqueWithoutSource = opaqueWithoutSource)
        val shadow = colors.glassShadow
        var result = this
        if (elevated) {
            result = result.dropShadow(
                shape,
                Shadow(
                    radius = shadow.blur,
                    color = shadow.color,
                    spread = shadow.spread,
                    offset = DpOffset(shadow.offsetX, shadow.offsetY),
                ),
            )
        }
        val density = androidx.compose.ui.platform.LocalDensity.current
        val blurPx = with(density) { blurRadius.toPx() }
        val cachedEffect =
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                remember(blurPx) { glassRenderEffect(blurPx) }
            } else {
                null
            }
        result = result
            .onGloballyPositioned { selfOffset = it.positionInRoot() }
            .clip(shape)
            .drawWithContent {
                val source = state?.sourceLayer
                if (state != null && source != null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.S && cachedEffect != null) {
                    // 读取 version 订阅来源重录：来源滚动时玻璃跟着重绘；RenderEffect 按 blurPx 缓存避免每帧重建。
                    state.version
                    val delta = state.sourceOffset - selfOffset
                    blurLayer.renderEffect = cachedEffect
                    blurLayer.record { translate(delta.x, delta.y) { drawLayer(source) } }
                    drawLayer(blurLayer)
                }
                drawRect(tint)
                drawContent()
            }
            .innerShadow(shape, Shadow(radius = 0.dp, color = colors.glassHighlight, offset = DpOffset(0.dp, 1.dp)))
        if (bordered) result = result.border(1.dp, colors.glassBorder, shape)
        result
    }

/** 玻璃容器：[v4Glass] 的 Box 包装。 */
@Composable
fun V4GlassSurface(
    shape: Shape,
    modifier: Modifier = Modifier,
    state: V4GlassState? = null,
    elevated: Boolean = true,
    content: @Composable BoxScope.() -> Unit,
) {
    Box(modifier = modifier.v4Glass(shape, state, elevated), content = content)
}

/**
 * 玻璃底色：有来源但系统不支持模糊时用近不透明底；没有来源时默认用 80% 半透明底，
 * [opaqueWithoutSource] 为 true（浮层压在任意内容上、无法取样，如操作菜单）时也用近不透明底，避免背后文字清晰透出。
 */
internal fun v4GlassTint(colors: V4Colors, hasSource: Boolean, sdkInt: Int, opaqueWithoutSource: Boolean = false): Color =
    when {
        hasSource -> if (v4GlassSupportsBlur(sdkInt)) colors.glassTint else colors.glassTintOpaque
        opaqueWithoutSource -> colors.glassTintOpaque
        else -> colors.glassTint
    }
