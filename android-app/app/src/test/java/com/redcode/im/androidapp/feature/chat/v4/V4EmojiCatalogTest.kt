package com.redcode.im.androidapp.feature.chat.v4

import java.io.File
import java.security.MessageDigest
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.boolean
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 自绘表情资产防漂移：`V4EmojiAssets` 与 `ui-v4/export/emoji/manifest.json` 一致，每个表情的 drawable（各密度 +
 * 大图）存在，`assets/v4_emoji_lottie/` 里的 Lottie 与导出目录逐字节相同。
 */
class V4EmojiCatalogTest {
    /** 单测工作目录是 `android-app/app`。 */
    private val repoRoot: File =
        generateSequence(File("").absoluteFile) { it.parentFile }.first { File(it, "ui-v4/export/emoji/manifest.json").isFile }

    private val manifest =
        Json.parseToJsonElement(File(repoRoot, "ui-v4/export/emoji/manifest.json").readText()).jsonObject["emojis"]!!.jsonArray.map { it.jsonObject }

    @Test
    fun catalogMatchesManifestOrderCodepointsCategoriesAndPanelFlag() {
        assertEquals(manifest.size, V4EmojiAssets.size)
        manifest.zip(V4EmojiAssets).forEach { (entry, asset) ->
            assertEquals(entry["char"]!!.jsonPrimitive.content, asset.char)
            assertEquals(entry["codepoint"]!!.jsonPrimitive.content, asset.codepoint)
            assertEquals(entry["category"]!!.jsonPrimitive.content, asset.category.name.lowercase())
            assertEquals(entry["panel"]!!.jsonPrimitive.boolean, asset.panel)
        }
    }

    @Test
    fun everyEmojiHasAllDensityDrawablesBigImageAndLottie() {
        val res = File(repoRoot, "android-app/app/src/main/res")
        V4EmojiAssets.forEach { asset ->
            listOf("mdpi", "hdpi", "xhdpi", "xxhdpi", "xxxhdpi").forEach { density ->
                assertTrue("${asset.char} $density", File(res, "drawable-$density/v4_emoji_${asset.codepoint}.webp").isFile)
            }
            assertTrue("${asset.char} big", File(res, "drawable-nodpi/v4_emoji_big_${asset.codepoint}.webp").isFile)
            assertTrue("${asset.char} lottie", File(repoRoot, "android-app/app/src/main/assets/${asset.lottieAsset}").isFile)
        }
    }

    @Test
    fun bundledLottieFilesAreIdenticalToExport() {
        val bundled = File(repoRoot, "android-app/app/src/main/assets/v4_emoji_lottie").listFiles()!!.filter { it.name.endsWith(".json") }
        val exported = File(repoRoot, "ui-v4/export/emoji/lottie").listFiles()!!.filter { it.name.startsWith("v4_emoji_") && it.name.endsWith(".json") }
        assertEquals(exported.map { it.name }.sorted(), bundled.map { it.name }.sorted())
        bundled.forEach { file ->
            assertEquals(file.name, sha256(File(repoRoot, "ui-v4/export/emoji/lottie/${file.name}")), sha256(file))
        }
    }

    private fun sha256(file: File): String =
        MessageDigest.getInstance("SHA-256").digest(file.readBytes()).joinToString("") { "%02x".format(it) }
}
