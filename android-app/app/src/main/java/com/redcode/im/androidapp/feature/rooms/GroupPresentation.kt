package com.redcode.im.androidapp.feature.rooms

import androidx.compose.runtime.Composable
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.appString
import java.time.Instant
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.time.format.FormatStyle

@Composable
internal fun groupMemberName(state: GroupManagementUiState, userId: String): String =
    state.members.firstOrNull { it.userId == userId }?.let { state.memberLabel(it).primary }
        ?: state.memberRemarks[userId]
        ?: state.contacts.firstOrNull { it.userId == userId }?.displayName
        ?: appString(R.string.group_member_unknown, userId.takeLast(8))

internal fun groupTime(time: Instant?): String =
    time?.let {
        DateTimeFormatter.ofLocalizedDateTime(FormatStyle.SHORT)
            .withZone(ZoneId.systemDefault()).format(it)
    }.orEmpty()

/** 解散群聊前要求输入群名称确认：忽略首尾空白，名称为空的群不允许通过。 */
internal fun dissolveConfirmationMatches(typed: String, roomName: String): Boolean =
    roomName.isNotBlank() && typed.trim() == roomName.trim()
