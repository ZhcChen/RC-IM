package com.redcode.im.androidapp.ui.v4

import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.Easing
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.ColorScheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.ReadOnlyComposable
import androidx.compose.runtime.remember
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.redcode.im.androidapp.ui.theme.V4Tokens

/**
 * v4 颜色：浅/深色语义色取 [V4Tokens.Light]/[V4Tokens.Dark]，主色派生取 [V4Tokens.Accents]。
 * 末尾一组“派生”是原型 `mobile/app.css`、`mobile/kit.css` 里写死或用 color-mix 求出的值，令牌文件未覆盖，
 * 集中放这里，组件不再各自写色值。
 */
@Immutable
data class V4Colors(
    val isDark: Boolean,
    val accentId: String,
    val bg: Color,
    val bgSecondary: Color,
    val bgElevated: Color,
    val bgHover: Color,
    val separator: Color,
    val text: Color,
    val textSecondary: Color,
    val textTertiary: Color,
    val icon: Color,
    val bubbleIn: Color,
    val bubbleInMeta: Color,
    val bubbleShadow: V4Tokens.Shadow,
    val badgeMuted: Color,
    val danger: Color,
    val online: Color,
    val success: Color,
    val shadowPop: V4Tokens.Shadow,
    val overlay: Color,
    val systemPill: Color,
    val nameColors: List<Color>,
    val wallpaperA: Color,
    val wallpaperB: Color,
    val wallpaperC: Color,
    val wallpaperPattern: Color,
    val accent: Color,
    val accentStrong: Color,
    val accentSoft: Color,
    val accentText: Color,
    val bubbleOut: Color,
    val bubbleOutMeta: Color,
    val link: Color,
    val bgActive: Color,
    /** `.grouped`：设置 / 资料类页面底色（深色为纯黑）。 */
    val groupedBackground: Color,
    /** `.section`：分组卡片底色（深色 #1c1c1e）。 */
    val sectionBackground: Color,
    /** `.search` / `.kseg` 轨道底色（深色 #2c2c2e）。 */
    val controlTrack: Color,
    /** `.kseg button.on` 胶囊滑块底色（深色 #3a3a3c）。 */
    val segmentThumb: Color,
    /** `.gbtn.glass` 顶栏圆钮：实底上浅灰填充（text 6% / 深色 10%）。 */
    val roundButtonFill: Color,
    /** `.kalert-actions button` 次要按钮底（text 7%）。 */
    val neutralFill: Color,
    /** `.kempty.error .kempty-ic` 等危险浅底（danger 12%）。 */
    val dangerSoft: Color,
    /** `.glass` 半透明底（bg 80% / 深色 #2a2a2a 78%）。 */
    val glassTint: Color,
    /** 低版本（API < 31，无实时模糊）用的近不透明底。 */
    val glassTintOpaque: Color,
    val glassBorder: Color,
    val glassHighlight: Color,
    val glassShadow: V4Tokens.Shadow,
) {
    /** 头像七色渐变（与主题无关）。 */
    val avatarGradients: List<V4Tokens.Gradient> get() = V4Tokens.AvatarGradients
}

/** 设置行彩色图标块颜色（原型 `.ic.red` … `.ic.gray`，iOS 系统色，不随主题变化）。 */
enum class V4IconTint(val color: Color) {
    Red(Color(0xFFFF3B30)),
    Orange(Color(0xFFFF9500)),
    Yellow(Color(0xFFFFCC00)),
    Green(Color(0xFF34C759)),
    Teal(Color(0xFF30B0C7)),
    Blue(Color(0xFF007AFF)),
    Indigo(Color(0xFF5856D6)),
    Purple(Color(0xFFAF52DE)),
    Gray(Color(0xFF8E8E93)),
}

