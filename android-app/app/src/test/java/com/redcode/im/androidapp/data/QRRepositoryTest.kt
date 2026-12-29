package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.qr.QRRemoteDataSource
import com.redcode.im.androidapp.data.qr.QrSessionInfo
import com.redcode.im.androidapp.data.qr.QrSessionStatus
import com.redcode.im.androidapp.data.qr.QrSessionStatusInfo
import com.redcode.im.androidapp.data.qr.RemoteQRRepository
import java.time.Instant
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Test

class QRRepositoryTest {
    @Test
    fun remoteConfirm_usesSessionAccessToken() =
        runTest {
            val remote = RecordingQRRemoteDataSource()
            val repository =
                RemoteQRRepository(
                    remoteDataSource = remote,
                    session = MutableStateFlow(session()),
                )

            repository.confirm(
                qrId = QR_ID,
                deviceName = "Pixel 8 Pro",
                platform = "android",
            )

            assertEquals("access-token", remote.lastConfirmToken)
            assertEquals(QR_ID, remote.lastConfirmQrId)
            assertEquals("Pixel 8 Pro", remote.lastConfirmDeviceName)
            assertEquals("android", remote.lastConfirmPlatform)
        }

    @Test
    fun remoteConfirm_requiresLogin() =
        runTest {
            val repository =
                RemoteQRRepository(
                    remoteDataSource = RecordingQRRemoteDataSource(),
                    session = MutableStateFlow(null),
                )

            val error =
                assertThrows(IllegalStateException::class.java) {
                    kotlinx.coroutines.runBlocking { repository.confirm(QR_ID) }
                }

            assertEquals("请先登录", error.message)
        }

    @Test
    fun remoteStatusAndCancel_rejectBlankQrId() =
        runTest {
            val repository =
                RemoteQRRepository(
                    remoteDataSource = RecordingQRRemoteDataSource(),
                    session = MutableStateFlow(session()),
                )

            val statusError =
                assertThrows(IllegalArgumentException::class.java) {
                    kotlinx.coroutines.runBlocking { repository.sessionStatus("  ") }
                }
            val cancelError =
                assertThrows(IllegalArgumentException::class.java) {
                    kotlinx.coroutines.runBlocking { repository.cancel("") }
                }

            assertEquals("二维码会话不存在", statusError.message)
            assertEquals("二维码会话不存在", cancelError.message)
        }

    private fun session(): AuthSession =
        AuthSession(
            user = AuthUser(id = "user-1", accountName = "tester", displayName = "Tester"),
            tokens = TokenPair(accessToken = "access-token", refreshToken = "refresh-token"),
        )

    private class RecordingQRRemoteDataSource : QRRemoteDataSource {
        var lastConfirmToken: String? = null
        var lastConfirmQrId: String? = null
        var lastConfirmDeviceName: String? = null
        var lastConfirmPlatform: String? = null

        override suspend fun createSession(): QrSessionInfo =
            QrSessionInfo(qrId = QR_ID, expiresAt = Instant.parse("2026-08-10T08:00:00Z"))

        override suspend fun sessionStatus(qrId: String): QrSessionStatusInfo =
            QrSessionStatusInfo(status = QrSessionStatus.Pending)

        override suspend fun cancel(qrId: String) = Unit

        override suspend fun confirm(
            token: String,
            qrId: String,
            deviceName: String?,
            platform: String?,
        ) {
            lastConfirmToken = token
            lastConfirmQrId = qrId
            lastConfirmDeviceName = deviceName
            lastConfirmPlatform = platform
        }
    }

    private companion object {
        const val QR_ID = "11111111-1111-4111-8111-111111111111"
    }
}
