package com.redcode.im.androidapp.ui.v4

import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.defaultMinSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.wrapContentSize
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.painter.Painter
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.LineHeightStyle
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.theme.V4Tokens
import kotlin.math.max
import kotlin.math.roundToInt

/** 头像首字母（原型 `initials`）：多个词取前两个词首字母，否则取第一个字符；按码点取，不拆 emoji 代理对。 */
fun v4AvatarInitials(name: String): String {
    // 019：去掉末尾的括注（如“昵称（已注销）”），首字母只取名字本身。
    val base = name.trim().replace(TRAILING_NOTE, "").ifBlank { name.trim() }
    val parts = base.split(Regex("\\s+")).filter { it.isNotEmpty() }
    if (parts.isEmpty()) return ""
    fun first(word: String): String = String(Character.toChars(word.codePointAt(0)))
    val pick = if (parts.size > 1) first(parts[0]) + first(parts[1]) else first(parts[0])
    return pick.uppercase()
}

private val TRAILING_NOTE = Regex("\\s*[（(][^（()）]*[)）]\\s*$")

/** 七色头像色号（0–6）：按种子（通常为用户 / 群 id）稳定散列，不依赖平台 hashCode 实现。 */
fun v4AvatarColorIndex(seed: String): Int {
    var h = 0L
    seed.forEach { h = (h * 31 + it.code) % 1_000_000_007L }
    return (h % V4Tokens.AvatarGradients.size).toInt()
}

/** 首字母字号：头像边长 × 0.38（原型 `Math.round(s * 0.38)`）。 */
fun v4AvatarFontSize(sizeDp: Float): Float = (sizeDp * 0.38f).roundToInt().toFloat()

/** 在线点直径：22% 边长，最小 10dp（原型 `.avatar.online::after`）。 */
fun v4AvatarOnlineDot(sizeDp: Float): Float = max(sizeDp * 0.22f, 10f)

internal fun v4GradientBrush(gradient: V4Tokens.Gradient): Brush =
    Brush.verticalGradient(*gradient.stops.zip(gradient.colors).toTypedArray())

/**
 * 头像（原型 `.avatar`）：七色渐变 + 白色首字母；有图片时显示图片；[saved] 为收藏夹（主色底 + 星标）。
 * [online] 显示右下角在线点（带 2dp 底色描边）。
 */
@Composable
fun V4Avatar(
    name: String,
    modifier: Modifier = Modifier,
    size: Dp = 54.dp,
    colorIndex: Int = v4AvatarColorIndex(name),
    image: Painter? = null,
    online: Boolean = false,
    saved: Boolean = false,
) {
    val colors = V4Theme.colors
    Box(modifier = modifier.size(size)) {
        val circle = Modifier.size(size).clip(CircleShape)
        when {
            saved -> Box(circle.background(colors.accent), contentAlignment = Alignment.Center) {
                V4Icon(R.drawable.v4_ic_star, contentDescription = null, size = V4Tokens.Icon.Md, tint = Color.White)
            }
            image != null -> Image(image, contentDescription = null, modifier = circle, contentScale = ContentScale.Crop)
            else -> {
                val gradient = V4Tokens.AvatarGradients[colorIndex.mod(V4Tokens.AvatarGradients.size)]
                Box(circle.background(v4GradientBrush(gradient)), contentAlignment = Alignment.Center) {
                    Text(
                        v4AvatarInitials(name),
                        color = Color.White,
                        style = TextStyle(
                            fontFamily = V4FontFamily,
                            fontSize = v4AvatarFontSize(size.value).sp,
                            fontWeight = FontWeight.SemiBold,
                            letterSpacing = 0.3.sp,
                            textAlign = TextAlign.Center,
                            // 按字形裁掉上下留白，首字母在圆内视觉居中（原型 text-box: trim-both cap alphabetic）。
                            lineHeightStyle = LineHeightStyle(LineHeightStyle.Alignment.Center, LineHeightStyle.Trim.Both),
                        ),
                        maxLines = 1,
                    )
                }
            }
        }
        if (online) {
            val dot = v4AvatarOnlineDot(size.value).dp
            Box(
                Modifier
                    .align(Alignment.BottomEnd)
                    .padding(end = 1.dp, bottom = 1.dp)
                    .size(dot)
                    .background(colors.online, CircleShape)
                    .border(2.dp, colors.bg, CircleShape),
            )
        }
    }
}

/**
 * 未读角标（原型 `.badge`）：主色底白字；[muted] 为免打扰（灰色 `--badge-muted`）。
 * [small] 为 18dp 小角标（分段、底栏、分组胶囊里用）。
 */
@Composable
fun V4Badge(
    text: String,
    modifier: Modifier = Modifier,
    muted: Boolean = false,
    small: Boolean = false,
    outline: Color? = null,
) {
    val colors = V4Theme.colors
    val dimens = V4Theme.dimens
    val height = if (small) dimens.badgeSmall else dimens.badge
    val bg = if (muted) colors.badgeMuted else colors.accent
    Box(
        modifier = modifier
            .then(if (outline != null) Modifier.border(2.dp, outline, CircleShape).padding(2.dp) else Modifier)
            .height(height)
            .defaultMinSize(minWidth = height)
            .background(bg, CircleShape)
            .padding(horizontal = if (small) 5.dp else dimens.badgePadding),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            text,
            color = Color.White,
            style = (if (small) V4Theme.typography.badgeSmall else V4Theme.typography.badge).copy(
                fontFeatureSettings = "tnum",
                lineHeightStyle = LineHeightStyle(LineHeightStyle.Alignment.Center, LineHeightStyle.Trim.Both),
            ),
            maxLines = 1,
            modifier = Modifier.wrapContentSize(),
        )
    }
}

/** 角标数字显示：超过 [max] 显示 “max+”（原型会话列表大数用千分位，这里交给调用方格式化）。 */
fun v4BadgeText(count: Int, max: Int = 999): String = if (count > max) "$max+" else count.toString()
