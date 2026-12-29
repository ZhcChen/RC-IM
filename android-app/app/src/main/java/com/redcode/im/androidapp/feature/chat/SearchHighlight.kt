package com.redcode.im.androidapp.feature.chat

import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.withStyle

/** 生成关键词高亮文案，命中片段使用主色加粗，无命中时原样返回。 */
fun buildHighlightedText(
    text: String,
    query: String,
    highlightColor: Color,
): AnnotatedString {
    val keyword = query.trim()
    if (keyword.isBlank()) return AnnotatedString(text)

    val builder = buildAnnotatedString {
        var index = 0
        while (index < text.length) {
            val found = text.indexOf(keyword, startIndex = index, ignoreCase = true)
            if (found < 0) {
                append(text.substring(index))
                break
            }
            if (found > index) {
                append(text.substring(index, found))
            }
            withStyle(SpanStyle(color = highlightColor, fontWeight = FontWeight.Bold)) {
                append(text.substring(found, found + keyword.length))
            }
            index = found + keyword.length
        }
    }
    return builder
}
