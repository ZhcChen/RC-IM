package com.redcode.im.androidapp.data.auth

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.ui.i18n.AppText

class HttpAuthRemoteDataSource(
    private val apiClient: APIClient,
    private val deviceName: String? = null,
    private val platform: String? = null,
) : AuthRemoteDataSource {
    override suspend fun register(username: String, password: String, nickname: String): BackendAuthUser =
        apiClient.post<AccountRegistrationRequest, BackendAuthUser>(
            AuthAPIEndpoint.register,
            AccountRegistrationRequest(username = username, password = password, nickname = nickname, deviceName = deviceName, platform = platform),
        )

    override suspend fun login(username: String, password: String): BackendAuthSession =
        apiClient.post<AccountLoginRequest, BackendAuthSession>(
            AuthAPIEndpoint.login,
            AccountLoginRequest(username = username, password = password, deviceName = deviceName, platform = platform),
        )

    override suspend fun me(token: String): BackendAuthUser =
        apiClient.get(AuthAPIEndpoint.me, bearerToken = token)

    override suspend fun refresh(refreshToken: String): BackendAuthSession =
        apiClient.post<RefreshTokenRequest, BackendAuthSession>(
            AuthAPIEndpoint.refresh,
            RefreshTokenRequest(refreshToken = refreshToken),
        )

    override suspend fun updateProfile(token: String, nickname: String): BackendAuthUser =
        apiClient.patch<UpdateProfileRequest, BackendAuthUser>(
            AuthAPIEndpoint.profile,
            UpdateProfileRequest(nickname = nickname),
            bearerToken = token,
        )

    override suspend fun changePassword(token: String, currentPassword: String, newPassword: String) {
        val response =
            apiClient.post<ChangePasswordRequest, ChangePasswordResponse>(
                AuthAPIEndpoint.password,
                ChangePasswordRequest(oldPassword = currentPassword, newPassword = newPassword),
                bearerToken = token,
            )
        require(response.success) { response.message.ifBlank { AppText.string(R.string.g3_password_change_failed) } }
    }

    override suspend fun deactivate(token: String): String {
        val response =
            apiClient.send<AccountDeactivatedResponse>(
                AuthAPIEndpoint.deactivate,
                bearerToken = token,
            )
        require(response.success) { response.message.ifBlank { AppText.string(R.string.g3_deactivate_failed) } }
        return response.message.ifBlank { AppText.string(R.string.g3_deactivate_success) }
    }

    override suspend fun listAuthDevices(token: String): List<BackendAuthDevice> =
        apiClient.get(AuthAPIEndpoint.authDevices, bearerToken = token)

    override suspend fun revokeAuthDevice(token: String, deviceId: String) {
        val response =
            apiClient.send<RevokeAuthDeviceResponse>(
                AuthAPIEndpoint.revokeAuthDevice(deviceId),
                bearerToken = token,
            )
        require(response.success) { response.message.ifBlank { AppText.string(R.string.g3_device_revoke_failed) } }
    }

    override suspend fun loginHistory(token: String, userId: String): List<BackendLoginHistoryRecord> =
        apiClient.get(AuthAPIEndpoint.loginHistory(userId), bearerToken = token)

    override suspend fun updateAvatar(token: String, bytes: ByteArray, contentType: String): BackendAuthUser {
        val direct =
            apiClient.post<AvatarDirectUploadRequest, AvatarDirectUploadResponse>(
                AuthAPIEndpoint.avatarDirectUpload,
                AvatarDirectUploadRequest(contentType = contentType, fileSize = bytes.size),
                bearerToken = token,
            )
        require(direct.success) { direct.message.ifBlank { AppText.string(R.string.g3_avatar_sign_failed) } }
        val key = direct.key?.takeIf { it.isNotBlank() } ?: error("头像上传缺少 object key")
        direct.signature?.let { signature ->
            require(signature.method.equals("PUT", ignoreCase = true)) { AppText.string(R.string.g3_avatar_method_unsupported) }
            apiClient.uploadBytes(
                url = signature.url,
                method = HTTPMethod.PUT,
                headers = signature.headers,
                bytes = bytes,
                contentType = contentType,
            )
        }
        val committed =
            apiClient.post<AvatarUploadCommitRequest, AvatarUploadCommitResponse>(
                AuthAPIEndpoint.avatarCommit,
                AvatarUploadCommitRequest(key = key),
                bearerToken = token,
            )
        require(committed.success) { committed.message.ifBlank { AppText.string(R.string.g3_avatar_commit_failed) } }
        return me(token)
    }
}
