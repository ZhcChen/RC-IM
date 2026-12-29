package com.redcode.im.androidapp.data.qr

import java.time.Instant
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

@Serializable
data class CreateQrSessionResponse(
    val qrId: String,
    val expiresAt: String,
)

@Serializable
data class QrSessionStatusResponse(
    val status: String,
    val loginCode: String? = null,
)

@Serializable
data class ConfirmQrSessionRequest(
    @SerialName("device_name")
    val deviceName: String? = null,
    @SerialName("platform")
    val platform: String? = null,
)

@Serializable
data class QrActionResponse(
    val success: Boolean,
)

fun CreateQrSessionResponse.toDomain(): QrSessionInfo =
    QrSessionInfo(
        qrId = qrId,
        expiresAt = Instant.parse(expiresAt),
    )

fun QrSessionStatusResponse.toDomain(): QrSessionStatusInfo =
    QrSessionStatusInfo(
        status =
            when (status.lowercase()) {
                "pending" -> QrSessionStatus.Pending
                "confirmed" -> QrSessionStatus.Confirmed
                "cancelled" -> QrSessionStatus.Cancelled
                "expired" -> QrSessionStatus.Expired
                else -> QrSessionStatus.Unknown
            },
        loginCode = loginCode,
    )
