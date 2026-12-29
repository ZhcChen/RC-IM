package com.redcode.im.androidapp.data.push

import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import java.net.URLEncoder
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

/** 服务端推送设备接口（api/src/handlers/push.rs）。 */
interface PushDeviceApi {
    suspend fun register(accessToken: String, deviceId: String, deviceToken: String)

    suspend fun unregister(accessToken: String, deviceId: String)
}

object PushAPIEndpoint {
    const val PLATFORM = "android"
    const val CHANNEL = "fcm"

    val devices = APIEndpoint(HTTPMethod.POST, "/push/devices")

    fun unregisterDevice(deviceId: String): APIEndpoint =
        APIEndpoint(HTTPMethod.DELETE, "/push/devices/" + URLEncoder.encode(deviceId.trim(), "UTF-8"))
}

@Serializable
data class RegisterPushDeviceRequest(
    @SerialName("device_id") val deviceId: String,
    val platform: String,
    val channel: String,
    @SerialName("device_token") val deviceToken: String,
)

@Serializable
data class RegisterPushDeviceResponse(
    val success: Boolean = false,
    val message: String = "",
    @SerialName("device_id") val deviceId: String = "",
)

class HttpPushDeviceApi(
    private val apiClient: APIClient,
) : PushDeviceApi {
    override suspend fun register(accessToken: String, deviceId: String, deviceToken: String) {
        val response =
            apiClient.post<RegisterPushDeviceRequest, RegisterPushDeviceResponse>(
                PushAPIEndpoint.devices,
                RegisterPushDeviceRequest(
                    deviceId = deviceId,
                    platform = PushAPIEndpoint.PLATFORM,
                    channel = PushAPIEndpoint.CHANNEL,
                    deviceToken = deviceToken,
                ),
                bearerToken = accessToken,
            )
        check(response.success) { "推送设备注册未成功" }
    }

    override suspend fun unregister(accessToken: String, deviceId: String) {
        apiClient.sendNoResponse(PushAPIEndpoint.unregisterDevice(deviceId), bearerToken = accessToken)
    }
}
