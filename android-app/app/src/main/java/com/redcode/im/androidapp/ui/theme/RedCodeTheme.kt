package com.redcode.im.androidapp.ui.theme

import androidx.compose.material3.ColorScheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Shapes
import androidx.compose.material3.Typography
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.Composable
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

/**
 * 品牌主色 / 动作色 / 强调色：原稿青色 #00C2B3，与 Flutter 桌面端 ui-v3（redcode_v3_palette.dart）一致。
 * 其上白字对比度约 2.2:1，是对原稿的有意遵循；纯文字动作改用 [RedCodePrimaryStrong]。
 */
val RedCodePrimary = Color(0xFF00C2B3)

/** 纯文字动作（链接、文字按钮、强调文字）用深青，对白底 >= 4.5:1；对应 Flutter textAction。 */
val RedCodePrimaryStrong = Color(0xFF00554E)

/** 数量角标 / 状态红点底色：默认品牌青 + 白字；如需改红色只改此令牌（Flutter 浅色主题同为 #00C2B3）。 */
val RedCodeBadge = Color(0xFF00C2B3)
val RedCodeOnBadge = Color.White
val RedCodePrimaryStrongLighter = Color(0xFF2A9482)
val RedCodePrimarySoft = Color(0xFFE5F9F7)
val RedCodeBackground = Color(0xFFF3F3F5)
val RedCodeSurface = Color(0xFFFFFFFF)
val RedCodeSurfaceSoft = Color(0xFFF2F5F5)
val RedCodeSurfaceMuted = Color(0xFFE5ECEB)
val RedCodeFieldSurface = Color(0xFFE9EAED)
val RedCodeFieldSurfaceFocused = Color(0xFFE2E7EF)
val RedCodeSearchSurface = RedCodeFieldSurface
val RedCodeTextPrimary = Color(0xFF011627)
val RedCodeTextSecondary = Color(0xFF707991)
val RedCodeTextFaint = Color(0xFF9B9BB0)
val RedCodeDivider = Color(0x0D162339)
val RedCodeDanger = Color(0xFFF6695E)
val RedCodeV3AuthAction = RedCodePrimary
val RedCodeV3AuthField = Color(0xFFF2F5F5)
val RedCodeV3AuthFieldFocused = Color(0xFFE5F3EF)
val RedCodeV3NavigationSelected = RedCodePrimary
val RedCodeV3OutgoingBubble = RedCodePrimary
/** 己方气泡内引用块底：比 #00C2B3 气泡深一档的青，白字对比度约 5.3:1。 */
val RedCodeV3OutgoingQuote = Color(0xFF00796F)
val RedCodeV3SearchSurface = Color(0xFFF2F2F3)
val RedCodeV3SearchContent = Color(0xFF586675)
val RedCodeV3ComposerAction = RedCodePrimary
val RedCodeV3ComposerSelected = Color(0xFFE2F1ED)
val RedCodeV3ComposerField = Color(0xFFF2F5F5)
val RedCodeV3ComposerFieldFocused = Color(0xFFE5F3EF)
val RedCodeV3ComposerPlaceholder = Color(0xFF586675)
val RedCodeV3ChatCanvas = Color(0xFFF8FCFD)

private val RedCodeColorScheme: ColorScheme =
    lightColorScheme(
        primary = RedCodePrimary,
        onPrimary = Color.White,
        primaryContainer = RedCodePrimarySoft,
        onPrimaryContainer = RedCodePrimaryStrong,
        secondary = RedCodeTextSecondary,
        onSecondary = Color.White,
        secondaryContainer = RedCodeSurfaceSoft,
        onSecondaryContainer = RedCodeTextPrimary,
        background = RedCodeBackground,
        onBackground = RedCodeTextPrimary,
        surface = RedCodeSurface,
        onSurface = RedCodeTextPrimary,
        surfaceVariant = RedCodeSurfaceSoft,
        onSurfaceVariant = RedCodeTextSecondary,
        outline = RedCodeSurfaceMuted,
        outlineVariant = RedCodeDivider,
        error = RedCodeDanger,
        onError = Color.White,
        errorContainer = Color(0xFFFFE8E6),
        onErrorContainer = Color(0xFF8E201A),
    )

