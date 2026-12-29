package com.redcode.im.androidapp.ui.theme

import androidx.compose.material3.Typography
import androidx.compose.ui.text.font.FontFamily
import com.redcode.im.androidapp.ui.v4.V4FontFamily
import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Test

class RedCodeFontsTest {
    /** v4 全面使用系统字体：Material 排版与 v4 排版令牌都落在 FontFamily.Default。 */
    @Test
    fun materialAndV4TypographyUseSystemFont() {
        assertEquals(FontFamily.Default, RedCodeFontFamily)
        assertEquals(FontFamily.Default, V4FontFamily)
        val typography = Typography().withFontFamily(RedCodeFontFamily)
        listOf(
            typography.displayLarge,
            typography.headlineLarge,
            typography.titleMedium,
            typography.bodyMedium,
            typography.labelSmall,
        ).forEach { assertEquals(FontFamily.Default, it.fontFamily) }
    }

    /** 不再随包嵌入第三方字体：res/font 与 assets/fonts 均不存在，也没有 OPPO Sans 声明文案。 */
    @Test
    fun noBundledThirdPartyFontOrNotice() {
        assertFalse(File("src/main/res/font").exists())
        assertFalse(File("src/main/assets/fonts").exists())
        File("src/main/res").listFiles { f -> f.name.startsWith("values") }!!.forEach { dir ->
            val strings = File(dir, "strings.xml").takeIf { it.exists() }?.readText() ?: return@forEach
            assertFalse("${dir.name} 仍有 font_notice", strings.contains("name=\"font_notice\""))
            assertFalse("${dir.name} 仍提到 OPPO Sans", strings.contains("OPPO Sans"))
        }
    }
}
