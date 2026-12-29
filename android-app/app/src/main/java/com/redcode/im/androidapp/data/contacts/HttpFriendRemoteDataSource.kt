package com.redcode.im.androidapp.data.contacts

import com.redcode.im.androidapp.network.APIClient

class HttpFriendRemoteDataSource(
    private val apiClient: APIClient,
) : FriendRemoteDataSource {
    override suspend fun searchUsers(keyword: String, token: String, limit: Int): List<BackendUser> {
        val normalized = keyword.trim()
        if (normalized.isBlank()) return emptyList()
        return apiClient.get(FriendAPIEndpoint.searchUsers(normalized, limit), bearerToken = token)
    }

    override suspend fun fetchFriends(token: String): List<BackendFriendInfo> =
        apiClient.get(FriendAPIEndpoint.friends, bearerToken = token)

    override suspend fun sendFriendRequest(targetUserId: String, message: String?, token: String): BackendFriendRequest =
        apiClient.post<CreateFriendRequestPayload, BackendFriendRequest>(
            FriendAPIEndpoint.createFriendRequest,
            CreateFriendRequestPayload(targetUserId = targetUserId.trim(), message = message?.trim()?.takeIf { it.isNotBlank() }),
            bearerToken = token,
        )

    override suspend fun fetchFriendRequests(direction: String?, status: String?, token: String): List<BackendFriendRequest> =
        apiClient.get(FriendAPIEndpoint.friendRequests(direction = direction, status = status), bearerToken = token)

    override suspend fun respondFriendRequest(requestId: String, accept: Boolean, token: String): BackendFriendRequest =
        apiClient.post<RespondFriendRequestPayload, BackendFriendRequest>(
            FriendAPIEndpoint.respondFriendRequest(requestId),
            RespondFriendRequestPayload(action = if (accept) "accept" else "decline"),
            bearerToken = token,
        )

    override suspend fun withdrawFriendRequest(requestId: String, token: String): BackendFriendRequest =
        apiClient.post<kotlinx.serialization.json.JsonObject, BackendFriendRequest>(
            FriendAPIEndpoint.withdrawFriendRequest(requestId),
            kotlinx.serialization.json.JsonObject(emptyMap()),
            bearerToken = token,
        )

    override suspend fun ensurePrivateChat(friendUserId: String, token: String): EnsurePrivateChatResponse =
        apiClient.post<kotlinx.serialization.json.JsonObject, EnsurePrivateChatResponse>(
            FriendAPIEndpoint.ensurePrivateChat(friendUserId),
            kotlinx.serialization.json.JsonObject(emptyMap()),
            bearerToken = token,
        )

    override suspend fun fetchUser(userId: String, token: String): BackendUser =
        apiClient.get(FriendAPIEndpoint.user(userId), bearerToken = token)

    override suspend fun fetchUserCard(userId: String, token: String): BackendUserCard =
        apiClient.get(FriendAPIEndpoint.userCard(userId), bearerToken = token)

    override suspend fun updateFriendRemark(friendUserId: String, remark: String?, token: String): String? =
        apiClient
            .patch<UpdateFriendRemarkRequest, UpdateFriendRemarkResponse>(
                FriendAPIEndpoint.updateFriendRemark(friendUserId),
                UpdateFriendRemarkRequest(remark = remark?.trim()?.takeIf { it.isNotEmpty() }),
                bearerToken = token,
            )
            .remark

    override suspend fun deleteFriend(friendUserId: String, token: String) {
        apiClient.send<DeleteFriendResponse>(FriendAPIEndpoint.deleteFriend(friendUserId), bearerToken = token)
    }
}
