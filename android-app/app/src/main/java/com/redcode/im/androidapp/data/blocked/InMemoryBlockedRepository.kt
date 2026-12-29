package com.redcode.im.androidapp.data.blocked

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.BlockedUser
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update

class InMemoryBlockedRepository(
    initialUsers: List<BlockedUser> = emptyList(),
) : BlockedRepository {
    private val _session = MutableStateFlow<AuthSession?>(null)
    override val session: StateFlow<AuthSession?> = _session.asStateFlow()

    private val _users = MutableStateFlow(initialUsers)

    override suspend fun listBlocked(): List<BlockedUser> = _users.value

    override suspend fun blockUser(userId: String) {
        _users.update { users ->
            if (users.any { it.userId == userId }) {
                users
            } else {
                users + BlockedUser(userId = userId, username = userId)
            }
        }
    }

    override suspend fun unblockUser(userId: String) {
        _users.update { users -> users.filterNot { it.userId == userId } }
    }
}
