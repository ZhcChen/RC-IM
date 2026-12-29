package com.redcode.im.androidapp.feature.chat.v4

import androidx.annotation.DrawableRes
import com.redcode.im.androidapp.R

// 自绘表情资产清单（011 T020 导出，T027 接入）。由 `ui-v4/export/emoji/manifest.json` 生成，
// 顺序即清单顺序（面板 72 个 + 快捷回应用的 😮）；改表情后重跑导出脚本并同步此表，
// `V4EmojiCatalogTest` 会比对清单、drawable 与 Lottie 资产是否一致。

/** 表情分类（面板分组标题），与清单 `category` 一致。 */
enum class V4EmojiCategory { Smileys, People, Symbols }

/**
 * 一个自绘表情：[char] 为消息里存的 Unicode 字符（与 v3 兼容）；[codepoint] 为资产文件名里的码点
 * （小写十六进制、多码点下划线连接、去掉 FE0F）；[panel] 为 false 的只用于快捷回应。
 * 大表情动画在 `assets/v4_emoji_lottie/v4_emoji_<码点>.json`。
 */
data class V4EmojiAsset(
    val char: String,
    val codepoint: String,
    val category: V4EmojiCategory,
    @param:DrawableRes val drawable: Int,
    @param:DrawableRes val bigDrawable: Int,
    val panel: Boolean,
) {
    val lottieAsset: String get() = "v4_emoji_lottie/v4_emoji_$codepoint.json"
}

