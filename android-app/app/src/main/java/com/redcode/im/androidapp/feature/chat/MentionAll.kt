package com.redcode.im.androidapp.feature.chat

import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.withStyle
import com.redcode.im.androidapp.core.model.ChatRoomType

/**
 * 群聊「@所有人」记号检测。规则与服务端 api/src/services/push.rs 的
 * scan_mention_tokens / is_mention_all_token 保持一致：
 * - `@` 后紧跟的 token（ASCII 字母数字、`_`、`-`，以及非 ASCII 字母数字）转小写后必须完整等于集合成员；
 * - `@` 前一个字符若是 ASCII 字母数字或 `_ . + -` 则不算（避免邮箱）。
 * 服务端只允许群主/管理员发送含该记号的群文本，因此客户端只看正文即可判断。
 */
object MentionAll {
    private val tokens = setOf("all", "everyone", "here", "全体", "全员", "所有人", "全体成员", "全体人员")

    /** 建议行的匹配前缀集合（小写）。 */
    internal val suggestionTokens: Set<String> get() = tokens

    /** 简体中文界面插入「@所有人」，其他语言插入「@all」。 */
    const val INSERT_ZH = "@所有人"
    const val INSERT_OTHER = "@all"

    private fun isAsciiAlnum(c: Int): Boolean = c in 'a'.code..'z'.code || c in 'A'.code..'Z'.code || c in '0'.code..'9'.code

    /**
     * 与服务端 `is_mention_char` 对齐：ASCII 字母数字、`_`、`-`，以及非 ASCII 的 `char::is_alphanumeric`。
     * Rust 的 is_alphanumeric = Alphabetic（含 Other_Alphabetic，即天城文元音符号等组合标记）或 Numeric（Nd / Nl / No），
     * 对应 Java 的 [Character.isAlphabetic] 加三类数字；注意天城文 virama（U+094D）不是 Alphabetic，服务端也会在那里切断。
     */
    internal fun isTokenCodePoint(c: Int): Boolean =
        isAsciiAlnum(c) || c == '_'.code || c == '-'.code || (c > 127 && isNonAsciiAlphanumeric(c))

    private fun isNonAsciiAlphanumeric(c: Int): Boolean =
        Character.isAlphabetic(c) ||
            when (Character.getType(c).toByte()) {
                Character.DECIMAL_DIGIT_NUMBER, Character.LETTER_NUMBER, Character.OTHER_NUMBER -> true
                else -> false
            }

    private fun blocksMentionStart(c: Int): Boolean = isAsciiAlnum(c) || c == '_'.code || c == '.'.code || c == '+'.code || c == '-'.code

    /** 返回 [start] 之后连续 token 字符的结束位置（开区间）。 */
    private fun tokenEnd(text: String, start: Int): Int {
        var i = start
        while (i < text.length) {
            val cp = text.codePointAt(i)
            if (!isTokenCodePoint(cp)) break
            i += Character.charCount(cp)
        }
        return i
    }

    /**
     * 所有「@所有人」记号在正文中的区间（含 `@`，闭区间），按出现顺序。
     * [extraTokens]（已规整为小写）里的 token 同样命中，用来高亮「@到本人」（本人的账号 / 昵称）。
     */
    fun ranges(text: String, extraTokens: Set<String> = emptySet()): List<IntRange> {
        if (!text.contains('@')) return emptyList()
        val result = mutableListOf<IntRange>()
        var i = 0
        while (i < text.length) {
            if (text[i] != '@') {
                i++
                continue
            }
            val prevOk = i == 0 || !blocksMentionStart(text.codePointBefore(i))
            val end = tokenEnd(text, i + 1)
            if (prevOk && end > i + 1 && text.substring(i + 1, end).lowercase(java.util.Locale.ROOT).let { it in tokens || it in extraTokens }) {
                result += i until end
            }
            // 无论是否命中都跳过整个 token，与服务端扫描一致。
            i = if (end > i + 1) end else i + 1
        }
        return result
    }

