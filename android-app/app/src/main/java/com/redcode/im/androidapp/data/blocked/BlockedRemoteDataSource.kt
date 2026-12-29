package com.redcode.im.androidapp.data.blocked

interface BlockedRemoteDataSource {
    suspend fun listBlocked(token: String, limit: Int = 50): List<BackendBlockedUserInfo>

    suspend fun blockUser(token: String, userId: String)

    suspend fun unblockUser(token: String, userId: String)
}
