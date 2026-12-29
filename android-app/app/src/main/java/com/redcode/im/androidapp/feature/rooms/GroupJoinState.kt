package com.redcode.im.androidapp.feature.rooms

import com.redcode.im.androidapp.core.model.GroupJoinStatus

enum class GroupJoinError { InvalidId, Connection, Timeout, Unavailable, Failed }

data class GroupJoinState(
    val groupId: String = "",
    val message: String = "",
    val status: GroupJoinStatus? = null,
    val isLoading: Boolean = false,
    val isSubmitting: Boolean = false,
    val error: GroupJoinError? = null,
) {
    val busy: Boolean get() = isLoading || isSubmitting
}
