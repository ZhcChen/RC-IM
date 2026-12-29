package com.redcode.im.androidapp.data.presence

import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

object PresenceAPIEndpoint {
    val query = APIEndpoint(HTTPMethod.POST, "/users/presence")
}

@Serializable
data class PresenceQueryRequest(
    @SerialName("user_ids") val userIds: List<String>,
)

@Serializable
data class PresenceQueryResponse(
    val presence: List<UserPresenceDTO> = emptyList(),
)

@Serializable
data class UserPresenceDTO(
    @SerialName("user_id") val userId: String,
    val online: Boolean = false,
    @SerialName("last_seen_at") val lastSeenAt: String? = null,
    /**
     * 011 FR-024：对方隐藏最后在线时间时的模糊档位（`recently` / `within_week` / `within_month` / `long_ago`），
     * 此时 `online=false`、`last_seen_at=null`；可见时或旧服务端不返回。
     */
    @SerialName("last_seen_bucket") val lastSeenBucket: String? = null,
)

fun interface PresenceRemoteDataSource {
    /** 查询一批（≤200）用户的在线状态；无权查看的 id 不在结果里。 */
    suspend fun query(token: String, userIds: List<String>): List<UserPresenceDTO>
}

class HttpPresenceRemoteDataSource(
    private val apiClient: APIClient,
) : PresenceRemoteDataSource {
    override suspend fun query(token: String, userIds: List<String>): List<UserPresenceDTO> =
        apiClient.post<PresenceQueryRequest, PresenceQueryResponse>(
            PresenceAPIEndpoint.query,
            PresenceQueryRequest(userIds),
            bearerToken = token,
        ).presence
}
