package com.redcode.im.androidapp.core.model

enum class ContactRelation {
    Self,
    Friend,
    IncomingPending,
    OutgoingPending,
    None,
}

fun resolveContactRelation(
    userId: String,
    currentUserId: String,
    contacts: Collection<Contact>,
    incomingRequests: Collection<FriendRequest>,
    outgoingRequests: Collection<FriendRequest>,
): ContactRelation {
    if (userId.isBlank()) return ContactRelation.None
    if (currentUserId.isNotBlank() && userId == currentUserId) return ContactRelation.Self
    if (contacts.any { it.userId == userId }) return ContactRelation.Friend
    if (incomingRequests.any { it.isIncoming && it.status == FriendRequestStatus.Pending && it.counterpartyUserId == userId }) {
        return ContactRelation.IncomingPending
    }
    if (outgoingRequests.any { !it.isIncoming && it.status == FriendRequestStatus.Pending && it.counterpartyUserId == userId }) {
        return ContactRelation.OutgoingPending
    }
    return ContactRelation.None
}