/** 按主题与主色求 v4 颜色（纯函数，便于单测）。 */
fun v4Colors(dark: Boolean, accentId: String): V4Colors {
    val theme = if (dark) V4Tokens.Dark else V4Tokens.Light
    val accentToken = V4Accents.accent(accentId)
    val accent = if (dark) accentToken.dark else accentToken.light
    return V4Colors(
        isDark = dark,
        accentId = accentToken.id,
        bg = theme.bg,
        bgSecondary = theme.bgSecondary,
        bgElevated = theme.bgElevated,
        bgHover = theme.bgHover,
        separator = theme.separator,
        text = theme.text,
        textSecondary = theme.textSecondary,
        textTertiary = theme.textTertiary,
        icon = theme.icon,
        bubbleIn = theme.bubbleIn,
        bubbleInMeta = theme.bubbleInMeta,
        bubbleShadow = theme.bubbleShadow,
        badgeMuted = theme.badgeMuted,
        danger = theme.danger,
        online = theme.online,
        success = theme.success,
        shadowPop = theme.shadowPop,
        overlay = theme.overlay,
        systemPill = theme.systemPill,
        nameColors = theme.nameColors,
        wallpaperA = theme.wallpaperA,
        wallpaperB = theme.wallpaperB,
        wallpaperC = theme.wallpaperC,
        wallpaperPattern = theme.wallpaperPattern,
        accent = accent.accent,
        accentStrong = accent.accentStrong,
        accentSoft = accent.accentSoft,
        accentText = accent.accentText,
        bubbleOut = accent.bubbleOut,
        bubbleOutMeta = accent.bubbleOutMeta,
        link = accent.link,
        bgActive = accent.bgActive,
        groupedBackground = if (dark) Color.Black else theme.bgSecondary,
        sectionBackground = if (dark) Color(0xFF1C1C1E) else theme.bg,
        controlTrack = if (dark) Color(0xFF2C2C2E) else theme.bgSecondary,
        segmentThumb = if (dark) Color(0xFF3A3A3C) else theme.bg,
        roundButtonFill = theme.text.copy(alpha = if (dark) 0.10f else 0.06f),
        neutralFill = theme.text.copy(alpha = 0.07f),
        dangerSoft = theme.danger.copy(alpha = 0.12f),
        glassTint = if (dark) Color(0xFF2A2A2A).copy(alpha = 0.78f) else theme.bg.copy(alpha = 0.80f),
        glassTintOpaque = if (dark) Color(0xFF2A2A2A).copy(alpha = 0.96f) else theme.bg.copy(alpha = 0.96f),
        glassBorder = Color.White.copy(alpha = if (dark) 0.10f else 0.55f),
        glassHighlight = Color.White.copy(alpha = if (dark) 0.08f else 0.70f),
        glassShadow = V4Tokens.Shadow(0.dp, 10.dp, 30.dp, 0.dp, Color.Black.copy(alpha = if (dark) 0.50f else 0.12f)),
    )
}

/** v4 文字样式：界面文字取令牌字号；[message] 随字号档位缩放。 */
@Immutable
data class V4Typography(
    val fontScale: V4FontScale,
    val xs: TextStyle,
    val sm: TextStyle,
    val md: TextStyle,
    val lg: TextStyle,
    val xl: TextStyle,
    val xxl: TextStyle,
    /** 顶栏标题：fs-lg 600。 */
    val title: TextStyle,
    /** 顶栏副标题：fs-sm。 */
    val subtitle: TextStyle,
    /** 分组标题：fs-sm 大写。 */
    val sectionTitle: TextStyle,
    /** 底栏标签：10px 600。 */
    val tabLabel: TextStyle,
    /** 角标数字：fs-sm 600（小角标 11px）。 */
    val badge: TextStyle,
    val badgeSmall: TextStyle,
    /** 按钮：fs-md 600。 */
    val button: TextStyle,
    /** 聊天正文：随字号档位（13/15/17/19sp）。 */
    val message: TextStyle,
    /** 气泡时间 / 状态：固定 fs-xs，不随档位同比缩小。 */
    val messageMeta: TextStyle,
)

