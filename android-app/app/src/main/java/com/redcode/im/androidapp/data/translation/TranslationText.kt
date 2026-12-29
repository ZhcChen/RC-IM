package com.redcode.im.androidapp.data.translation

/**
 * 只有表情、数字、标点的文本没有语言可翻译；与桌面端 `hasTranslatableText` 语义一致。
 * ℹ（U+2139）既是 emoji 又属于 Unicode 字母，单独出现不算可翻译文字。
 */
fun hasTranslatableText(text: String): Boolean {
    var index = 0
    while (index < text.length) {
        val codePoint = text.codePointAt(index)
        if (Character.isLetter(codePoint) && codePoint != INFORMATION_SOURCE) return true
        index += Character.charCount(codePoint)
    }
    return false
}

private const val INFORMATION_SOURCE = 0x2139

// 与服务端 translation_protect.rs 的优先级一致：1 链接、2 邮箱、3 @提及；链接只取 ASCII 字符，不吞后面的汉字。
// 不用具名分组：Matcher.group(String) 需要 API 26，而 minSdk 是 24。
private val protectedSpans =
    Regex(
        "((?:https?://|ftp://|www\\.)[A-Za-z0-9\\-._~:/?#\\[\\]@!$&()*+,;=%]+)" +
            "|([A-Za-z0-9._%+\\-]+@[A-Za-z0-9\\-]+(?:\\.[A-Za-z0-9\\-]+)*\\.[A-Za-z]{2,})" +
            "|(@[^\\s@<>\"'“”‘’，。！？、；：,!?;:()（）\\[\\]【】]+)",
    )
private val urlTail = Regex("[.,;:!?)\\]}'\">]+$")
private val mentionTail = Regex("[.\\-]+$")

/** 文本只由链接、邮箱、@提及组成（没有其他文字）时返回 true，这类消息翻译没有意义。 */
fun isOnlyProtectedSpans(text: String): Boolean {
    val plain = StringBuilder()
    var last = 0
    var found = false
    for (match in protectedSpans.findAll(text)) {
        var span = match.value
        span =
            when {
                match.groups[1] != null -> span.replace(urlTail, "")
                match.groups[3] != null -> span.replace(mentionTail, "")
                else -> span
            }
        if (span.isEmpty()) continue
        found = true
        plain.append(text, last, match.range.first)
        last = match.range.first + span.length
    }
    plain.append(text, last, text.length)
    return found && !hasTranslatableText(plain.toString())
}

private val spanishMarks = Regex("[áéíóúñü¿¡]", RegexOption.IGNORE_CASE)

// 只收录英语里几乎不会出现的西语常用词；单词重合（如 "no"、"me"、"a"）一律不收。
private val spanishWords =
    setOf(
        "hola", "que", "qué", "como", "cómo", "para", "por", "gracias", "quiero", "estoy", "estas", "estás",
        "esta", "está", "muy", "pero", "donde", "dónde", "buenos", "buenas", "amigo", "amiga", "tal", "con",
        "una", "los", "las", "del", "hoy", "mañana", "bien", "tengo", "puedo", "necesito", "favor", "adiós",
    )
private val wordSplitter = Regex("[^\\p{L}]+")

private fun looksSpanish(text: String): Boolean {
    if (spanishMarks.containsMatchIn(text)) return true
    val hits = text.lowercase().split(wordSplitter).filter { it in spanishWords }.toSet()
    return hits.size >= 2
}

/**
 * 轻量识别原文语言：含汉字为中文，含西语重音、倒问号或至少两个西语常用词为西语，否则英语。
 * 不是语言识别：短句仍可能误判，所以界面允许用户改选原文语言。
 */
fun guessTranslationLanguage(text: String): TranslationLanguage {
    var index = 0
    while (index < text.length) {
        val codePoint = text.codePointAt(index)
        if (Character.UnicodeScript.of(codePoint) == Character.UnicodeScript.HAN) return TranslationLanguage.Zh
        index += Character.charCount(codePoint)
    }
    return if (looksSpanish(text)) TranslationLanguage.Es else TranslationLanguage.En
}

/**
 * 默认目标语言：界面为西语时译成西语；界面为中文且账号有 `i18n.translation_zh` 权益时译成中文；
 * 其余界面语言译成英语；与原文语言相同时改选另一种，避免默认就是“不用翻译”。
 */
fun defaultTranslationTarget(
    uiLanguageTag: String,
    source: TranslationLanguage,
    canTargetZh: Boolean = false,
): TranslationLanguage {
    val preferred =
        when {
            uiLanguageTag.startsWith("es", ignoreCase = true) -> TranslationLanguage.Es
            uiLanguageTag.startsWith("zh", ignoreCase = true) && canTargetZh -> TranslationLanguage.Zh
            else -> TranslationLanguage.En
        }
    if (preferred != source) return preferred
    return when (source) {
        TranslationLanguage.En -> TranslationLanguage.Es
        TranslationLanguage.Es -> TranslationLanguage.En
        TranslationLanguage.Zh -> TranslationLanguage.En
    }
}
