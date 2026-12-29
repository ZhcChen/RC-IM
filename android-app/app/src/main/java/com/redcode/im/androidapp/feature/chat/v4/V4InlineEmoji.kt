package com.redcode.im.androidapp.feature.chat.v4

import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.text.InlineTextContent
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.Placeholder
import androidx.compose.ui.text.PlaceholderVerticalAlign
import androidx.compose.ui.unit.em

// 正文内联自绘表情（011 FR-013，T027 收尾）：把文字里属于自绘集合的基础表情换成静态图，
// 其余字符（含带肤色、ZWJ 组合、旗帜、键帽等不在集合内的字素簇）保持系统字形。
// 只改显示：替换时占位文字就是表情原文，下标、复制、链接点击与长按命中都不变，消息仍存 Unicode。

/** 正文里一处可替换的自绘表情：UTF-16 下标左闭右开。 */
data class V4InlineEmojiRun(val start: Int, val end: Int, val asset: V4EmojiAsset)

private const val ZWJ = 0x200D
private const val VS15 = 0xFE0E
private const val VS16 = 0xFE0F
private const val KEYCAP = 0x20E3

private fun isSkinTone(cp: Int) = cp in 0x1F3FB..0x1F3FF

private fun isTag(cp: Int) = cp in 0xE0020..0xE007F

private fun isRegionalIndicator(cp: Int) = cp in 0x1F1E6..0x1F1FF

/** 附着在前一个字符上、不单独成簇的码点（变体选择符、肤色、键帽、标签序列、组合附加符）。 */
private fun isExtender(cp: Int): Boolean =
    cp == VS15 || cp == VS16 || cp == KEYCAP || isSkinTone(cp) || isTag(cp) ||
        Character.getType(cp) == Character.NON_SPACING_MARK.toInt() ||
        Character.getType(cp) == Character.ENCLOSING_MARK.toInt()

/**
 * 按表情所需的简化字素簇规则切分（不依赖平台 BreakIterator，API 24 与 JVM 单测结果一致）：
 * 基字符 + 附着码点；ZWJ 把后一个字符（连同其附着码点）并入同一簇；两个区域指示符组成一面旗。
 * 返回每个簇的 UTF-16 区间。
 */
fun v4GraphemeClusters(text: String): List<IntRange> {
    val out = mutableListOf<IntRange>()
    var i = 0
    while (i < text.length) {
        val start = i
        val first = text.codePointAt(i)
        i += Character.charCount(first)
        if (isRegionalIndicator(first) && i < text.length && isRegionalIndicator(text.codePointAt(i))) {
            i += Character.charCount(text.codePointAt(i))
        }
        while (i < text.length) {
            val cp = text.codePointAt(i)
            when {
                isExtender(cp) -> i += Character.charCount(cp)
                cp == ZWJ -> {
                    i += Character.charCount(cp)
                    if (i < text.length) {
                        val joined = text.codePointAt(i)
                        i += Character.charCount(joined)
                    }
                }
                else -> break
            }
        }
        out += start until i
    }
    return out
}

/**
 * 找出正文里可换成自绘图的表情：整个字素簇去掉 FE0F 后恰好等于集合内某个表情才替换
 * （`👍🏻` 带肤色、`🤦‍♂️` ZWJ 组合、`❤️‍🔥` 等都不在集合内，保留系统字形，避免丢失含义）。
 */
fun v4InlineEmojiRuns(text: String): List<V4InlineEmojiRun> {
    if (text.isEmpty()) return emptyList()
    // 快速跳过：没有任何代理对或常见表情所在 BMP 区段的纯文字。
    if (text.none { it.isSurrogate() || it.code in 0x2600..0x2BFF }) return emptyList()
    return v4GraphemeClusters(text).mapNotNull { range ->
        V4EmojiCatalog.asset(text.substring(range.first, range.last + 1))?.let {
            V4InlineEmojiRun(range.first, range.last + 1, it)
        }
    }
}

/** Compose `appendInlineContent` 使用的注解标签（与 foundation 内部常量一致）。 */
internal const val V4_INLINE_CONTENT_TAG = "androidx.compose.foundation.text.inlineContent"

private fun inlineId(asset: V4EmojiAsset) = "v4emoji:${asset.codepoint}"

/** 把 [text] 里的自绘表情标成内联内容（只加注解，不改文字与已有样式 / 链接注解）。 */
fun v4WithInlineEmoji(text: AnnotatedString, runs: List<V4InlineEmojiRun> = v4InlineEmojiRuns(text.text)): AnnotatedString {
    if (runs.isEmpty()) return text
    return AnnotatedString.Builder(text).apply {
        runs.forEach { addStringAnnotation(V4_INLINE_CONTENT_TAG, inlineId(it.asset), it.start, it.end) }
    }.toAnnotatedString()
}

/**
 * 内联图占位：宽高 1.2em 随字号缩放；纵向与系统表情字形同位置（按文字行中线放置，
 * 图底略低于基线，与 Noto Color Emoji 的下沉量一致）。
 */
fun v4InlineEmojiPlaceholder(): Placeholder = Placeholder(1.2.em, 1.2.em, PlaceholderVerticalAlign.TextCenter)

/** 正文里出现的自绘表情对应的内联内容。 */
@Composable
fun rememberV4InlineEmojiContent(runs: List<V4InlineEmojiRun>): Map<String, InlineTextContent> {
    val assets = remember(runs) { runs.map { it.asset }.distinct() }
    return remember(assets) {
        assets.associate { asset ->
            inlineId(asset) to
                InlineTextContent(v4InlineEmojiPlaceholder()) {
                    Image(
                        painter = painterResource(asset.drawable),
                        contentDescription = asset.char,
                        modifier = Modifier.fillMaxSize(),
                    )
                }
        }
    }
}

/** 纯文字 → 带内联表情的文字与内联内容（引用摘要、会话列表预览等单行场景）。 */
@Composable
fun rememberV4InlineEmojiText(text: AnnotatedString): Pair<AnnotatedString, Map<String, InlineTextContent>> {
    val runs = remember(text.text) { v4InlineEmojiRuns(text.text) }
    val styled = remember(text, runs) { v4WithInlineEmoji(text, runs) }
    return styled to rememberV4InlineEmojiContent(runs)
}
