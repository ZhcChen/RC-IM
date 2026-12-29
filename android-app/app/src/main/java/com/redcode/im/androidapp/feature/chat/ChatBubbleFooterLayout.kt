package com.redcode.im.androidapp.feature.chat

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.Layout
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlin.math.ceil
import kotlin.math.max

/** 文本末行右侧是否还放得下页脚（时间/状态）。ui-v3 原稿里短消息的时间与末行同行。 */
internal fun footerFitsOnLastLine(
    lastLineRight: Float,
    footerWidth: Float,
    maxWidth: Float,
    gap: Float,
): Boolean = lastLineRight + gap + footerWidth <= maxWidth

/** 只有纯文本（无译文块、无附件）且存在页脚时，页脚才能与文本末行并排。 */
internal fun shouldInlineBubbleFooter(
    hasText: Boolean,
    hasAttachments: Boolean,
    hasTranslation: Boolean,
    hasFooter: Boolean,
): Boolean = hasText && !hasAttachments && !hasTranslation && hasFooter

/** 页脚在气泡内的总宽/总高与位置（纯计算，便于单测）。 */
internal data class InlineFooterPlacement(
    val width: Int,
    val height: Int,
    val footerX: Int,
    val footerY: Int,
    val sameLine: Boolean,
)

internal fun computeInlineFooterPlacement(
    textWidth: Int,
    textHeight: Int,
    footerWidth: Int,
    footerHeight: Int,
    lastLineRight: Float,
    maxWidth: Int,
    gap: Int,
    /** 气泡里其它内容（发送者名、引用）更宽时，正文块被撑到该宽度，页脚仍贴右。 */
    minWidth: Int = 0,
): InlineFooterPlacement {
    val sameLine = footerFitsOnLastLine(lastLineRight, footerWidth.toFloat(), maxWidth.toFloat(), gap.toFloat())
    return if (sameLine) {
        val width = max(max(textWidth, ceil(lastLineRight).toInt() + gap + footerWidth).coerceAtMost(maxWidth), minWidth)
        val height = max(textHeight, footerHeight)
        InlineFooterPlacement(width, height, width - footerWidth, height - footerHeight, true)
    } else {
        val width = max(max(textWidth, footerWidth), minWidth)
        InlineFooterPlacement(width, textHeight + footerHeight, width - footerWidth, textHeight, false)
    }
}

/** 文本 + 页脚：页脚贴右下，末行放得下就同行，否则另起一行。 */
@Composable
internal fun BubbleTextWithInlineFooter(
    text: String,
    fontSize: TextUnit,
    color: Color,
    footer: @Composable () -> Unit,
    modifier: Modifier = Modifier,
    styledText: androidx.compose.ui.text.AnnotatedString? = null,
    textModifier: Modifier = Modifier,
    onTextLayout: (androidx.compose.ui.text.TextLayoutResult) -> Unit = {},
    lineHeight: TextUnit = 20.sp,
    inlineContent: Map<String, androidx.compose.foundation.text.InlineTextContent> = emptyMap(),
) {
    var lastLineRight by remember(text) { mutableFloatStateOf(0f) }
    Layout(
        modifier = modifier,
        content = {
            Text(
                text = styledText ?: androidx.compose.ui.text.AnnotatedString(text),
                inlineContent = inlineContent,
                fontSize = fontSize,
                lineHeight = lineHeight,
                color = color,
                modifier = textModifier,
                onTextLayout = { result ->
                    val right = if (result.lineCount > 0) result.getLineRight(result.lineCount - 1) else 0f
                    if (right != lastLineRight) lastLineRight = right
                    onTextLayout(result)
                },
            )
            Box(contentAlignment = Alignment.BottomEnd, modifier = Modifier.padding(start = 0.dp)) { footer() }
        },
    ) { measurables, constraints ->
        val loose = constraints.copy(minWidth = 0, minHeight = 0)
        val textPlaceable = measurables[0].measure(loose)
        val footerPlaceable = measurables[1].measure(loose)
        val placement =
            computeInlineFooterPlacement(
                textWidth = textPlaceable.width,
                textHeight = textPlaceable.height,
                footerWidth = footerPlaceable.width,
                footerHeight = footerPlaceable.height,
                lastLineRight = lastLineRight,
                maxWidth = if (constraints.hasBoundedWidth) constraints.maxWidth else Int.MAX_VALUE / 2,
                gap = 10.dp.roundToPx(),
                minWidth = if (constraints.hasBoundedWidth) constraints.minWidth else 0,
            )
        layout(placement.width, placement.height) {
            textPlaceable.placeRelative(0, 0)
            footerPlaceable.placeRelative(placement.footerX, placement.footerY)
        }
    }
}
