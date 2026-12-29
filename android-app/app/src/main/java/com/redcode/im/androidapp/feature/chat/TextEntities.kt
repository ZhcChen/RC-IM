package com.redcode.im.androidapp.feature.chat

/**
 * 消息正文“可点击片段”识别（纯函数，只在本地执行，不把消息内容发给服务端；E2EE 消息同样适用）。
 *
 * 规则与测试样例的唯一来源：仓库 `config/client/text-entities.json`，参考实现
 * `config/client/text-entities.reference.py`。本实现逐行对齐参考实现：
 * - 优先级 url > email > card > phone，区间不重叠，先命中者优先；
 * - 数字类前后不能紧挨 ASCII 字母、ASCII 数字、`/`、`@`；
 * - 银行卡 16–19 位且通过 Luhn；手机号为 `+` 国际号（8–15 位）或墨西哥本地号（10 位，可带 52 前缀）。
 *
 * 与 Python 的差异处理：Android 的正则引擎（ICU）与 JVM 对 `\d`/`\s` 的 Unicode 语义不同，
 * 这里一律用显式字符类（`[0-9]`、显式空白集合），保证设备与 JVM 单测结果一致。
 */
enum class TextEntityType(val wireName: String) {
    Url("url"),
    Email("email"),
    Phone("phone"),
    Card("card"),
}

data class TextEntity(
    val type: TextEntityType,
    /** UTF-16 下标，左闭右开，可直接用于 AnnotatedString。 */
    val start: Int,
    val end: Int,
    val text: String,
) {
    /** 点击时使用的 URI：www. 开头补 https://；邮箱 mailto:；电话 tel:（去分隔符）；银行卡无。 */
    val uri: String?
        get() =
            when (type) {
                TextEntityType.Url -> if (text.startsWith("www.", ignoreCase = true)) "https://$text" else text
                TextEntityType.Email -> "mailto:$text"
                TextEntityType.Phone -> "tel:" + text.filter { it == '+' || it in '0'..'9' }
                TextEntityType.Card -> null
            }
}

object TextEntityDetector {
    // Python `\s`（Unicode 空白）的显式等价集合。
    private const val WHITESPACE = "\\t\\n\\x0B\\f\\r\\x1C-\\x1F \\u0085\\u00A0\\u1680\\u2000-\\u200A\\u2028\\u2029\\u202F\\u205F\\u3000"
    private const val NOT_BEFORE = "(?<![A-Za-z0-9/@])"
    private const val NOT_AFTER = "(?![A-Za-z0-9/@])"

    private val URL = Regex("(?:[Hh][Tt][Tt][Pp][Ss]?://|[Ww][Ww][Ww]\\.)[^$WHITESPACE<>\"'，。！？、】）]+")
    private val URL_PREFIX = Regex("^(?:[Hh][Tt][Tt][Pp][Ss]?://|[Ww][Ww][Ww]\\.)")
    private val EMAIL = Regex("[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\\.[A-Za-z]{2,}")
    private val CARD = Regex("$NOT_BEFORE[0-9]{4}(?:[ -]?[0-9]{4}){3}(?:[ -]?[0-9]{1,3})?$NOT_AFTER")
    private val PHONE_INTL = Regex("$NOT_BEFORE\\+[0-9]{1,3}(?:[ -]?[0-9]){7,14}$NOT_AFTER")
    private val PHONE_MX = Regex("$NOT_BEFORE(?:52[ -]?)?(?:1[ -]?)?[0-9]{2,3}[ -]?[0-9]{3,4}[ -]?[0-9]{4}$NOT_AFTER")

    fun detect(text: String): List<TextEntity> {
        if (text.isEmpty()) return emptyList()
        val out = mutableListOf<TextEntity>()
        fun free(start: Int, end: Int): Boolean = out.all { end <= it.start || start >= it.end }
        fun add(type: TextEntityType, start: Int, end: Int) {
            out += TextEntity(type, start, end, text.substring(start, end))
        }

        for (match in URL.findAll(text)) {
            val start = match.range.first
            val url = trimUrl(match.value)
            if (!URL_PREFIX.containsMatchIn(url)) continue
            // 前一个字符不能是字母或数字（避免 abcwww.）；与 Python str.isalnum 一样按完整码点判断。
            if (start > 0 && Character.isLetterOrDigit(Character.codePointBefore(text, start))) continue
            add(TextEntityType.Url, start, start + url.length)
        }
        for (match in EMAIL.findAll(text)) {
            val start = match.range.first
            val end = match.range.last + 1
            if (free(start, end)) add(TextEntityType.Email, start, end)
        }
        for (match in CARD.findAll(text)) {
            val start = match.range.first
            val end = match.range.last + 1
            val digits = match.value.filter { it in '0'..'9' }
            if (digits.length in 16..19 && luhn(digits) && free(start, end)) add(TextEntityType.Card, start, end)
        }
        for (match in PHONE_INTL.findAll(text)) {
            val start = match.range.first
            val end = match.range.last + 1
            val digits = match.value.filter { it in '0'..'9' }
            if (digits.length in 8..15 && free(start, end)) add(TextEntityType.Phone, start, end)
        }
        for (match in PHONE_MX.findAll(text)) {
            val start = match.range.first
            val end = match.range.last + 1
            val digits = match.value.filter { it in '0'..'9' }
            val valid = digits.length == 10 || (digits.startsWith("52") && digits.length in 12..13)
            if (valid && free(start, end)) add(TextEntityType.Phone, start, end)
        }
        return out.sortedBy { it.start }
    }

    internal fun luhn(digits: String): Boolean {
        var sum = 0
        digits.reversed().forEachIndexed { index, char ->
            var n = char - '0'
            if (index % 2 == 1) {
                n *= 2
                if (n > 9) n -= 9
            }
            sum += n
        }
        return sum % 10 == 0
    }

    private const val TRAILING_PUNCTUATION = ".,;:!?"

    internal fun trimUrl(raw: String): String {
        var url = raw
        while (url.isNotEmpty() && url.last() in TRAILING_PUNCTUATION) url = url.dropLast(1)
        for ((open, close) in listOf('(' to ')', '[' to ']')) {
            while (url.endsWith(close) && url.count { it == close } > url.count { it == open }) url = url.dropLast(1)
            while (url.isNotEmpty() && url.last() in TRAILING_PUNCTUATION) url = url.dropLast(1)
        }
        return url
    }
}
