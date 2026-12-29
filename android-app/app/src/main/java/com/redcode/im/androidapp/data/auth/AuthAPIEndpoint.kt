package com.redcode.im.androidapp.data.auth

import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod

object AuthAPIEndpoint {
    val register = APIEndpoint(HTTPMethod.POST, "/auth/register")
    val login = APIEndpoint(HTTPMethod.POST, "/auth/login")
    val me = APIEndpoint(HTTPMethod.GET, "/auth/me")
    val refresh = APIEndpoint(HTTPMethod.POST, "/auth/refresh")
    val profile = APIEndpoint(HTTPMethod.PATCH, "/users/me")
    val password = APIEndpoint(HTTPMethod.POST, "/users/me/password")
    val deactivate = APIEndpoint(HTTPMethod.DELETE, "/users/me")
    val authDevices = APIEndpoint(HTTPMethod.GET, "/auth/devices")
    val avatarDirectUpload = APIEndpoint(HTTPMethod.POST, "/users/me/avatar/direct-upload")
    val avatarCommit = APIEndpoint(HTTPMethod.POST, "/users/me/avatar/commit")

    fun revokeAuthDevice(deviceId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.POST, "/auth/devices/$deviceId/revoke")

    fun loginHistory(userId: String): APIEndpoint =
        APIEndpoint(
            HTTPMethod.GET,
            "/users/$userId/activity/login-history",
            queryParams = mapOf("limit" to LOGIN_HISTORY_LIMIT),
        )

    private const val LOGIN_HISTORY_LIMIT = "50"
}
