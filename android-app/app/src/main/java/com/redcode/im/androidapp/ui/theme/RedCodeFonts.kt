package com.redcode.im.androidapp.ui.theme

import androidx.compose.material3.Typography
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily

/**
 * v4 全面改用系统字体（用户决定，2026-11-21）：不再随包嵌入任何第三方字体文件，
 * Material 排版与 v4 排版令牌（`ui.v4.V4FontFamily`）统一落在 [FontFamily.Default]。
 */
val RedCodeFontFamily: FontFamily = FontFamily.Default

private fun TextStyle.withFamily(family: FontFamily): TextStyle = copy(fontFamily = family)

internal fun Typography.withFontFamily(family: FontFamily): Typography =
    copy(
        displayLarge = displayLarge.withFamily(family),
        displayMedium = displayMedium.withFamily(family),
        displaySmall = displaySmall.withFamily(family),
        headlineLarge = headlineLarge.withFamily(family),
        headlineMedium = headlineMedium.withFamily(family),
        headlineSmall = headlineSmall.withFamily(family),
        titleLarge = titleLarge.withFamily(family),
        titleMedium = titleMedium.withFamily(family),
        titleSmall = titleSmall.withFamily(family),
        bodyLarge = bodyLarge.withFamily(family),
        bodyMedium = bodyMedium.withFamily(family),
        bodySmall = bodySmall.withFamily(family),
        labelLarge = labelLarge.withFamily(family),
        labelMedium = labelMedium.withFamily(family),
        labelSmall = labelSmall.withFamily(family),
    )
