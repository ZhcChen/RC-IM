package com.redcode.im.androidapp.feature.contacts

import com.redcode.im.androidapp.core.model.Contact

/** 联系人索引栏使用的全部字母（含 # 兜底），顺序与 ui-v3 25-727 右侧索引一致。 */
internal val ContactIndexLetters: List<String> = ('A'..'Z').map(Char::toString) + "#"

/**
 * 把姓名转成可取首字母的拉丁文本。默认用 ICU（android.icu Transliterator，API 29+）做汉字转拼音；
 * 平台不可用（如 JVM 单测）或转换失败时原样返回，调用方会把非拉丁首字符归入 "#"。
 */
internal fun interface NameLatinizer {
    fun latinize(name: String): String

    companion object {
        val Identity = NameLatinizer { it }

        /** android.icu 的 Transliterator 要 API 29；更低版本（minSdk 24）退回原样，汉字归入 "#"。 */
        val Icu: NameLatinizer by lazy {
            if (android.os.Build.VERSION.SDK_INT < 29) {
                Identity
            } else {
                icuLatinizer()
            }
        }

        @androidx.annotation.RequiresApi(29)
        private fun icuLatinizer(): NameLatinizer {
            val transliterator =
                runCatching { android.icu.text.Transliterator.getInstance("Han-Latin; Latin-ASCII") }.getOrNull()
                    ?: return Identity
            return NameLatinizer { name -> runCatching { transliterator.transliterate(name) }.getOrDefault(name) }
        }
    }
}

/** 取联系人所属分组字母：拉丁首字母大写；其余（数字、符号、无法转换的字符）归入 "#"。 */
internal fun contactSectionLetter(displayName: String, latinizer: NameLatinizer = NameLatinizer.Icu): String {
    val trimmed = displayName.trim()
    if (trimmed.isEmpty()) return "#"
    val latin = runCatching { latinizer.latinize(trimmed) }.getOrDefault(trimmed).trim()
    val first = latin.firstOrNull()?.uppercaseChar() ?: return "#"
    return if (first in 'A'..'Z') first.toString() else "#"
}

/** 按字母分组并在组内按拉丁名称排序；"#" 永远排最后。 */
internal fun groupContactsBySection(
    contacts: List<Contact>,
    latinizer: NameLatinizer = NameLatinizer.Icu,
): List<Pair<String, List<Contact>>> =
    contacts
        .groupBy { contactSectionLetter(it.displayName, latinizer) }
        .toSortedMap(compareBy<String> { it == "#" }.thenBy { it })
        .map { (letter, members) ->
            letter to members.sortedBy { runCatching { latinizer.latinize(it.displayName) }.getOrDefault(it.displayName).lowercase() }
        }

/**
 * 索引栏点击/拖动到某字母时应滚动到的分组：该字母没有联系人时落到其后第一个有联系人的分组，
 * 之后也没有则落到最后一个分组；没有任何分组返回 null。
 */
internal fun resolveIndexTarget(letter: String, availableLetters: List<String>): String? {
    if (availableLetters.isEmpty()) return null
    val position = ContactIndexLetters.indexOf(letter)
    if (position < 0) return null
    return availableLetters.firstOrNull { ContactIndexLetters.indexOf(it) >= position } ?: availableLetters.last()
}
