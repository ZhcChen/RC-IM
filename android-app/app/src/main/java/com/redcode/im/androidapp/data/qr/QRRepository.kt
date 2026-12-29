package com.redcode.im.androidapp.data.qr

interface QRRepository {
    suspend fun createSession(): QrSessionInfo

    suspend fun sessionStatus(qrId: String): QrSessionStatusInfo

    suspend fun cancel(qrId: String)

    suspend fun confirm(
        qrId: String,
        deviceName: String? = null,
        platform: String? = null,
    )
}
