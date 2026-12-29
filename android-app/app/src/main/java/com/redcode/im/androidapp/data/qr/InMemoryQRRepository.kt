package com.redcode.im.androidapp.data.qr

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import java.time.Instant
import java.util.UUID

class InMemoryQRRepository(
    private val now: () -> Instant = Instant::now,
) : QRRepository {
    private val sessions = mutableMapOf<String, InMemoryQrSession>()

    override suspend fun createSession(): QrSessionInfo {
        val qrId = UUID.randomUUID().toString()
        val session =
            InMemoryQrSession(
                qrId = qrId,
                status = QrSessionStatus.Pending,
                expiresAt = now().plusSeconds(5 * 60),
            )
        sessions[qrId] = session
        return QrSessionInfo(qrId = qrId, expiresAt = session.expiresAt)
    }

    override suspend fun sessionStatus(qrId: String): QrSessionStatusInfo {
        val session = sessions[qrId] ?: error(AppText.string(R.string.g3_qr_session_not_found))
        val status =
            if (session.status == QrSessionStatus.Pending && session.expiresAt <= now()) {
                QrSessionStatus.Expired
            } else {
                session.status
            }
        return QrSessionStatusInfo(status = status, loginCode = if (status == QrSessionStatus.Confirmed) session.loginCode else null)
    }

    override suspend fun cancel(qrId: String) {
        val session = sessions[qrId] ?: error(AppText.string(R.string.g3_qr_session_not_found))
        require(session.status == QrSessionStatus.Pending) { AppText.string(R.string.g3_qr_processed_cannot_cancel) }
        require(session.expiresAt > now()) { AppText.string(R.string.g3_qr_expired_retry) }
        sessions[qrId] = session.copy(status = QrSessionStatus.Cancelled)
    }

    override suspend fun confirm(
        qrId: String,
        deviceName: String?,
        platform: String?,
    ) {
        val session = sessions[qrId] ?: error(AppText.string(R.string.g3_qr_session_not_found))
        require(session.status == QrSessionStatus.Pending) { AppText.string(R.string.g3_qr_processed_refresh) }
        require(session.expiresAt > now()) { AppText.string(R.string.g3_qr_expired_retry) }
        sessions[qrId] =
            session.copy(
                status = QrSessionStatus.Confirmed,
                loginCode = "login-code-$qrId",
                deviceName = deviceName,
                platform = platform,
            )
    }

    data class InMemoryQrSession(
        val qrId: String,
        val status: QrSessionStatus,
        val expiresAt: Instant,
        val loginCode: String? = null,
        val deviceName: String? = null,
        val platform: String? = null,
    )
}
