package com.redcode.im.androidapp.ui.brand

import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 品牌 Logo 引用防回归：应用内只能通过 [BrandAssets] / [BrandLogo] 取品牌资源，
 * 换 Logo（或为某个客户单独部署）时只需重新生成资源，不会漏掉散落在页面里的硬编码引用。
 * 换 Logo 流程见 docs/reference/operations/brand-assets.md。
 */
class BrandAssetUsageTest {
    private val sourceRoot = File("src/main/java")
    private val resRoot = File("src/main/res")
    private val entryFile = File(sourceRoot, "com/redcode/im/androidapp/ui/brand/BrandLogo.kt")

    /** 品牌资源名：只允许在统一入口（BrandLogo.kt）里出现。 */
    private val brandResourceRefs = listOf(
        Regex("""R\.drawable\.brand_logo\b"""),
        Regex("""R\.drawable\.ic_stat_brand\b"""),
        Regex("""R\.drawable\.ic_launcher_\w+"""),
        Regex("""R\.mipmap\.ic_launcher\w*"""),
    )

    /** 已退役的旧品牌资源 / 旧 Logo 组件：任何地方都不允许再出现。 */
    private val retiredNames = listOf("ic_brand_logo", "ic_stat_redcode", "V4SysLogo", "redcode-app-logo")

    private fun kotlinSources(): List<File> = sourceRoot.walkTopDown().filter { it.isFile && it.extension == "kt" }.toList()

    @Test
    fun brandResourcesAreOnlyReferencedFromTheBrandEntry() {
        assertTrue("统一入口缺失：${entryFile.path}", entryFile.exists())
        val offenders = kotlinSources()
            .filter { it.canonicalPath != entryFile.canonicalPath }
            .flatMap { file ->
                val text = file.readText()
                brandResourceRefs.mapNotNull { regex -> regex.find(text)?.let { "${file.path}: ${it.value}" } }
            }
        assertEquals("品牌资源只能经 BrandAssets / BrandLogo 引用：\n" + offenders.joinToString("\n"), emptyList<String>(), offenders)
    }

    @Test
    fun brandLogoDrawableIsOnlyReferencedFromLauncherDefinitions() {
        // 资源 XML 里只有自适应图标定义可以引用前景 / 单色层；应用内 Logo（brand_logo）不允许被布局 XML 直接引用。
        val offenders = resRoot.walkTopDown()
            .filter { it.isFile && it.extension == "xml" }
            .filter { "@drawable/brand_logo" in it.readText() }
            .map { it.path }
            .toList()
        assertEquals(emptyList<String>(), offenders)
    }

    @Test
    fun retiredBrandAssetsAreGone() {
        val files = kotlinSources() + resRoot.walkTopDown().filter { it.isFile && it.extension == "xml" } + File("src/main/AndroidManifest.xml")
        val offenders = files.flatMap { file ->
            val text = file.readText()
            retiredNames.filter { it in text }.map { "${file.path}: $it" }
        }
        assertEquals("旧品牌资源 / 旧 Logo 组件仍被引用：\n" + offenders.joinToString("\n"), emptyList<String>(), offenders)
        retiredNames.forEach { name ->
            assertFalse("旧资源文件仍存在：$name", File(resRoot, "drawable/$name.xml").exists())
        }
    }

    @Test
    fun generatedBrandResourcesCarryGeneratorHeader() {
        // 这些文件由 scripts/brand/generate-brand-assets.swift 生成：带生成标记，提醒不要手改（make brand.check 校验与主源一致）。
        listOf(
            "drawable/brand_logo.xml",
            "drawable/ic_launcher_foreground.xml",
            "drawable/ic_launcher_monochrome.xml",
            "drawable/ic_stat_brand.xml",
            "values/ic_launcher_background.xml",
        ).forEach { path ->
            val file = File(resRoot, path)
            assertTrue("缺少生成的品牌资源：$path", file.exists())
            assertTrue("$path 不是生成器产物（缺少生成标记）", "generate-brand-assets.swift" in file.readText())
        }
        val manifest = File("src/main/AndroidManifest.xml").readText()
        assertTrue("默认通知图标应为生成的 ic_stat_brand", "@drawable/ic_stat_brand" in manifest)
    }
}
