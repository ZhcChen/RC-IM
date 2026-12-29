package com.redcode.im.androidapp.data.blocked

import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod

object BlockedAPIEndpoint {
    fun list(limit: Int = 50): APIEndpoint =
        APIEndpoint(
            HTTPMethod.GET,
            "/users/blocked",
            queryParams = mapOf("limit" to limit.coerceIn(1, 100).toString()),
        )

    val block = APIEndpoint(HTTPMethod.POST, "/users/blocked")

    fun unblock(userId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.DELETE, "/users/blocked/$userId")
}