    /**
     * 正文里所有「@token」的区间（含 `@`，闭区间），不限定 token 内容，按出现顺序；
     * 扫描规则与 [ranges] 相同（排除邮箱形态等）。024：气泡里 @名字 可点击用。
     */
    fun tokenRanges(text: String): List<IntRange> {
        if (!text.contains('@')) return emptyList()
        val result = mutableListOf<IntRange>()
        var i = 0
        while (i < text.length) {
            if (text[i] != '@') {
                i++
                continue
            }
            val prevOk = i == 0 || !blocksMentionStart(text.codePointBefore(i))
            val end = tokenEnd(text, i + 1)
            if (prevOk && end > i + 1) result += i until end
            i = if (end > i + 1) end else i + 1
        }
        return result
    }

    /** 「@所有人」类 token（小写）是否是群发记号，不对应具体成员。 */
    internal fun isMentionAllToken(token: String): Boolean = token in tokens

    fun contains(text: String?): Boolean = !text.isNullOrEmpty() && ranges(text).isNotEmpty()

    /**
     * 输入框建议：光标紧跟在词首 `@xxx` 之后时返回该 `@xxx` 的区间 [start, end)；否则返回 null。
     * 词首：`@` 位于开头，或前一个字符不是 ASCII 字母数字 / `_ . + -`（排除邮箱）且不是字母数字。
     */
    fun suggestionRange(text: String, cursor: Int): IntRange? {
        if (cursor < 0 || cursor > text.length) return null
        var start = cursor
        while (start > 0) {
            val cp = text.codePointBefore(start)
            if (!isTokenCodePoint(cp)) break
            start -= Character.charCount(cp)
        }
        if (start == 0 || text[start - 1] != '@') return null
        val at = start - 1
        if (at > 0) {
            val prev = text.codePointBefore(at)
            if (blocksMentionStart(prev) || Character.isLetterOrDigit(prev)) return null
        }
        return at until cursor
    }

    fun insertText(simplifiedChinese: Boolean): String = if (simplifiedChinese) INSERT_ZH else INSERT_OTHER
}

fun containsMentionAll(text: String?): Boolean = MentionAll.contains(text)

fun mentionAllRanges(text: String): List<IntRange> = MentionAll.ranges(text)

/** 仅群主/管理员在群聊里发送时提供「@所有人」建议；私聊、收藏夹和普通成员不显示。 */
fun canMentionAll(role: GroupMemberRole, roomType: ChatRoomType): Boolean =
    roomType == ChatRoomType.Group && role.isManager

/** 把 @所有人 与 @本人（[selfTokens]）记号用强调色加粗，不改变文本内容；非群聊或无记号时原样返回。 */
fun buildMentionAllHighlightedText(
    text: String,
    highlightColor: Color,
    enabled: Boolean = true,
    selfTokens: Set<String> = emptySet(),
): AnnotatedString {
    val ranges = if (enabled) MentionAll.ranges(text, selfTokens) else emptyList()
    if (ranges.isEmpty()) return AnnotatedString(text)
    return buildAnnotatedString {
        var index = 0
        for (range in ranges) {
            if (range.first > index) append(text.substring(index, range.first))
            withStyle(SpanStyle(color = highlightColor, fontWeight = FontWeight.Bold)) {
                append(text.substring(range.first, range.last + 1))
            }
            index = range.last + 1
        }
        if (index < text.length) append(text.substring(index))
    }
}

/** 会话列表预览前是否加「[@所有人]」标记：群会话、有未读且最后一条含记号。 */
fun shouldShowMentionAllTag(roomType: ChatRoomType, unreadCount: Int, lastMessagePreview: String?): Boolean =
    roomType == ChatRoomType.Group && unreadCount > 0 && containsMentionAll(lastMessagePreview)
