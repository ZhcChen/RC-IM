package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.data.qr.InMemoryQRRepository
import com.redcode.im.androidapp.data.qr.QRRepository
import com.redcode.im.androidapp.data.qr.QrSessionStatusInfo
import com.redcode.im.androidapp.feature.discover.QrConfirmPhase
import com.redcode.im.androidapp.feature.discover.QrLoginConfirmViewModel
import java.time.Instant
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class QrLoginConfirmViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun loadsPendingAndConfirms() =
        runTest {
            val repository = InMemoryQRRepository()
            val session = repository.createSession()
            val viewModel = QrLoginConfirmViewModel(repository, session.qrId)
            advanceUntilIdle()
            assertEquals(QrConfirmPhase.Pending, viewModel.uiState.value.phase)

            viewModel.confirm(deviceName = "Pixel 8 Pro", platform = "android")
            advanceUntilIdle()

            assertEquals(QrConfirmPhase.Confirmed, viewModel.uiState.value.phase)
        }

    @Test
    fun rejectsSession() =
        runTest {
            val repository = InMemoryQRRepository()
            val session = repository.createSession()
            val viewModel = QrLoginConfirmViewModel(repository, session.qrId)
            advanceUntilIdle()

            viewModel.reject()
            advanceUntilIdle()

            assertEquals(QrConfirmPhase.Rejected, viewModel.uiState.value.phase)
        }

    @Test
    fun confirmFailureKeepsPendingForRetry() =
        runTest {
            val repository = FailingConfirmRepository()
            val session = repository.createSession()
            val viewModel = QrLoginConfirmViewModel(repository, session.qrId)
            advanceUntilIdle()
            assertEquals(QrConfirmPhase.Pending, viewModel.uiState.value.phase)

            viewModel.confirm()
            advanceUntilIdle()

            assertEquals(QrConfirmPhase.Pending, viewModel.uiState.value.phase)
            assertEquals("确认失败，请重试", viewModel.uiState.value.errorMessage)
            assertEquals(false, viewModel.uiState.value.isSubmitting)
        }

    @Test
    fun expiredSessionShowsExpired() =
        runTest {
            var now = Instant.parse("2026-08-10T08:00:00Z")
            val repository = InMemoryQRRepository(now = { now })
            val session = repository.createSession()
            now = now.plusSeconds(301)
            val viewModel = QrLoginConfirmViewModel(repository, session.qrId)
            advanceUntilIdle()

            assertEquals(QrConfirmPhase.Expired, viewModel.uiState.value.phase)
        }

    @Test
    fun loadFailureShowsErrorState() =
        runTest {
            val viewModel = QrLoginConfirmViewModel(FailingStatusRepository("网络不可用"), "11111111-1111-4111-8111-111111111111")
            advanceUntilIdle()

            assertEquals(QrConfirmPhase.Error, viewModel.uiState.value.phase)
            assertEquals("网络不可用", viewModel.uiState.value.errorMessage)
        }

    private class FailingConfirmRepository : QRRepository {
        private val inner = InMemoryQRRepository()

        override suspend fun createSession() = inner.createSession()

        override suspend fun sessionStatus(qrId: String): QrSessionStatusInfo =
            inner.sessionStatus(qrId)

        override suspend fun cancel(qrId: String) = inner.cancel(qrId)

        override suspend fun confirm(
            qrId: String,
            deviceName: String?,
            platform: String?,
        ) {
            throw IllegalArgumentException("确认失败，请重试")
        }
    }

    private class FailingStatusRepository(
        private val failureMessage: String,
    ) : QRRepository {
        override suspend fun createSession() = error("not used")

        override suspend fun sessionStatus(qrId: String): QrSessionStatusInfo =
            throw IllegalArgumentException(failureMessage)

        override suspend fun cancel(qrId: String) = Unit

        override suspend fun confirm(
            qrId: String,
            deviceName: String?,
            platform: String?,
        ) = Unit
    }
}
