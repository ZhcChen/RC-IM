package com.redcode.im.androidapp.feature.rooms

import com.redcode.im.androidapp.core.model.GroupInvitation
import com.redcode.im.androidapp.core.model.GroupInvitationStatus
import org.junit.Assert.assertEquals
import org.junit.Test

class PendingInvitationCountTest {
    private fun inv(id: String, status: GroupInvitationStatus) =
        GroupInvitation(id = id, roomId = "r", inviterId = "u", inviteeId = "me", status = status)

    @Test
    fun countsOnlyPending() {
        val list =
            listOf(
                inv("1", GroupInvitationStatus.Pending),
                inv("2", GroupInvitationStatus.Accepted),
                inv("3", GroupInvitationStatus.Pending),
                inv("4", GroupInvitationStatus.Expired),
            )
        assertEquals(2, countPendingInvitations(list))
        assertEquals(0, countPendingInvitations(emptyList()))
    }
}
