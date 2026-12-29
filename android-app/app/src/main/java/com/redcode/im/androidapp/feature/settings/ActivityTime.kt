package com.redcode.im.androidapp.feature.settings

import java.time.Duration
import java.time.Instant
import java.time.OffsetDateTime
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

internal fun formatActivityTime(value: String): String =
    runCatching {
        val instant = OffsetDateTime.parse(value).toInstant()
        val seconds = Duration.between(instant, Instant.now()).seconds
        when {
            seconds < 60 -> AppText.string(R.string.g2_just_now)
            seconds < 3_600 -> AppText.string(R.string.g2_minutes_ago, seconds / 60)
            seconds < 86_400 -> AppText.string(R.string.g2_hours_ago, seconds / 3_600)
            seconds < 172_800 -> AppText.string(R.string.g2_yesterday)
            else ->
                instant
                    .atZone(ZoneId.systemDefault())
                    .format(DateTimeFormatter.ofPattern("MM-dd HH:mm"))
        }
    }.getOrDefault(value)