/** 原生端字体：令牌字体回退列表里 Android 对应的是 Roboto（系统默认字体）。 */
val V4FontFamily: FontFamily = FontFamily.Default

/** CSS `line-height: normal` 在原型字体下约 1.2–1.3；原生端统一按 1.33 取整到 sp。 */
internal fun v4LineHeightSp(fontSp: Float): Float = Math.round(fontSp * 1.33f).toFloat()

/**
 * 011 T050 窄屏紧凑档：可用窗口宽度 < 360dp 时整体换一套离散尺寸（字号、行高、图标块、留白、顶栏），
 * 与旧主题 `RedCodeTheme` 同一阈值；不按像素分辨率分档，也不改系统 density / 全局缩放。
 * 触控槽（顶栏圆钮 44dp、按钮 44dp、底栏项 48dp）不缩，只缩可见形状。
 */
fun v4IsCompactWidth(screenWidthDp: Int): Boolean = screenWidthDp in 1 until 360

fun v4Typography(
    fontScale: V4FontScale = V4FontScale.Default,
    compact: Boolean = false,
): V4Typography {
    fun style(size: Float, weight: FontWeight = FontWeight.Normal) =
        TextStyle(fontFamily = V4FontFamily, fontSize = size.sp, lineHeight = v4LineHeightSp(size).sp, fontWeight = weight)
    val fs = V4Tokens.FontSize
    // 紧凑档：界面字号各降 1sp（xxl 降 2sp）；聊天正文在用户字号档位上降 1sp；气泡时间不再缩，保持可读。
    val step = if (compact) 1f else 0f
    val messageSp = fontScale.messageSp.toFloat() - step
    return V4Typography(
        fontScale = fontScale,
        xs = style(fs.Xs.value - step),
        sm = style(fs.Sm.value - step),
        md = style(fs.Md.value - step),
        lg = style(fs.Lg.value - step),
        xl = style(fs.Xl.value - step),
        xxl = style(fs.Xxl.value - 2 * step),
        title = style(fs.Lg.value - step, FontWeight.SemiBold),
        subtitle = style(fs.Sm.value - step),
        sectionTitle = style(fs.Sm.value - step),
        tabLabel = style(10f, FontWeight.SemiBold),
        badge = style(fs.Sm.value - step, FontWeight.SemiBold),
        badgeSmall = style(11f, FontWeight.SemiBold),
        button = style(fs.Md.value - step, FontWeight.SemiBold),
        message = TextStyle(
            fontFamily = V4FontFamily,
            fontSize = messageSp.sp,
            lineHeight = Math.round(messageSp * 1.35f).toFloat().sp,
        ),
        messageMeta = style(fs.Xs.value),
    )
}

@Immutable
data class V4Shapes(
    val sm: Shape = RoundedCornerShape(V4Tokens.Radius.Sm),
    val md: Shape = RoundedCornerShape(V4Tokens.Radius.Md),
    val lg: Shape = RoundedCornerShape(V4Tokens.Radius.Lg),
    val bubble: Shape = RoundedCornerShape(V4Tokens.Radius.Bubble),
    val full: Shape = CircleShape,
    /** 底部弹层组：20px。 */
    val sheet: Shape = RoundedCornerShape(20.dp),
    /** 底部面板顶部圆角：22px。 */
    val sheetTop: Shape = RoundedCornerShape(topStart = 22.dp, topEnd = 22.dp),
)

