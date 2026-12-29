package com.redcode.im.androidapp.feature.chat

import java.time.LocalDate
import java.util.Locale
import org.junit.Assert.assertEquals
import org.junit.Test

class MessageDayLabelTest {
    @Test
    fun relativeDays_useSuppliedApplicationTranslations() {
        val today = LocalDate.of(2026, 10, 9)
        assertEquals("今天", label(today, today))
        assertEquals("昨天", label(today.minusDays(1), today))
        assertEquals("前天", label(today.minusDays(2), today))
        assertEquals("10月 6", label(today.minusDays(3), today))
    }

    @Test
    fun relativeDays_crossYearAndLeapDayBoundaries() {
        val newYear = LocalDate.of(2026, 1, 1)
        assertEquals("昨天", label(LocalDate.of(2025, 12, 31), newYear))
        assertEquals("前天", label(LocalDate.of(2025, 12, 30), newYear))
        val march = LocalDate.of(2024, 3, 1)
        assertEquals("昨天", label(LocalDate.of(2024, 2, 29), march))
        assertEquals("前天", label(LocalDate.of(2024, 2, 28), march))
    }

    @Test
    fun historicalDate_usesApplicationLocaleDespiteDifferentSystemLocale() {
        val original = Locale.getDefault()
        try {
            Locale.setDefault(Locale.US)
            assertEquals("10月 6", label(LocalDate.of(2026, 10, 6), LocalDate.of(2026, 10, 9)))
            Locale.setDefault(Locale.SIMPLIFIED_CHINESE)
            assertEquals(
                "Oct 6",
                messageDayLabel(
                    LocalDate.of(2026, 10, 6), LocalDate.of(2026, 10, 9), Locale.ENGLISH,
                    "Today", "Yesterday", "2 days ago",
                ),
            )
        } finally {
            Locale.setDefault(original)
        }
    }

    private fun label(day: LocalDate, today: LocalDate): String = messageDayLabel(
        day, today, Locale.SIMPLIFIED_CHINESE, "今天", "昨天", "前天",
    )
}
