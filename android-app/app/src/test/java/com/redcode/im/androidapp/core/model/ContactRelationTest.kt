package com.redcode.im.androidapp.core.model

import org.junit.Assert.assertEquals
import org.junit.Test

class ContactRelationTest {
    @Test
    fun resolvesRelationshipWithSelfAndFriendTakingPrecedence() {
        val userId = "user-1"
        val friend = Contact(userId = userId, accountName = "user", displayName = "User")
        val outgoing =
            FriendRequest(
                id = "request-1",
                status = FriendRequestStatus.Pending,
                counterpartyUserId = userId,
                counterpartyDisplayName = "User",
                isIncoming = false,
            )

        assertEquals(
            ContactRelation.Self,
            resolveContactRelation(userId, userId, listOf(friend), emptyList(), listOf(outgoing)),
        )
        assertEquals(
            ContactRelation.Friend,
            resolveContactRelation(userId, "user-2", listOf(friend), emptyList(), listOf(outgoing)),
        )
    }

    @Test
    fun resolvesIncomingAndOutgoingPendingRequests() {
        val userId = "user-1"
        val incoming =
            FriendRequest(
                id = "incoming-1",
                status = FriendRequestStatus.Pending,
                counterpartyUserId = userId,
                counterpartyDisplayName = "User",
                isIncoming = true,
            )
        val outgoing = incoming.copy(id = "outgoing-1", isIncoming = false)

        assertEquals(
            ContactRelation.IncomingPending,
            resolveContactRelation(userId, "user-2", emptyList(), listOf(incoming), emptyList()),
        )
        assertEquals(
            ContactRelation.OutgoingPending,
            resolveContactRelation(userId, "user-2", emptyList(), emptyList(), listOf(outgoing)),
        )
    }
}
