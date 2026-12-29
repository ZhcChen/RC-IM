package com.redcode.im.androidapp.data.qr

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.ui.i18n.AppText

class HttpQRRemoteDataSource(
    private val apiClient: APIClient,
) : QRRemoteDataSource {
    override suspend fun createSession(): QrSessionInfo =
        apiClient
            .post<Unit, CreateQrSessionResponse>(QRAPIEndpoint.createSession, Unit)
            .toDomain()

    override suspend fun sessionStatus(qrId: String): QrSessionStatusInfo =
        apiClient
            .get<QrSessionStatusResponse>(QRAPIEndpoint.session(qrId))
            .toDomain()

    override suspend fun cancel(qrId: String) {
        val response =
            apiClient.post<Unit, QrActionResponse>(
                QRAPIEndpoint.cancel(qrId),
                Unit,
            )
        require(response.success) { AppText.string(R.string.g3_qr_cancel_failed) }
    }

    override suspend fun confirm(
        token: String,
        qrId: String,
        deviceName: String?,
        platform: String?,
    ) {
        val response =
            apiClient.post<ConfirmQrSessionRequest, QrActionResponse>(
                QRAPIEndpoint.confirm(qrId),
                ConfirmQrSessionRequest(
                    deviceName = deviceName?.trim()?.takeIf { it.isNotEmpty() },
                    platform = platform?.trim()?.takeIf { it.isNotEmpty() },
                ),
                bearerToken = token,
            )
        require(response.success) { AppText.string(R.string.g3_qr_confirm_failed) }
    }
}
