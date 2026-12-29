package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.contacts.UserCard
import com.redcode.im.androidapp.data.qr.InMemoryQRRepository
import com.redcode.im.androidapp.data.qr.UserQrRepository
import com.redcode.im.androidapp.data.qr.UserQrToken
import com.redcode.im.androidapp.feature.discover.QrCodeDecoder
import com.redcode.im.androidapp.feature.discover.ScanErrorKind
import com.redcode.im.androidapp.feature.discover.ScanPhase
import com.redcode.im.androidapp.feature.discover.ScanViewModel
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Rule
import org.junit.Test

/** 019 FR-023：扫码解析令牌 / 旧码过渡，失效码提示“二维码已失效”。 */
@OptIn(ExperimentalCoroutinesApi::class)
class ScanUserQrTokenTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private val token = "AbCdEfGhIjKlMnOpQrSt_-"
    private val legacyId = "11111111-1111-4111-8111-111111111111"

    @Test
    fun tokenQrLoadsCardByToken() =
        runTest {
            val qr = FakeUserQrRepository()
            val viewModel = ScanViewModel(InMemoryQRRepository(), InMemoryContactsRepository(), currentUserId = "me", userQrRepository = qr)

            viewModel.onDecodedText("https://www.imchatly.com/u/$token")
            advanceUntilIdle()

            assertEquals(listOf("token:$token"), qr.calls)
            assertEquals(ScanPhase.Recognized, viewModel.uiState.value.phase)
            assertEquals("u2", viewModel.uiState.value.scannedUser?.contact?.userId)
        }

    @Test
    fun legacyQrUsesSourceQrCard() =
        runTest {
            val qr = FakeUserQrRepository()
            val viewModel = ScanViewModel(InMemoryQRRepository(), InMemoryContactsRepository(), currentUserId = "me", userQrRepository = qr)

            viewModel.onDecodedText(QrCodeDecoder.userPayload(legacyId))
            advanceUntilIdle()

            assertEquals(listOf("legacy:$legacyId"), qr.calls)
            assertEquals(ScanPhase.Recognized, viewModel.uiState.value.phase)
        }

    @Test
    fun invalidatedQrShowsExpired() =
        runTest {
            val qr = FakeUserQrRepository(NetworkFailure(statusCode = 404, message = "二维码已失效", code = 40411))
            val viewModel = ScanViewModel(InMemoryQRRepository(), InMemoryContactsRepository(), currentUserId = "me", userQrRepository = qr)

            viewModel.onDecodedText("redcode-im://u/$token")
            advanceUntilIdle()

            assertEquals(ScanPhase.NotRecognized, viewModel.uiState.value.phase)
            assertEquals(ScanErrorKind.QrCodeExpired, viewModel.uiState.value.errorKind)
            assertNull(viewModel.uiState.value.scannedUser)
        }

    @Test
    fun plainNotFoundStaysUserNotFound() =
        runTest {
            val qr = FakeUserQrRepository(NetworkFailure(statusCode = 404, message = "用户不存在", code = 40401))
            val viewModel = ScanViewModel(InMemoryQRRepository(), InMemoryContactsRepository(), currentUserId = "me", userQrRepository = qr)

            viewModel.onDecodedText(QrCodeDecoder.userPayload(legacyId))
            advanceUntilIdle()

            assertEquals(ScanErrorKind.UserNotFound, viewModel.uiState.value.errorKind)
        }

    private class FakeUserQrRepository(private val failure: Throwable? = null) : UserQrRepository {
        val calls = mutableListOf<String>()

        override suspend fun current(): UserQrToken = error("unused")

        override suspend fun reset(): UserQrToken = error("unused")

        override suspend fun cardByToken(token: String): UserCard {
            calls += "token:$token"
            failure?.let { throw it }
            return UserCard(Contact(userId = "u2", accountName = "ana", displayName = "Ana"))
        }

        override suspend fun cardByLegacyUserId(userId: String): UserCard {
            calls += "legacy:$userId"
            failure?.let { throw it }
            return UserCard(Contact(userId = userId, accountName = "old", displayName = "Old"))
        }
    }
}
