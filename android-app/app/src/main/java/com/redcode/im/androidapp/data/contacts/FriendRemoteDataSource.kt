package com.redcode.im.androidapp.data.contacts

interface FriendRemoteDataSource {
    suspend fun searchUsers(keyword: String, token: String, limit: Int = 20): List<BackendUser>

    suspend fun fetchFriends(token: String): List<BackendFriendInfo>

    suspend fun sendFriendRequest(targetUserId: String, message: String?, token: String): BackendFriendRequest

    suspend fun fetchFriendRequests(direction: String? = null, status: String? = null, token: String): List<BackendFriendRequest>

    suspend fun respondFriendRequest(requestId: String, accept: Boolean, token: String): BackendFriendRequest

    suspend fun withdrawFriendRequest(requestId: String, token: String): BackendFriendRequest

    suspend fun ensurePrivateChat(friendUserId: String, token: String): EnsurePrivateChatResponse

    suspend fun fetchUser(userId: String, token: String): BackendUser

    /** `GET /users/{id}/card`：扫码加好友用的最小公开名片（陌生人可查）。默认回退到 [fetchUser]，供测试替身使用。 */
    suspend fun fetchUserCard(userId: String, token: String): BackendUserCard =
        fetchUser(userId, token).let {
            BackendUserCard(id = it.id, nickname = it.nickname, username = it.username, avatarUrl = it.avatarUrl)
        }

    suspend fun updateFriendRemark(friendUserId: String, remark: String?, token: String): String?

    suspend fun deleteFriend(friendUserId: String, token: String)
}