/** v4 固定尺寸（原型 CSS px → dp）。触控区与可见形状分开定义，见紧凑布局经验文档。 */
@Immutable
data class V4Dimens(
    val topBarHeight: Dp = 56.dp,
    val topBarPadding: Dp = 12.dp,
    val roundButton: Dp = 36.dp,
    val roundButtonIcon: Dp = 22.dp,
    /** 顶栏圆钮触控槽：可见 36dp，触控 44dp（两侧各 4dp 不可见边距）。 */
    val roundButtonTouch: Dp = 44.dp,
    val iconXs: Dp = V4Tokens.Icon.Xs,
    val iconSm: Dp = V4Tokens.Icon.Sm,
    val iconMd: Dp = V4Tokens.Icon.Md,
    val badge: Dp = V4Tokens.Badge.Size,
    val badgePadding: Dp = V4Tokens.Badge.PaddingHorizontal,
    val badgeSmall: Dp = 18.dp,
    val cellMinHeight: Dp = 46.dp,
    val cellPadding: Dp = 14.dp,
    val cellGap: Dp = 12.dp,
    val iconBlock: Dp = 30.dp,
    val iconBlockRadius: Dp = 8.dp,
    val sectionMargin: Dp = 16.dp,
    val sectionSpacing: Dp = 14.dp,
    /** 带图标块的行分隔线从 56dp 开始（14 + 30 + 12）。 */
    val separatorInsetWithIcon: Dp = 56.dp,
    val bottomBarHeight: Dp = 56.dp,
    val bottomBarInset: Dp = 21.dp,
    /** 悬浮底栏左右固定间距（远大于搜索框两侧的 16dp，各项宽度随之变窄；对照 Telegram）。 */
    val bottomBarSideInset: Dp = 40.dp,
    val bottomBarItemHeight: Dp = 48.dp,
    val switchWidth: Dp = 51.dp,
    val switchHeight: Dp = 31.dp,
    val switchThumb: Dp = 27.dp,
    val searchHeight: Dp = 36.dp,
    val searchRadius: Dp = 10.dp,
    val segmentItemHeight: Dp = 34.dp,
    val segmentPadding: Dp = 3.dp,
    val buttonHeight: Dp = 44.dp,
    val buttonLargeHeight: Dp = 50.dp,
    val glassBlur: Dp = 24.dp,
) {
    companion object {
        /** 011 T050 窄屏紧凑档（见 [v4IsCompactWidth]）：可见形状与留白收紧，触控槽不变。 */
        val Compact: V4Dimens =
            V4Dimens(
                topBarHeight = 52.dp,
                topBarPadding = 10.dp,
                roundButton = 34.dp,
                roundButtonIcon = 20.dp,
                cellMinHeight = 44.dp,
                cellPadding = 12.dp,
                cellGap = 10.dp,
                iconBlock = 28.dp,
                iconBlockRadius = 7.dp,
                sectionMargin = 12.dp,
                sectionSpacing = 12.dp,
                separatorInsetWithIcon = 50.dp,
                bottomBarHeight = 52.dp,
                bottomBarInset = 21.dp,
                searchHeight = 34.dp,
                segmentItemHeight = 32.dp,
            )
    }
}

/** 动效令牌：基础时长与缓动来自 [V4Tokens.Motion]，其余取原型各组件的过渡参数。 */
@Immutable
data class V4Motion(
    val durationMillis: Int = V4Tokens.Motion.DurationMillis,
    val easing: Easing = V4Tokens.Motion.Easing.let { CubicBezierEasing(it[0], it[1], it[2], it[3]) },
    /** 分段滑块：340ms cubic-bezier(0.34, 1.32, 0.64, 1)（带轻微回弹）。 */
    val sliderMillis: Int = 340,
    val sliderEasing: Easing = CubicBezierEasing(0.34f, 1.32f, 0.64f, 1f),
    /** 底栏选中底色淡入 220ms，放大 260ms 回弹。 */
    val tabFadeMillis: Int = 220,
    val tabScaleMillis: Int = 260,
    val tabScaleEasing: Easing = CubicBezierEasing(0.34f, 1.4f, 0.64f, 1f),
    /** 底部弹层进场 260ms cubic-bezier(0.2, 0.9, 0.3, 1)，退场 260ms cubic-bezier(0.4, 0, 0.6, 1)。 */
    val sheetInMillis: Int = 260,
    val sheetInEasing: Easing = CubicBezierEasing(0.2f, 0.9f, 0.3f, 1f),
    val sheetOutMillis: Int = 260,
    val sheetOutEasing: Easing = CubicBezierEasing(0.4f, 0f, 0.6f, 1f),
    val toastMillis: Long = 1700,
)