internal val V4EmojiAssets: List<V4EmojiAsset> =
    listOf(
        V4EmojiAsset("😀", "1f600", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f600, R.drawable.v4_emoji_big_1f600, panel = true),
        V4EmojiAsset("😃", "1f603", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f603, R.drawable.v4_emoji_big_1f603, panel = true),
        V4EmojiAsset("😄", "1f604", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f604, R.drawable.v4_emoji_big_1f604, panel = true),
        V4EmojiAsset("😁", "1f601", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f601, R.drawable.v4_emoji_big_1f601, panel = true),
        V4EmojiAsset("😆", "1f606", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f606, R.drawable.v4_emoji_big_1f606, panel = true),
        V4EmojiAsset("😅", "1f605", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f605, R.drawable.v4_emoji_big_1f605, panel = true),
        V4EmojiAsset("😂", "1f602", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f602, R.drawable.v4_emoji_big_1f602, panel = true),
        V4EmojiAsset("🤣", "1f923", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f923, R.drawable.v4_emoji_big_1f923, panel = true),
        V4EmojiAsset("😊", "1f60a", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f60a, R.drawable.v4_emoji_big_1f60a, panel = true),
        V4EmojiAsset("🙂", "1f642", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f642, R.drawable.v4_emoji_big_1f642, panel = true),
        V4EmojiAsset("😉", "1f609", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f609, R.drawable.v4_emoji_big_1f609, panel = true),
        V4EmojiAsset("😍", "1f60d", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f60d, R.drawable.v4_emoji_big_1f60d, panel = true),
        V4EmojiAsset("🥰", "1f970", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f970, R.drawable.v4_emoji_big_1f970, panel = true),
        V4EmojiAsset("😘", "1f618", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f618, R.drawable.v4_emoji_big_1f618, panel = true),
        V4EmojiAsset("😋", "1f60b", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f60b, R.drawable.v4_emoji_big_1f60b, panel = true),
        V4EmojiAsset("😎", "1f60e", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f60e, R.drawable.v4_emoji_big_1f60e, panel = true),
        V4EmojiAsset("🤩", "1f929", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f929, R.drawable.v4_emoji_big_1f929, panel = true),
        V4EmojiAsset("🥳", "1f973", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f973, R.drawable.v4_emoji_big_1f973, panel = true),
        V4EmojiAsset("🤗", "1f917", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f917, R.drawable.v4_emoji_big_1f917, panel = true),
        V4EmojiAsset("🤔", "1f914", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f914, R.drawable.v4_emoji_big_1f914, panel = true),
        V4EmojiAsset("🤨", "1f928", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f928, R.drawable.v4_emoji_big_1f928, panel = true),
        V4EmojiAsset("😐", "1f610", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f610, R.drawable.v4_emoji_big_1f610, panel = true),
        V4EmojiAsset("😏", "1f60f", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f60f, R.drawable.v4_emoji_big_1f60f, panel = true),
        V4EmojiAsset("🙄", "1f644", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f644, R.drawable.v4_emoji_big_1f644, panel = true),
        V4EmojiAsset("😴", "1f634", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f634, R.drawable.v4_emoji_big_1f634, panel = true),
        V4EmojiAsset("😔", "1f614", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f614, R.drawable.v4_emoji_big_1f614, panel = true),
        V4EmojiAsset("😢", "1f622", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f622, R.drawable.v4_emoji_big_1f622, panel = true),
        V4EmojiAsset("😭", "1f62d", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f62d, R.drawable.v4_emoji_big_1f62d, panel = true),
        V4EmojiAsset("😤", "1f624", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f624, R.drawable.v4_emoji_big_1f624, panel = true),
        V4EmojiAsset("😡", "1f621", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f621, R.drawable.v4_emoji_big_1f621, panel = true),
        V4EmojiAsset("😱", "1f631", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f631, R.drawable.v4_emoji_big_1f631, panel = true),
        V4EmojiAsset("😳", "1f633", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f633, R.drawable.v4_emoji_big_1f633, panel = true),
        V4EmojiAsset("👍", "1f44d", V4EmojiCategory.People, R.drawable.v4_emoji_1f44d, R.drawable.v4_emoji_big_1f44d, panel = true),
        V4EmojiAsset("👎", "1f44e", V4EmojiCategory.People, R.drawable.v4_emoji_1f44e, R.drawable.v4_emoji_big_1f44e, panel = true),
        V4EmojiAsset("👏", "1f44f", V4EmojiCategory.People, R.drawable.v4_emoji_1f44f, R.drawable.v4_emoji_big_1f44f, panel = true),
        V4EmojiAsset("🙌", "1f64c", V4EmojiCategory.People, R.drawable.v4_emoji_1f64c, R.drawable.v4_emoji_big_1f64c, panel = true),
        V4EmojiAsset("🙏", "1f64f", V4EmojiCategory.People, R.drawable.v4_emoji_1f64f, R.drawable.v4_emoji_big_1f64f, panel = true),
        V4EmojiAsset("🤝", "1f91d", V4EmojiCategory.People, R.drawable.v4_emoji_1f91d, R.drawable.v4_emoji_big_1f91d, panel = true),
        V4EmojiAsset("👋", "1f44b", V4EmojiCategory.People, R.drawable.v4_emoji_1f44b, R.drawable.v4_emoji_big_1f44b, panel = true),
        V4EmojiAsset("👌", "1f44c", V4EmojiCategory.People, R.drawable.v4_emoji_1f44c, R.drawable.v4_emoji_big_1f44c, panel = true),
        V4EmojiAsset("✌️", "270c", V4EmojiCategory.People, R.drawable.v4_emoji_270c, R.drawable.v4_emoji_big_270c, panel = true),
        V4EmojiAsset("🤞", "1f91e", V4EmojiCategory.People, R.drawable.v4_emoji_1f91e, R.drawable.v4_emoji_big_1f91e, panel = true),
        V4EmojiAsset("💪", "1f4aa", V4EmojiCategory.People, R.drawable.v4_emoji_1f4aa, R.drawable.v4_emoji_big_1f4aa, panel = true),
        V4EmojiAsset("👊", "1f44a", V4EmojiCategory.People, R.drawable.v4_emoji_1f44a, R.drawable.v4_emoji_big_1f44a, panel = true),
        V4EmojiAsset("👉", "1f449", V4EmojiCategory.People, R.drawable.v4_emoji_1f449, R.drawable.v4_emoji_big_1f449, panel = true),
        V4EmojiAsset("👀", "1f440", V4EmojiCategory.People, R.drawable.v4_emoji_1f440, R.drawable.v4_emoji_big_1f440, panel = true),
        V4EmojiAsset("🤦", "1f926", V4EmojiCategory.People, R.drawable.v4_emoji_1f926, R.drawable.v4_emoji_big_1f926, panel = true),
        V4EmojiAsset("🤷", "1f937", V4EmojiCategory.People, R.drawable.v4_emoji_1f937, R.drawable.v4_emoji_big_1f937, panel = true),
        V4EmojiAsset("❤️", "2764", V4EmojiCategory.Symbols, R.drawable.v4_emoji_2764, R.drawable.v4_emoji_big_2764, panel = true),
        V4EmojiAsset("💔", "1f494", V4EmojiCategory.Symbols, R.drawable.v4_emoji_1f494, R.drawable.v4_emoji_big_1f494, panel = true),
        V4EmojiAsset("💕", "1f495", V4EmojiCategory.Symbols, R.drawable.v4_emoji_1f495, R.drawable.v4_emoji_big_1f495, panel = true),
        V4EmojiAsset("💯", "1f4af", V4EmojiCategory.Symbols, R.drawable.v4_emoji_1f4af, R.drawable.v4_emoji_big_1f4af, panel = true),
        V4EmojiAsset("🔥", "1f525", V4EmojiCategory.Symbols, R.drawable.v4_emoji_1f525, R.drawable.v4_emoji_big_1f525, panel = true),
        V4EmojiAsset("✨", "2728", V4EmojiCategory.Symbols, R.drawable.v4_emoji_2728, R.drawable.v4_emoji_big_2728, panel = true),
        V4EmojiAsset("⭐", "2b50", V4EmojiCategory.Symbols, R.drawable.v4_emoji_2b50, R.drawable.v4_emoji_big_2b50, panel = true),
        V4EmojiAsset("🌹", "1f339", V4EmojiCategory.Symbols, R.drawable.v4_emoji_1f339, R.drawable.v4_emoji_big_1f339, panel = true),
        V4EmojiAsset("🎉", "1f389", V4EmojiCategory.Symbols, R.drawable.v4_emoji_1f389, R.drawable.v4_emoji_big_1f389, panel = true),
        V4EmojiAsset("🎂", "1f382", V4EmojiCategory.Symbols, R.drawable.v4_emoji_1f382, R.drawable.v4_emoji_big_1f382, panel = true),
        V4EmojiAsset("🎁", "1f381", V4EmojiCategory.Symbols, R.drawable.v4_emoji_1f381, R.drawable.v4_emoji_big_1f381, panel = true),
        V4EmojiAsset("🍻", "1f37b", V4EmojiCategory.Symbols, R.drawable.v4_emoji_1f37b, R.drawable.v4_emoji_big_1f37b, panel = true),
        V4EmojiAsset("☕", "2615", V4EmojiCategory.Symbols, R.drawable.v4_emoji_2615, R.drawable.v4_emoji_big_2615, panel = true),
        V4EmojiAsset("☀️", "2600", V4EmojiCategory.Symbols, R.drawable.v4_emoji_2600, R.drawable.v4_emoji_big_2600, panel = true),
        V4EmojiAsset("🌙", "1f319", V4EmojiCategory.Symbols, R.drawable.v4_emoji_1f319, R.drawable.v4_emoji_big_1f319, panel = true),
        V4EmojiAsset("💤", "1f4a4", V4EmojiCategory.Symbols, R.drawable.v4_emoji_1f4a4, R.drawable.v4_emoji_big_1f4a4, panel = true),
        V4EmojiAsset("✅", "2705", V4EmojiCategory.Symbols, R.drawable.v4_emoji_2705, R.drawable.v4_emoji_big_2705, panel = true),
        V4EmojiAsset("❌", "274c", V4EmojiCategory.Symbols, R.drawable.v4_emoji_274c, R.drawable.v4_emoji_big_274c, panel = true),
        V4EmojiAsset("❓", "2753", V4EmojiCategory.Symbols, R.drawable.v4_emoji_2753, R.drawable.v4_emoji_big_2753, panel = true),
        V4EmojiAsset("❗", "2757", V4EmojiCategory.Symbols, R.drawable.v4_emoji_2757, R.drawable.v4_emoji_big_2757, panel = true),
        V4EmojiAsset("⚠️", "26a0", V4EmojiCategory.Symbols, R.drawable.v4_emoji_26a0, R.drawable.v4_emoji_big_26a0, panel = true),
        V4EmojiAsset("💰", "1f4b0", V4EmojiCategory.Symbols, R.drawable.v4_emoji_1f4b0, R.drawable.v4_emoji_big_1f4b0, panel = true),
        V4EmojiAsset("📞", "1f4de", V4EmojiCategory.Symbols, R.drawable.v4_emoji_1f4de, R.drawable.v4_emoji_big_1f4de, panel = true),
        V4EmojiAsset("🙈", "1f648", V4EmojiCategory.People, R.drawable.v4_emoji_1f648, R.drawable.v4_emoji_big_1f648, panel = true),
        V4EmojiAsset("😮", "1f62e", V4EmojiCategory.Smileys, R.drawable.v4_emoji_1f62e, R.drawable.v4_emoji_big_1f62e, panel = false),
    )
