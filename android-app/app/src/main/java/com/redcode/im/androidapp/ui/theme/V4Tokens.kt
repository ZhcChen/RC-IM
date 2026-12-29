// 由 ui-v4/scripts/gen-tokens.mjs 生成，勿手改。
// 来源：ui-v4/shared/tokens.css、ui-v4/shared/accents.js。
// 重新生成：node ui-v4/scripts/gen-tokens.mjs（校验：加 --check）。

package com.redcode.im.androidapp.ui.theme

import androidx.compose.runtime.Immutable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

/** UI v4 设计令牌；颜色为 sRGB ARGB，尺寸与 CSS px 一一对应（px → dp / sp）。 */
object V4Tokens {
    object FontSize {
        /** --fs-xs */
        val Xs: TextUnit = 12.sp
        /** --fs-sm */
        val Sm: TextUnit = 13.sp
        /** --fs-md */
        val Md: TextUnit = 15.sp
        /** --fs-lg */
        val Lg: TextUnit = 17.sp
        /** --fs-xl */
        val Xl: TextUnit = 20.sp
        /** --fs-xxl */
        val Xxl: TextUnit = 24.sp
    }

    object Radius {
        /** --r-sm */
        val Sm: Dp = 8.dp
        /** --r-md */
        val Md: Dp = 12.dp
        /** --r-lg */
        val Lg: Dp = 18.dp
        /** --r-bubble */
        val Bubble: Dp = 18.dp
        /** --r-full */
        val Full: Dp = 999.dp
    }

    object Motion {
        /** --dur */
        const val DurationMillis: Int = 180
        /** --ease：cubic-bezier(x1, y1, x2, y2) */
        val Easing: List<Float> = listOf(0.2f, 0.8f, 0.2f, 1.0f)
    }

    object Icon {
        val Xs: Dp = 16.dp
        val Sm: Dp = 20.dp
        val Md: Dp = 24.dp
        /** 线宽固定为屏幕尺寸，不随图标缩放 */
        val StrokeWidth: Dp = 1.7.dp
    }

    object Badge {
        val Size: Dp = 22.dp
        val PaddingHorizontal: Dp = 7.dp
    }

    /** 聊天壁纸：渐变色取 ThemeTokens.wallpaperA/B/C，纹样色取 wallpaperPattern。 */
    object Wallpaper {
        const val AngleDegrees: Float = 135.0f
        val Stops: List<Float> = listOf(0.0f, 0.45f, 1.0f)
        val PatternTile: Dp = 120.dp
        val PatternDots: List<PatternDot> = listOf(
            PatternDot(x = 0.12f, y = 0.18f, radius = 2.dp, fadeRadius = 3.dp),
            PatternDot(x = 0.62f, y = 0.42f, radius = 2.5.dp, fadeRadius = 3.5.dp),
            PatternDot(x = 0.38f, y = 0.78f, radius = 2.dp, fadeRadius = 3.dp),
            PatternDot(x = 0.86f, y = 0.88f, radius = 3.dp, fadeRadius = 4.dp),
        )
    }

    /** --font（CSS 字体回退顺序，仅作参考；原生端字体以各端主题为准） */
    val FontFamilyFallbacks: List<String> = listOf(
        "-apple-system",
        "BlinkMacSystemFont",
        "SF Pro Text",
        "Segoe UI",
        "Roboto",
        "PingFang SC",
        "Hiragino Sans GB",
        "Microsoft YaHei",
        "Helvetica Neue",
        "Arial",
        "sans-serif",
    )

    /** --av-1 … --av-7 */
    val AvatarGradients: List<Gradient> = listOf(
        Gradient(180.0f, listOf(Color(0xFFFF885E), Color(0xFFFF516A)), listOf(0.0f, 1.0f)),
        Gradient(180.0f, listOf(Color(0xFFFFCD6A), Color(0xFFFFA85C)), listOf(0.0f, 1.0f)),
        Gradient(180.0f, listOf(Color(0xFF82B1FF), Color(0xFF665FFF)), listOf(0.0f, 1.0f)),
        Gradient(180.0f, listOf(Color(0xFFA0DE7E), Color(0xFF54CB68)), listOf(0.0f, 1.0f)),
        Gradient(180.0f, listOf(Color(0xFF53EDD6), Color(0xFF28C9B7)), listOf(0.0f, 1.0f)),
        Gradient(180.0f, listOf(Color(0xFF72D5FD), Color(0xFF2A9EF1)), listOf(0.0f, 1.0f)),
        Gradient(180.0f, listOf(Color(0xFFE0A2F3), Color(0xFFD669ED)), listOf(0.0f, 1.0f)),
    )

