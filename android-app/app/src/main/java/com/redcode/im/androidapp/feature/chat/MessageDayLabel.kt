package com.redcode.im.androidapp.feature.chat

import java.time.LocalDate
import java.time.format.DateTimeFormatter
import java.util.Locale

internal fun messageDayLabel(
    day: LocalDate,
    today: LocalDate,
    locale: Locale,
    todayLabel: String,
    yesterdayLabel: String,
    dayBeforeYesterdayLabel: String,
): String = when (day) {
    today -> todayLabel
    today.minusDays(1) -> yesterdayLabel
    today.minusDays(2) -> dayBeforeYesterdayLabel
    else -> day.format(DateTimeFormatter.ofPattern("MMM d", locale))
}
