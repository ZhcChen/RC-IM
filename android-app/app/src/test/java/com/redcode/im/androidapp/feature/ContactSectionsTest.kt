package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.feature.contacts.ContactIndexLetters
import com.redcode.im.androidapp.feature.contacts.NameLatinizer
import com.redcode.im.androidapp.feature.contacts.contactSectionLetter
import com.redcode.im.androidapp.feature.contacts.groupContactsBySection
import com.redcode.im.androidapp.feature.contacts.resolveIndexTarget
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class ContactSectionsTest {
    private val pinyin =
        NameLatinizer { name ->
            name.map {
                when (it) {
                    '周' -> "zhou"
                    '王' -> "wang"
                    '李' -> "li"
                    else -> it.toString()
                }
            }.joinToString("")
        }

    private fun contact(id: String, name: String) = Contact(userId = id, accountName = id, displayName = name)

    @Test
    fun lettersCoverAlphabetAndHashLast() {
        assertEquals(27, ContactIndexLetters.size)
        assertEquals("A", ContactIndexLetters.first())
        assertEquals("#", ContactIndexLetters.last())
    }

    @Test
    fun latinNamesUseUppercaseFirstLetter() {
        assertEquals("A", contactSectionLetter("alice", NameLatinizer.Identity))
        assertEquals("B", contactSectionLetter("  Bob", NameLatinizer.Identity))
    }

    @Test
    fun hanNamesUseLatinizedInitial() {
        assertEquals("Z", contactSectionLetter("周杰", pinyin))
        assertEquals("W", contactSectionLetter("王", pinyin))
    }

    @Test
    fun digitsSymbolsBlankAndUnconvertedHanFallBackToHash() {
        assertEquals("#", contactSectionLetter("123", NameLatinizer.Identity))
        assertEquals("#", contactSectionLetter("_x", NameLatinizer.Identity))
        assertEquals("#", contactSectionLetter("   ", NameLatinizer.Identity))
        assertEquals("#", contactSectionLetter("", NameLatinizer.Identity))
        assertEquals("#", contactSectionLetter("赵", NameLatinizer.Identity))
    }

    @Test
    fun failingLatinizerDoesNotCrashAndFallsBackToRawName() {
        val broken = NameLatinizer { error("icu unavailable") }
        assertEquals("A", contactSectionLetter("amy", broken))
        assertEquals("#", contactSectionLetter("赵", broken))
    }

    @Test
    fun groupsSortLettersAlphabeticallyWithHashLastAndSortWithinGroup() {
        val sections =
            groupContactsBySection(
                listOf(
                    contact("1", "周二"),
                    contact("2", "9号"),
                    contact("3", "王五"),
                    contact("4", "周一"),
                    contact("5", "李四"),
                ),
                pinyin,
            )
        assertEquals(listOf("L", "W", "Z", "#"), sections.map { it.first })
        // 周二 → zhou二，周一 → zhou一，按拉丁串排序，二(U+4E8C) 在 一(U+4E00) 之后
        assertEquals(listOf("4", "1"), sections.first { it.first == "Z" }.second.map { it.userId })
    }

    @Test
    fun emptyContactsHaveNoSections() {
        assertEquals(emptyList<Any>(), groupContactsBySection(emptyList(), pinyin))
    }

    @Test
    fun indexTargetFallsForwardToNextAvailableLetter() {
        val available = listOf("A", "L", "Z", "#")
        assertEquals("L", resolveIndexTarget("H", available))
        assertEquals("A", resolveIndexTarget("A", available))
        assertEquals("#", resolveIndexTarget("#", available))
    }

    @Test
    fun indexTargetPastLastLetterUsesLastSectionAndInvalidInputIsNull() {
        assertEquals("L", resolveIndexTarget("Z", listOf("A", "L")))
        assertNull(resolveIndexTarget("H", emptyList()))
        assertNull(resolveIndexTarget("1", listOf("A")))
    }
}