    @Immutable
    data class Shadow(val offsetX: Dp, val offsetY: Dp, val blur: Dp, val spread: Dp, val color: Color)

    /** CSS linear-gradient：angleDegrees 与 CSS 相同（180 = 自上而下），stops 为 0–1。 */
    @Immutable
    data class Gradient(val angleDegrees: Float, val colors: List<Color>, val stops: List<Float>)

    @Immutable
    data class PatternDot(val x: Float, val y: Float, val radius: Dp, val fadeRadius: Dp)

    @Immutable
    data class ThemeTokens(
        /** --bg */
        val bg: Color,
        /** --bg-secondary */
        val bgSecondary: Color,
        /** --bg-elevated */
        val bgElevated: Color,
        /** --bg-hover */
        val bgHover: Color,
        /** --separator */
        val separator: Color,
        /** --text */
        val text: Color,
        /** --text-secondary */
        val textSecondary: Color,
        /** --text-tertiary */
        val textTertiary: Color,
        /** --icon */
        val icon: Color,
        /** --bubble-in */
        val bubbleIn: Color,
        /** --bubble-in-meta */
        val bubbleInMeta: Color,
        /** --bubble-shadow */
        val bubbleShadow: Shadow,
        /** --wallpaper-a */
        val wallpaperA: Color,
        /** --wallpaper-b */
        val wallpaperB: Color,
        /** --wallpaper-c */
        val wallpaperC: Color,
        /** --wallpaper-pattern */
        val wallpaperPattern: Color,
        /** --badge-muted */
        val badgeMuted: Color,
        /** --danger */
        val danger: Color,
        /** --online */
        val online: Color,
        /** --success */
        val success: Color,
        /** --shadow-pop */
        val shadowPop: Shadow,
        /** --overlay */
        val overlay: Color,
        /** --system-pill */
        val systemPill: Color,
        /** 群成员名字色 --name-1 … --name-7 */
        val nameColors: List<Color>,
    )

    @Immutable
    data class AccentColors(
        /** --accent */
        val accent: Color,
        /** --accent-strong */
        val accentStrong: Color,
        /** --accent-soft */
        val accentSoft: Color,
        /** --accent-text */
        val accentText: Color,
        /** --bubble-out */
        val bubbleOut: Color,
        /** --bubble-out-meta */
        val bubbleOutMeta: Color,
        /** --link */
        val link: Color,
        /** --bg-active */
        val bgActive: Color,
    )

    @Immutable
    data class Accent(val id: String, val name: String, val light: AccentColors, val dark: AccentColors)

    val Light: ThemeTokens = ThemeTokens(
        bg = Color(0xFFFFFFFF),
        bgSecondary = Color(0xFFF4F4F5),
        bgElevated = Color(0xFFFFFFFF),
        bgHover = Color(0xFFF4F4F5),
        separator = Color(0xFFE7E7E9),
        text = Color(0xFF000000),
        textSecondary = Color(0xFF707579),
        textTertiary = Color(0xFF8B959E),
        icon = Color(0xFF707579),
        bubbleIn = Color(0xFFFFFFFF),
        bubbleInMeta = Color(0xFF8B959E),
        bubbleShadow = Shadow(0.dp, 1.dp, 2.dp, 0.dp, Color(0x2610232F)),
        wallpaperA = Color(0xFFC5E1B2),
        wallpaperB = Color(0xFFE0D9A7),
        wallpaperC = Color(0xFF9ECBB7),
        wallpaperPattern = Color(0x17204828),
        badgeMuted = Color(0xFF939DA6),
        danger = Color(0xFFE53935),
        online = Color(0xFF2FC46B),
        success = Color(0xFF1E9A52),
        shadowPop = Shadow(0.dp, 6.dp, 24.dp, 0.dp, Color(0x29000000)),
        overlay = Color(0x59000000),
        systemPill = Color(0x6B4C634F),
        nameColors = listOf(Color(0xFFE5524B), Color(0xFFE58A1F), Color(0xFF6C5CE7), Color(0xFF3BA64F), Color(0xFF1FA69A), Color(0xFF2A8EE0), Color(0xFFC04FD6)),
    )