private val RedCodeTypography =
    Typography(
        headlineLarge = TextStyle(fontSize = 28.sp, lineHeight = 36.sp, fontWeight = FontWeight.Bold),
        headlineMedium = TextStyle(fontSize = 22.sp, lineHeight = 30.sp, fontWeight = FontWeight.Bold),
        headlineSmall = TextStyle(fontSize = 18.sp, lineHeight = 26.sp, fontWeight = FontWeight.SemiBold),
        titleLarge = TextStyle(fontSize = 18.sp, lineHeight = 26.sp, fontWeight = FontWeight.SemiBold),
        titleMedium = TextStyle(fontSize = 16.sp, lineHeight = 24.sp, fontWeight = FontWeight.SemiBold),
        titleSmall = TextStyle(fontSize = 14.sp, lineHeight = 20.sp, fontWeight = FontWeight.SemiBold),
        bodyLarge = TextStyle(fontSize = 16.sp, lineHeight = 24.sp),
        bodyMedium = TextStyle(fontSize = 14.sp, lineHeight = 22.sp),
        bodySmall = TextStyle(fontSize = 12.sp, lineHeight = 18.sp),
        labelLarge = TextStyle(fontSize = 16.sp, lineHeight = 22.sp, fontWeight = FontWeight.SemiBold),
        labelMedium = TextStyle(fontSize = 14.sp, lineHeight = 20.sp, fontWeight = FontWeight.Medium),
        labelSmall = TextStyle(fontSize = 12.sp, lineHeight = 18.sp, fontWeight = FontWeight.Medium),
    ).withFontFamily(RedCodeFontFamily)

private val RedCodeCompactTypography = RedCodeTypography.copy(
    headlineLarge = RedCodeTypography.headlineLarge.copy(fontSize = 24.sp, lineHeight = 32.sp),
    headlineMedium = RedCodeTypography.headlineMedium.copy(fontSize = 19.sp, lineHeight = 26.sp),
    headlineSmall = RedCodeTypography.headlineSmall.copy(fontSize = 16.sp, lineHeight = 22.sp),
    titleLarge = RedCodeTypography.titleLarge.copy(fontSize = 16.sp, lineHeight = 22.sp),
    titleMedium = RedCodeTypography.titleMedium.copy(fontSize = 14.sp, lineHeight = 20.sp),
    titleSmall = RedCodeTypography.titleSmall.copy(fontSize = 13.sp, lineHeight = 18.sp),
    bodyLarge = RedCodeTypography.bodyLarge.copy(fontSize = 14.sp, lineHeight = 20.sp),
    bodyMedium = RedCodeTypography.bodyMedium.copy(fontSize = 13.sp, lineHeight = 20.sp),
    labelLarge = RedCodeTypography.labelLarge.copy(fontSize = 14.sp, lineHeight = 20.sp),
    labelMedium = RedCodeTypography.labelMedium.copy(fontSize = 13.sp, lineHeight = 18.sp),
    labelSmall = RedCodeTypography.labelSmall.copy(fontSize = 11.sp, lineHeight = 16.sp),
)

private fun redCodeShapes() =
    Shapes(
        extraSmall = androidx.compose.foundation.shape.RoundedCornerShape(8.dp),
        small = androidx.compose.foundation.shape.RoundedCornerShape(14.dp),
        medium = androidx.compose.foundation.shape.RoundedCornerShape(18.dp),
        large = androidx.compose.foundation.shape.RoundedCornerShape(22.dp),
        extraLarge = androidx.compose.foundation.shape.RoundedCornerShape(22.dp),
    )

@Immutable
data class RedCodeSpacing(
    val xxs: Dp = 4.dp,
    val xs: Dp = 8.dp,
    val sm: Dp = 12.dp,
    val md: Dp = 16.dp,
    val lg: Dp = 20.dp,
    val xl: Dp = 24.dp,
)

