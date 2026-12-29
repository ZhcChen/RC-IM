package com.redcode.im.androidapp.data.qr

import java.time.Instant

enum class QrSessionStatus {
    Pending,
    Confirmed,
    Cancelled,
    Expired,
    Unknown,
}

data class QrSessionInfo(
    val qrId: String,
    val expiresAt: Instant,
)

data class QrSessionStatusInfo(
    val status: QrSessionStatus,
    val loginCode: String? = null,
)
