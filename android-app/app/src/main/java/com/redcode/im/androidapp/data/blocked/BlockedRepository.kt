package com.redcode.im.androidapp.data.blocked

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.BlockedUser
import kotlinx.coroutines.flow.StateFlow

interface BlockedRepository {
    val session: StateFlow<AuthSession?>

    suspend fun listBlocked(): List<BlockedUser>

    suspend fun blockUser(userId: String)

    suspend fun unblockUser(userId: String)
}
