package com.redcode.im.androidapp.ui.brand

import androidx.compose.ui.graphics.graphicsLayer

import androidx.annotation.DrawableRes
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.scale
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.unit.Dp
import com.redcode.im.androidapp.R

/**
 * 品牌资源的唯一入口。应用内凡是要显示品牌 Logo / 通知小图标的地方都只通过这里取资源，
 * 不直接写 `R.drawable.brand_logo` 等资源名（`BrandAssetUsageTest` 会扫描源码拦截）。
 *
 * 资源本身由 `scripts/brand/generate-brand-assets.swift` 从主源 `scripts/brand/master/` 生成；
 * 换 Logo 的步骤见 `docs/reference/operations/brand-assets.md`。
 */
object BrandAssets {
    /** 全彩方形 Logo（与应用图标同一图形，矢量，满版不带圆角）。 */
    @DrawableRes
    val logo: Int = R.drawable.brand_logo

    /** 通知栏小图标（单色剪影，系统按状态栏着色）。 */
    @DrawableRes
    val notificationIcon: Int = R.drawable.ic_stat_brand

    /** 应用内 Logo 的圆角占边长比例（与 iOS / 桌面端一致，同 iOS 图标遮罩的 0.2237）。 */
    const val CORNER_RATIO: Float = 0.2237f
}

/** 与 [BrandLogo] 同形的圆角形状（例如二维码中心 Logo 外圈的白色底板）。 */
fun brandLogoShape(size: Dp): RoundedCornerShape = RoundedCornerShape(size * BrandAssets.CORNER_RATIO)

/**
 * 应用内品牌 Logo：应用图标同款图形，按 [BrandAssets.CORNER_RATIO] 裁圆角。
 * 登录 / 注册 / 启动过渡 / 关于 / 二维码中心等所有位置都用它。[breathing] 为启动页的呼吸动效。
 */
@Composable
fun BrandLogo(
    size: Dp,
    modifier: Modifier = Modifier,
    breathing: Boolean = false,
    contentDescription: String? = null,
) {
    val scaleState =
        if (breathing) {
            val transition = rememberInfiniteTransition(label = "brandLogoBreathe")
            transition.animateFloat(1f, 1.05f, infiniteRepeatable(tween(800), RepeatMode.Reverse), label = "brandLogoScale")
        } else {
            null
        }
    Image(
        painter = painterResource(BrandAssets.logo),
        contentDescription = contentDescription,
        contentScale = ContentScale.Fit,
        modifier = modifier
            .size(size)
            .then(
                if (scaleState != null) {
                    Modifier.graphicsLayer {
                        val s = scaleState.value
                        scaleX = s
                        scaleY = s
                    }
                } else {
                    Modifier
                },
            )
            .clip(brandLogoShape(size)),
    )
}
