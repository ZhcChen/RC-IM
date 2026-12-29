package com.redcode.im.androidapp.data.qr

interface QRRemoteDataSource {
    suspend fun createSession(): QrSessionInfo

    suspend fun sessionStatus(qrId: String): QrSessionStatusInfo

    suspend fun cancel(qrId: String)

    suspend fun confirm(
        token: String,
        qrId: String,
        deviceName: String?,
        platform: String?,
    )
}
