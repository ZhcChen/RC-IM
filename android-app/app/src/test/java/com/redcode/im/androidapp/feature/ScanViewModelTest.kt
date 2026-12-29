package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.FriendRequest
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.data.qr.InMemoryQRRepository
import com.redcode.im.androidapp.data.qr.QRRepository
import com.redcode.im.androidapp.data.qr.QrSessionStatusInfo
import com.redcode.im.androidapp.data.contacts.PendingDirection
import com.redcode.im.androidapp.data.contacts.UserCard
import com.redcode.im.androidapp.feature.discover.ScanErrorKind
import com.redcode.im.androidapp.feature.discover.ScanPhase
import com.redcode.im.androidapp.network.NetworkFailure
import java.io.IOException
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import com.redcode.im.androidapp.feature.discover.QrCodeDecoder
import com.redcode.im.androidapp.feature.discover.ScanViewModel
import java.time.Instant
import java.util.UUID
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ScanViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun recognizedPendingSession() =
        runTest {
            val repository = InMemoryQRRepository()
            val session = repository.createSession()
            val viewModel = ScanViewModel(repository)

            viewModel.onDecodedText(session.qrId)
            advanceUntilIdle()

            assertEquals(ScanPhase.Recognized, viewModel.uiState.value.phase)
            assertEquals(session.qrId, viewModel.uiState.value.recognizedQrId)
        }

    @Test
    fun notQrTextShowsNotRecognized() {
        val viewModel = ScanViewModel(InMemoryQRRepository())

        viewModel.onDecodedText("https://example.com/not-a-qr")

        assertEquals(ScanPhase.NotRecognized, viewModel.uiState.value.phase)
        assertEquals(ScanErrorKind.InvalidQr, viewModel.uiState.value.errorKind)
    }

    @Test
    fun confirmedSessionShowsAlreadyHandled() =
        runTest {
            val repository = InMemoryQRRepository()
            val session = repository.createSession()
            repository.confirm(session.qrId)
            val viewModel = ScanViewModel(repository)

            viewModel.onDecodedText(session.qrId)
            advanceUntilIdle()

            assertEquals(ScanPhase.NotRecognized, viewModel.uiState.value.phase)
            assertEquals("该登录请求已处理，请刷新二维码", viewModel.uiState.value.errorMessage)
        }

    @Test
    fun expiredSessionShowsRefreshMessage() =
        runTest {
            var now = Instant.parse("2026-08-10T08:00:00Z")
            val repository = InMemoryQRRepository(now = { now })
            val session = repository.createSession()
            now = now.plusSeconds(301)
            val viewModel = ScanViewModel(repository)

            viewModel.onDecodedText(session.qrId)
            advanceUntilIdle()

            assertEquals(ScanPhase.NotRecognized, viewModel.uiState.value.phase)
            assertEquals("登录二维码已过期，请刷新后重试", viewModel.uiState.value.errorMessage)
        }

    @Test
    fun failureShowsNotRecognizedAndResetRestoresScanning() =
        runTest {
            val viewModel = ScanViewModel(FailingQRRepository("网络不可用"))

            viewModel.onDecodedText(UUID.randomUUID().toString())
            advanceUntilIdle()

            assertEquals(ScanPhase.NotRecognized, viewModel.uiState.value.phase)
            assertEquals("网络不可用", viewModel.uiState.value.errorMessage)

            viewModel.reset()

            assertEquals(ScanPhase.Scanning, viewModel.uiState.value.phase)
            assertEquals(null, viewModel.uiState.value.errorMessage)
        }

    @Test
    fun userQrLoadsProfileAndFriendStateWithoutCallingLoginSessionApi() =
        runTest {
            val userId = "11111111-1111-4111-8111-111111111111"
            val contact = Contact(userId = userId, accountName = "scanner", displayName = "Scanner")
            val contacts = TestContactsRepository(contact = contact, friends = listOf(contact))
            val viewModel = ScanViewModel(InMemoryQRRepository(), contacts)

            viewModel.onDecodedText(QrCodeDecoder.userPayload(userId))
            advanceUntilIdle()

            assertEquals(ScanPhase.Recognized, viewModel.uiState.value.phase)
            assertEquals(contact, viewModel.uiState.value.scannedUser?.contact)
            assertEquals(true, viewModel.uiState.value.scannedUser?.isFriend)
        }

    @Test
    fun nonFriendUserQrSendsFriendRequest() =
        runTest {
            val userId = "11111111-1111-4111-8111-111111111111"
            val contacts =
                TestContactsRepository(
                    contact = Contact(userId = userId, accountName = "scanner", displayName = "Scanner"),
                    friends = emptyList(),
                )
            val viewModel = ScanViewModel(InMemoryQRRepository(), contacts)

            viewModel.onDecodedText(QrCodeDecoder.userPayload(userId))
            advanceUntilIdle()
            viewModel.sendFriendRequest()
            advanceUntilIdle()

            assertEquals(userId, contacts.sentFriendRequestTo)
            assertEquals(true, viewModel.uiState.value.friendRequestSent)
        }

    @Test
    fun resetCancelsInFlightRecognition() =
        runTest {
            val result = CompletableDeferred<QrSessionStatusInfo>()
            val viewModel = ScanViewModel(DeferredQRRepository(result))

            viewModel.onDecodedText(UUID.randomUUID().toString())
            viewModel.reset()
            result.complete(QrSessionStatusInfo(status = com.redcode.im.androidapp.data.qr.QrSessionStatus.Pending))
            advanceUntilIdle()

            assertEquals(ScanPhase.Scanning, viewModel.uiState.value.phase)
            assertEquals(null, viewModel.uiState.value.recognizedQrId)
        }

    private val cardUserId = "11111111-1111-4111-8111-111111111111"
    private val cardContact = Contact(userId = cardUserId, accountName = "scanner", displayName = "Scanner", avatarUrl = "/users/$cardUserId/avatar")

    private fun scanWithCard(result: () -> UserCard): ScanViewModel {
        val repo = CardRepository(result)
        return ScanViewModel(InMemoryQRRepository(), repo, currentUserId = "me")
    }

    @Test
    fun cardSuccessShowsNicknameAvatarAndAllowsFriendRequest() =
        runTest {
            val repo = CardRepository { UserCard(cardContact) }
            val viewModel = ScanViewModel(InMemoryQRRepository(), repo, currentUserId = "me")

            viewModel.onDecodedText(QrCodeDecoder.userPayload(cardUserId))
            advanceUntilIdle()

            val scanned = viewModel.uiState.value.scannedUser
            assertEquals(ScanPhase.Recognized, viewModel.uiState.value.phase)
            assertEquals("Scanner", scanned?.contact?.displayName)
            assertEquals("/users/$cardUserId/avatar", scanned?.contact?.avatarUrl)
            assertEquals(false, scanned?.isFriend)
            assertEquals(false, scanned?.hasPendingFriendRequest)

            viewModel.sendFriendRequest()
            advanceUntilIdle()
            assertEquals(cardUserId, repo.sentFriendRequestTo)
            assertEquals(true, viewModel.uiState.value.friendRequestSent)
        }

    @Test
    fun cardRestrictedByGroupMemberPrivacyShowsDedicatedPrompt() =
        runTest {
            val viewModel = scanWithCard { throw NetworkFailure(statusCode = 403, message = "无权查看该成员资料", code = 40305) }

            viewModel.onDecodedText(QrCodeDecoder.userPayload(cardUserId))
            advanceUntilIdle()

            assertEquals(ScanErrorKind.MemberProfileRestricted, viewModel.uiState.value.errorKind)
            assertNull(viewModel.uiState.value.scannedUser)
        }

    @Test
    fun cardForbiddenShowsNoPermissionAndNeverSendsRequest() =
        runTest {
            val viewModel = scanWithCard { throw NetworkFailure(statusCode = 403, message = "forbidden") }

            viewModel.onDecodedText(QrCodeDecoder.userPayload(cardUserId))
            advanceUntilIdle()

            assertEquals(ScanPhase.NotRecognized, viewModel.uiState.value.phase)
            assertEquals(ScanErrorKind.NoPermission, viewModel.uiState.value.errorKind)
            assertNull(viewModel.uiState.value.scannedUser)
            viewModel.sendFriendRequest()
            assertEquals(false, viewModel.uiState.value.isSendingFriendRequest)
        }

    @Test
    fun cardNotFoundShowsUserNotFound() =
        runTest {
            val viewModel = scanWithCard { throw NetworkFailure(statusCode = 404, message = "用户不存在") }

            viewModel.onDecodedText(QrCodeDecoder.userPayload(cardUserId))
            advanceUntilIdle()

            assertEquals(ScanErrorKind.UserNotFound, viewModel.uiState.value.errorKind)
            assertNull(viewModel.uiState.value.errorMessage)
        }

    @Test
    fun cardNetworkErrorsAreClassifiedAsNetwork() =
        runTest {
            val transport = scanWithCard { throw NetworkFailure(statusCode = null, message = "timeout") }
            transport.onDecodedText(QrCodeDecoder.userPayload(cardUserId))
            advanceUntilIdle()
            assertEquals(ScanErrorKind.Network, transport.uiState.value.errorKind)

            val io = scanWithCard { throw IOException("reset") }
            io.onDecodedText(QrCodeDecoder.userPayload(cardUserId))
            advanceUntilIdle()
            assertEquals(ScanErrorKind.Network, io.uiState.value.errorKind)

            val server = scanWithCard { throw NetworkFailure(statusCode = 500, message = "oops") }
            server.onDecodedText(QrCodeDecoder.userPayload(cardUserId))
            advanceUntilIdle()
            assertEquals(ScanErrorKind.LoadFailed, server.uiState.value.errorKind)
        }

    @Test
    fun cardForExistingFriendCannotSendRequest() =
        runTest {
            val repo = CardRepository { UserCard(cardContact, isFriend = true) }
            val viewModel = ScanViewModel(InMemoryQRRepository(), repo, currentUserId = "me")

            viewModel.onDecodedText(QrCodeDecoder.userPayload(cardUserId))
            advanceUntilIdle()
            assertEquals(true, viewModel.uiState.value.scannedUser?.isFriend)

            viewModel.sendFriendRequest()
            advanceUntilIdle()
            assertNull(repo.sentFriendRequestTo)
        }

    @Test
    fun cardWithPendingRequestMapsDirection() =
        runTest {
            val outgoing = scanWithCard { UserCard(cardContact, pendingDirection = PendingDirection.Outgoing) }
            outgoing.onDecodedText(QrCodeDecoder.userPayload(cardUserId))
            advanceUntilIdle()
            assertEquals(true, outgoing.uiState.value.scannedUser?.hasPendingFriendRequest)
            assertEquals(true, outgoing.uiState.value.friendRequestSent)

            val incoming = scanWithCard { UserCard(cardContact, pendingDirection = PendingDirection.Incoming) }
            incoming.onDecodedText(QrCodeDecoder.userPayload(cardUserId))
            advanceUntilIdle()
            assertNotNull(incoming.uiState.value.scannedUser)
            assertEquals(true, incoming.uiState.value.scannedUser?.hasPendingFriendRequest)
        }

    private class CardRepository(
        private val result: () -> UserCard,
    ) : ContactsRepository {
        var sentFriendRequestTo: String? = null
        override val contacts: Flow<List<Contact>> = MutableStateFlow(emptyList<Contact>()).asStateFlow()

        override suspend fun search(query: String): List<Contact> = emptyList()

        override suspend fun addLocalContact(contact: Contact) = Unit

        override suspend fun fetchUserCard(userId: String): UserCard = result()

        override suspend fun sendFriendRequest(targetUserId: String, message: String?) {
            sentFriendRequestTo = targetUserId
        }
    }

    private class FailingQRRepository(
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

    private class DeferredQRRepository(
        private val result: CompletableDeferred<QrSessionStatusInfo>,
    ) : QRRepository {
        override suspend fun createSession() = error("not used")

        override suspend fun sessionStatus(qrId: String): QrSessionStatusInfo = result.await()

        override suspend fun cancel(qrId: String) = Unit

        override suspend fun confirm(
            qrId: String,
            deviceName: String?,
            platform: String?,
        ) = Unit
    }

    private class TestContactsRepository(
        private val contact: Contact,
        friends: List<Contact>,
    ) : ContactsRepository {
        private val contactsState = MutableStateFlow(friends)
        private val incomingState = MutableStateFlow<List<FriendRequest>>(emptyList())
        private val outgoingState = MutableStateFlow<List<FriendRequest>>(emptyList())
        var sentFriendRequestTo: String? = null

        override val contacts: Flow<List<Contact>> = contactsState.asStateFlow()
        override val incomingRequests: Flow<List<FriendRequest>> = incomingState.asStateFlow()
        override val outgoingRequests: Flow<List<FriendRequest>> = outgoingState.asStateFlow()

        override suspend fun search(query: String): List<Contact> = emptyList()

        override suspend fun addLocalContact(contact: Contact) = Unit

        override suspend fun fetchUser(userId: String): Contact? = contact.takeIf { it.userId == userId }

        override suspend fun sendFriendRequest(targetUserId: String, message: String?) {
            sentFriendRequestTo = targetUserId
        }
    }
}