    val Dark: ThemeTokens = ThemeTokens(
        bg = Color(0xFF212121),
        bgSecondary = Color(0xFF181818),
        bgElevated = Color(0xFF2B2B2B),
        bgHover = Color(0xFF2C2C2C),
        separator = Color(0xFF0F0F0F),
        text = Color(0xFFFFFFFF),
        textSecondary = Color(0xFFAAAAAA),
        textTertiary = Color(0xFF6D6D6D),
        icon = Color(0xFFAAAAAA),
        bubbleIn = Color(0xFF212121),
        bubbleInMeta = Color(0xFF8A8A8A),
        bubbleShadow = Shadow(0.dp, 1.dp, 2.dp, 0.dp, Color(0x59000000)),
        wallpaperA = Color(0xFF1F3A2B),
        wallpaperB = Color(0xFF2D3A1F),
        wallpaperC = Color(0xFF173436),
        wallpaperPattern = Color(0x0AFFFFFF),
        badgeMuted = Color(0xFF5F5F5F),
        danger = Color(0xFFFF595A),
        online = Color(0xFF2FC46B),
        success = Color(0xFF4ADE80),
        shadowPop = Shadow(0.dp, 8.dp, 28.dp, 0.dp, Color(0x8C000000)),
        overlay = Color(0x8C000000),
        systemPill = Color(0x6B000000),
        nameColors = listOf(Color(0xFFFF8A80), Color(0xFFFFB74D), Color(0xFFB39DDB), Color(0xFF8BD38F), Color(0xFF64DCCF), Color(0xFF7CC4FF), Color(0xFFE3A0F0)),
    )

