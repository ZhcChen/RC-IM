package com.redcode.im.androidapp.data.blocked

import com.redcode.im.androidapp.network.APIClient
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put

class HttpBlockedRemoteDataSource(
    private val apiClient: APIClient,
) : BlockedRemoteDataSource {
    override suspend fun listBlocked(token: String, limit: Int): List<BackendBlockedUserInfo> =
        apiClient.get<ListBlockedResponse>(BlockedAPIEndpoint.list(limit), bearerToken = token).items

    override suspend fun blockUser(token: String, userId: String) {
        apiClient.postNoResponse<JsonObject>(
            endpoint = BlockedAPIEndpoint.block,
            body =
                buildJsonObject {
                    put("user_id", userId)
                },
            bearerToken = token,
        )
    }

    override suspend fun unblockUser(token: String, userId: String) {
        apiClient.sendNoResponse(
            endpoint = BlockedAPIEndpoint.unblock(userId),
            bearerToken = token,
        )
    }
}
