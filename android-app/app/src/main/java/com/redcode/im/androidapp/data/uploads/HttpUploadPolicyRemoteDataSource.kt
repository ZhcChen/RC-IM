package com.redcode.im.androidapp.data.uploads

import com.redcode.im.androidapp.network.APIClient

/**
 * GET /system/upload-policy 位于鉴权路由组内，必须携带当前登录 token，否则服务端返回 401
 * （此前未带 token，导致客户端预检策略始终取不到、静默退化为“无本地预检”）。
 */
class HttpUploadPolicyRemoteDataSource(
    private val apiClient: APIClient,
    private val accessToken: () -> String? = { null },
) : UploadPolicyRemoteDataSource {
    override suspend fun getUploadPolicy(): UploadPolicy =
        apiClient.get<BackendUploadPolicy>(UploadPolicyAPIEndpoint.get(), bearerToken = accessToken()).toDomain()
}
