package com.redcode.im.androidapp.data.auth

interface AuthRemoteDataSource {
    suspend fun register(username: String, password: String, nickname: String): BackendAuthUser

    suspend fun login(username: String, password: String): BackendAuthSession

    suspend fun me(token: String): BackendAuthUser

    suspend fun refresh(refreshToken: String): BackendAuthSession

    suspend fun updateProfile(token: String, nickname: String): BackendAuthUser =
        throw UnsupportedOperationException("当前数据源不支持更新个人资料")

    suspend fun changePassword(token: String, currentPassword: String, newPassword: String): Unit =
        throw UnsupportedOperationException("当前数据源不支持修改密码")

    suspend fun deactivate(token: String): String =
        throw UnsupportedOperationException("当前数据源不支持注销账号")

    suspend fun listAuthDevices(token: String): List<BackendAuthDevice> =
        throw UnsupportedOperationException("当前数据源不支持登录设备")

    suspend fun revokeAuthDevice(token: String, deviceId: String): Unit =
        throw UnsupportedOperationException("当前数据源不支持撤销登录设备")

    suspend fun loginHistory(token: String, userId: String): List<BackendLoginHistoryRecord> =
        throw UnsupportedOperationException("当前数据源不支持登录历史")

    suspend fun updateAvatar(token: String, bytes: ByteArray, contentType: String): BackendAuthUser =
        throw UnsupportedOperationException("当前数据源不支持更新头像")
}