    val Accents: List<Accent> = listOf(
        Accent(
            id = "telegram",
            name = "天空蓝",
            light = AccentColors(
                accent = Color(0xFF3390EC),
                accentStrong = Color(0xFF2481CC),
                accentSoft = Color(0x1F3390EC),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFFE3FDD5),
                bubbleOutMeta = Color(0xFF459944),
                link = Color(0xFF3390EC),
                bgActive = Color(0x1F3390EC),
            ),
            dark = AccentColors(
                accent = Color(0xFF5AA7F2),
                accentStrong = Color(0xFF3D8FE0),
                accentSoft = Color(0x2E5AA7F2),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFF2B5278),
                bubbleOutMeta = Color(0x99FFFFFF),
                link = Color(0xFF7DBCF7),
                bgActive = Color(0x2E5AA7F2),
            ),
        ),
        Accent(
            id = "chatly",
            name = "湖水青",
            light = AccentColors(
                accent = Color(0xFF14B8A6),
                accentStrong = Color(0xFF0D9488),
                accentSoft = Color(0x2114B8A6),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFFD9F7F1),
                bubbleOutMeta = Color(0xFF0E9586),
                link = Color(0xFF0D9488),
                bgActive = Color(0x2114B8A6),
            ),
            dark = AccentColors(
                accent = Color(0xFF2DD4BF),
                accentStrong = Color(0xFF14B8A6),
                accentSoft = Color(0x292DD4BF),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFF0F766E),
                bubbleOutMeta = Color(0x9EFFFFFF),
                link = Color(0xFF5EEAD4),
                bgActive = Color(0x292DD4BF),
            ),
        ),
        Accent(
            id = "violet",
            name = "紫罗兰",
            light = AccentColors(
                accent = Color(0xFF8B5CF6),
                accentStrong = Color(0xFF7C3AED),
                accentSoft = Color(0x1F8B5CF6),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFFEFE7FF),
                bubbleOutMeta = Color(0xFF7C4DDB),
                link = Color(0xFF7C3AED),
                bgActive = Color(0x1F8B5CF6),
            ),
            dark = AccentColors(
                accent = Color(0xFFA78BFA),
                accentStrong = Color(0xFF8B5CF6),
                accentSoft = Color(0x2EA78BFA),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFF6D4BD1),
                bubbleOutMeta = Color(0x9EFFFFFF),
                link = Color(0xFFC4B5FD),
                bgActive = Color(0x2EA78BFA),
            ),
        ),
        Accent(
            id = "pink",
            name = "樱粉",
            light = AccentColors(
                accent = Color(0xFFEC4899),
                accentStrong = Color(0xFFDB2777),
                accentSoft = Color(0x1FEC4899),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFFFFE3F0),
                bubbleOutMeta = Color(0xFFD0367F),
                link = Color(0xFFDB2777),
                bgActive = Color(0x1FEC4899),
            ),
            dark = AccentColors(
                accent = Color(0xFFF472B6),
                accentStrong = Color(0xFFEC4899),
                accentSoft = Color(0x2EF472B6),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFFA3346F),
                bubbleOutMeta = Color(0x9EFFFFFF),
                link = Color(0xFFF9A8D4),
                bgActive = Color(0x2EF472B6),
            ),
        ),
        Accent(
            id = "orange",
            name = "暖橙",
            light = AccentColors(
                accent = Color(0xFFF2700C),
                accentStrong = Color(0xFFDC5F05),
                accentSoft = Color(0x1FF2700C),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFFFFEBD9),
                bubbleOutMeta = Color(0xFFCB650E),
                link = Color(0xFFDC5F05),
                bgActive = Color(0x1FF2700C),
            ),
            dark = AccentColors(
                accent = Color(0xFFFB923C),
                accentStrong = Color(0xFFF97316),
                accentSoft = Color(0x2EFB923C),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFF9A4A14),
                bubbleOutMeta = Color(0x9EFFFFFF),
                link = Color(0xFFFDBA74),
                bgActive = Color(0x2EFB923C),
            ),
        ),
        Accent(
            id = "green",
            name = "翠绿",
            light = AccentColors(
                accent = Color(0xFF16A34A),
                accentStrong = Color(0xFF15803D),
                accentSoft = Color(0x1F16A34A),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFFE0F7D8),
                bubbleOutMeta = Color(0xFF3A9538),
                link = Color(0xFF15803D),
                bgActive = Color(0x1F16A34A),
            ),
            dark = AccentColors(
                accent = Color(0xFF4ADE80),
                accentStrong = Color(0xFF22C55E),
                accentSoft = Color(0x2E4ADE80),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFF1F6B3A),
                bubbleOutMeta = Color(0x9EFFFFFF),
                link = Color(0xFF86EFAC),
                bgActive = Color(0x2E4ADE80),
            ),
        ),
        Accent(
            id = "indigo",
            name = "靛蓝",
            light = AccentColors(
                accent = Color(0xFF4F46E5),
                accentStrong = Color(0xFF4338CA),
                accentSoft = Color(0x1F4F46E5),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFFE5E6FF),
                bubbleOutMeta = Color(0xFF5A55D6),
                link = Color(0xFF4338CA),
                bgActive = Color(0x1F4F46E5),
            ),
            dark = AccentColors(
                accent = Color(0xFF818CF8),
                accentStrong = Color(0xFF6366F1),
                accentSoft = Color(0x2E818CF8),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFF4A46B8),
                bubbleOutMeta = Color(0x9EFFFFFF),
                link = Color(0xFFA5B4FC),
                bgActive = Color(0x2E818CF8),
            ),
        ),
        Accent(
            id = "rose",
            name = "胭红",
            light = AccentColors(
                accent = Color(0xFFE11D48),
                accentStrong = Color(0xFFBE123C),
                accentSoft = Color(0x1FE11D48),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFFFFE3E8),
                bubbleOutMeta = Color(0xFFC43A55),
                link = Color(0xFFBE123C),
                bgActive = Color(0x1FE11D48),
            ),
            dark = AccentColors(
                accent = Color(0xFFFB7185),
                accentStrong = Color(0xFFF43F5E),
                accentSoft = Color(0x2EFB7185),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFF9B2340),
                bubbleOutMeta = Color(0x9EFFFFFF),
                link = Color(0xFFFDA4AF),
                bgActive = Color(0x2EFB7185),
            ),
        ),
        Accent(
            id = "graphite",
            name = "石墨",
            light = AccentColors(
                accent = Color(0xFF4B5563),
                accentStrong = Color(0xFF374151),
                accentSoft = Color(0x1F4B5563),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFFE9EBEF),
                bubbleOutMeta = Color(0xFF6B7280),
                link = Color(0xFF374151),
                bgActive = Color(0x1F4B5563),
            ),
            dark = AccentColors(
                accent = Color(0xFF9CA3AF),
                accentStrong = Color(0xFF6B7280),
                accentSoft = Color(0x2E9CA3AF),
                accentText = Color(0xFFFFFFFF),
                bubbleOut = Color(0xFF4B5563),
                bubbleOutMeta = Color(0x9EFFFFFF),
                link = Color(0xFFD1D5DB),
                bgActive = Color(0x2E9CA3AF),
            ),
        ),
    )

    fun accent(id: String): Accent = Accents.firstOrNull { it.id == id } ?: Accents.first()
}
