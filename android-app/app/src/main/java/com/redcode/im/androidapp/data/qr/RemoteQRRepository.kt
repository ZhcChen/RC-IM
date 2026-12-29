package com.redcode.im.androidapp.data.qr

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.coroutines.flow.StateFlow

class RemoteQRRepository(
    private val remoteDataSource: QRRemoteDataSource,
    private val session: StateFlow<AuthSession?>,
) : QRRepository {
    override suspend fun createSession(): QrSessionInfo =
        remoteDataSource.createSession()

    override suspend fun sessionStatus(qrId: String): QrSessionStatusInfo {
        require(qrId.isNotBlank()) { AppText.string(R.string.g3_qr_code_session_missing) }
        return remoteDataSource.sessionStatus(qrId)
    }

    override suspend fun cancel(qrId: String) {
        require(qrId.isNotBlank()) { AppText.string(R.string.g3_qr_code_session_missing) }
        remoteDataSource.cancel(qrId)
    }

    override suspend fun confirm(
        qrId: String,
        deviceName: String?,
        platform: String?,
    ) {
        require(qrId.isNotBlank()) { AppText.string(R.string.g3_qr_code_session_missing) }
        val token =
            session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
                ?: throw IllegalStateException(AppText.string(R.string.g3_login_first))
        remoteDataSource.confirm(
            token = token,
            qrId = qrId,
            deviceName = deviceName,
            platform = platform,
        )
    }
}