internal val LocalV4Colors = staticCompositionLocalOf { v4Colors(dark = false, accentId = V4Accents.DEFAULT_ID) }
internal val LocalV4Typography = staticCompositionLocalOf { v4Typography() }
internal val LocalV4Shapes = staticCompositionLocalOf { V4Shapes() }
internal val LocalV4Dimens = staticCompositionLocalOf { V4Dimens() }
internal val LocalV4Motion = staticCompositionLocalOf { V4Motion() }
internal val LocalV4Appearance = staticCompositionLocalOf { V4Appearance.Default }

/** 访问当前 v4 主题：`V4Theme.colors.accent`、`V4Theme.typography.title` 等。 */
object V4Theme {
    val colors: V4Colors
        @Composable @ReadOnlyComposable get() = LocalV4Colors.current
    val typography: V4Typography
        @Composable @ReadOnlyComposable get() = LocalV4Typography.current
    val shapes: V4Shapes
        @Composable @ReadOnlyComposable get() = LocalV4Shapes.current
    val dimens: V4Dimens
        @Composable @ReadOnlyComposable get() = LocalV4Dimens.current
    val motion: V4Motion
        @Composable @ReadOnlyComposable get() = LocalV4Motion.current
    val appearance: V4Appearance
        @Composable @ReadOnlyComposable get() = LocalV4Appearance.current
}

internal fun v4MaterialColorScheme(c: V4Colors): ColorScheme {
    val base = if (c.isDark) darkColorScheme() else lightColorScheme()
    return base.copy(
        primary = c.accent,
        onPrimary = c.accentText,
        primaryContainer = c.accentSoft,
        onPrimaryContainer = c.accent,
        background = c.bg,
        onBackground = c.text,
        surface = c.bg,
        onSurface = c.text,
        surfaceVariant = c.bgSecondary,
        onSurfaceVariant = c.textSecondary,
        outline = c.separator,
        outlineVariant = c.separator,
        error = c.danger,
        onError = Color.White,
        scrim = c.overlay,
    )
}

/**
 * v4 主题入口。现有页面继续用 RedCodeTheme；v4 页面（或预览页）包一层 V4Theme 即可。
 * 内部同时提供一份由 v4 颜色映射的 MaterialTheme，保证 Material 组件（文本选择、波纹等）跟随主色。
 */
@Composable
fun V4Theme(
    appearance: V4Appearance = V4Appearance.Default,
    darkTheme: Boolean = appearance.themeMode.isDark(isSystemInDarkTheme()),
    content: @Composable () -> Unit,
) {
    val normalized = appearance.normalized()
    val colors = remember(darkTheme, normalized.accentId) { v4Colors(darkTheme, normalized.accentId) }
    val compact = v4IsCompactWidth(androidx.compose.ui.platform.LocalConfiguration.current.screenWidthDp)
    val typography = remember(normalized.fontScale, compact) { v4Typography(normalized.fontScale, compact) }
    CompositionLocalProvider(
        LocalV4Colors provides colors,
        LocalV4Typography provides typography,
        LocalV4Shapes provides V4Shapes(),
        LocalV4Dimens provides if (compact) V4Dimens.Compact else V4Dimens(),
        LocalV4Motion provides V4Motion(),
        LocalV4Appearance provides normalized,
    ) {
        MaterialTheme(colorScheme = v4MaterialColorScheme(colors), content = content)
    }
}