@Immutable
data class RedCodeSizing(
    val authHorizontalPadding: Dp = 32.dp,
    val authLoginHeroHeight: Dp = 286.dp,
    val authRegisterHeroHeight: Dp = 224.dp,
    val authHeroBottomGap: Dp = 30.dp,
    val authBrandIcon: Dp = 32.dp,
    val authFieldVerticalPadding: Dp = 16.dp,
    val authFieldMinHeight: Dp = 56.dp,
    val composerHeight: Dp = 40.dp,
    val toolbarSearchHeight: Dp = 48.dp,
    val fieldHeight: Dp = 48.dp,
    val iconTouchTarget: Dp = 48.dp,
    val composerTouchTarget: Dp = 48.dp,
    val navigationIcon: Dp = 26.dp,
    val conversationHeight: Dp = 76.dp,
    val conversationAvatar: Dp = 48.dp,
    val conversationPadding: Dp = 12.dp,
    val navigationHeight: Dp = 70.dp,
    val composerVerticalPadding: Dp = 6.dp,
    val toolbarIcon: Dp = 28.dp,
    val composerIcon: Dp = 22.dp,
    val navigationSurfaceWidth: Dp = 46.dp,
    val navigationSurfaceHeight: Dp = 40.dp,
)

@Immutable
data class RedCodeMotion(
    val feedbackMillis: Int = 140,
    val pageMillis: Int = 220,
    val messageMillis: Int = 280,
)

private val LocalRedCodeSpacing = staticCompositionLocalOf { RedCodeSpacing() }
private val LocalRedCodeSizing = staticCompositionLocalOf { RedCodeSizing() }
private val LocalRedCodeMotion = staticCompositionLocalOf { RedCodeMotion() }

object RedCodeThemeTokens {
    val spacing: RedCodeSpacing
        @Composable get() = LocalRedCodeSpacing.current
    val sizing: RedCodeSizing
        @Composable get() = LocalRedCodeSizing.current
    val motion: RedCodeMotion
        @Composable get() = LocalRedCodeMotion.current
    // Compatibility accessors for existing components; dp/sp conversion belongs to the platform.
    val visualScale: Float
        @Composable get() = 1f
    @Composable fun visualDp(value: Dp): Dp = value
    @Composable fun visualSp(value: TextUnit): TextUnit = value
}

@Composable
fun RedCodeTheme(content: @Composable () -> Unit) {
    val narrow = LocalConfiguration.current.screenWidthDp in 1 until 360
    CompositionLocalProvider(
        LocalRedCodeSpacing provides if (narrow) RedCodeSpacing(sm = 10.dp, md = 14.dp, lg = 18.dp, xl = 20.dp) else RedCodeSpacing(),
        LocalRedCodeSizing provides if (narrow) RedCodeSizing(
            authHorizontalPadding = 24.dp,
            authLoginHeroHeight = 248.dp,
            authRegisterHeroHeight = 208.dp,
            authHeroBottomGap = 24.dp,
            authBrandIcon = 28.dp,
            authFieldVerticalPadding = 8.dp,
            authFieldMinHeight = 48.dp,
            conversationHeight = 64.dp,
            conversationAvatar = 40.dp,
            conversationPadding = 8.dp,
            navigationHeight = 60.dp,
            composerVerticalPadding = 4.dp,
            navigationIcon = 23.dp,
            toolbarIcon = 24.dp,
            composerIcon = 20.dp,
            navigationSurfaceWidth = 40.dp,
            navigationSurfaceHeight = 36.dp,
        ) else RedCodeSizing(),
        LocalRedCodeMotion provides RedCodeMotion(),
    ) {
        MaterialTheme(
            colorScheme = RedCodeColorScheme,
            typography = if (narrow) RedCodeCompactTypography else RedCodeTypography,
            shapes = redCodeShapes(),
            content = content,
        )
    }
}
