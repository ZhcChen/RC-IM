package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.auth.AuthRepository
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.feature.settings.ProfileViewModel
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ProfileViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun save_updatesSessionAndResetsDirtyState() =
        runTest {
            val repository = InMemoryAuthRepository().apply { register("tester", "password1", "旧昵称") }
            val viewModel = ProfileViewModel(repository)
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.onNicknameChange("新昵称")
            assertTrue(viewModel.uiState.value.canSave)
            viewModel.save()
            advanceUntilIdle()

            assertEquals("新昵称", repository.session.value?.user?.displayName)
            assertEquals("资料已保存", viewModel.uiState.value.savedMessage)
            assertFalse(viewModel.uiState.value.canSave)
            collectJob.cancel()
        }

    @Test
    fun failedSave_keepsDraftForRetry() =
        runTest {
            val repository = FailingProfileRepository()
            val viewModel = ProfileViewModel(repository)
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.onNicknameChange("保留的昵称")
            viewModel.save()
            advanceUntilIdle()

            assertEquals("保留的昵称", viewModel.uiState.value.nickname)
            assertEquals("保存失败", viewModel.uiState.value.errorMessage)
            assertTrue(viewModel.uiState.value.canSave)
            collectJob.cancel()
        }

    @Test
    fun updateAvatar_updatesSessionAndSuccessState() =
        runTest {
            val repository = InMemoryAuthRepository().apply { register("tester", "password1", "测试用户") }
            val viewModel = ProfileViewModel(repository)
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.updateAvatar(byteArrayOf(1, 2, 3), "image/png")
            advanceUntilIdle()

            assertTrue(repository.session.value?.user?.avatarObjectKey?.isNotBlank() == true)
            assertEquals("头像已更新", viewModel.uiState.value.savedMessage)
            assertFalse(viewModel.uiState.value.isUploadingAvatar)
            collectJob.cancel()
        }

    @Test
    fun avatarPreviewRequiresConfirmationAndCancelDoesNotUpload() = runTest {
        val repository = InMemoryAuthRepository().apply { register("tester", "password1", "Test") }
        var uploads = 0
        val tracking = object : AuthRepository by repository {
            override suspend fun updateAvatar(bytes: ByteArray, contentType: String): AuthSession {
                uploads++
                return repository.updateAvatar(bytes, contentType)
            }
        }
        val viewModel = ProfileViewModel(tracking)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        viewModel.previewAvatar(byteArrayOf(1, 2, 3))
        advanceUntilIdle()
        assertEquals(0, uploads)
        assertTrue(viewModel.uiState.value.pendingAvatar != null)
        viewModel.cancelAvatar()
        viewModel.confirmAvatar()
        advanceUntilIdle()
        assertEquals(0, uploads)
        assertEquals(null, viewModel.uiState.value.pendingAvatar)
    }

    @Test
    fun avatarFailureKeepsPreviewAndRetryClearsItOnlyAfterSuccess() = runTest {
        val repository = InMemoryAuthRepository().apply { register("tester", "password1", "Test") }
        var uploads = 0
        val tracking = object : AuthRepository by repository {
            override suspend fun updateAvatar(bytes: ByteArray, contentType: String): AuthSession {
                uploads++
                if (uploads == 1) error("Upload failed")
                assertEquals("image/jpeg", contentType)
                return repository.updateAvatar(bytes, contentType)
            }
        }
        val viewModel = ProfileViewModel(tracking)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        viewModel.previewAvatar(byteArrayOf(1, 2, 3))
        viewModel.confirmAvatar()
        advanceUntilIdle()
        assertEquals("Upload failed", viewModel.uiState.value.errorMessage)
        assertTrue(viewModel.uiState.value.pendingAvatar != null)
        assertFalse(viewModel.uiState.value.isUploadingAvatar)
        viewModel.confirmAvatar()
        advanceUntilIdle()
        assertEquals(2, uploads)
        assertEquals(null, viewModel.uiState.value.pendingAvatar)
        assertEquals(null, viewModel.uiState.value.errorMessage)
    }

    @Test
    fun avatarReadIsSingleFlightAndDoesNotUploadBeforeConfirmation() = runTest {
        val repository = InMemoryAuthRepository().apply { register("tester", "password1", "Test") }
        val viewModel = ProfileViewModel(repository)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        val reading = CompletableDeferred<ByteArray>()
        var duplicateReads = 0
        viewModel.prepareAvatar({ reading.await() }, "Read failed")
        viewModel.prepareAvatar({ duplicateReads++; byteArrayOf(2) }, "Read failed")
        advanceUntilIdle()
        assertTrue(viewModel.uiState.value.isReadingAvatar)
        assertEquals(0, duplicateReads)
        viewModel.confirmAvatar()
        assertFalse(viewModel.uiState.value.isUploadingAvatar)
        reading.complete(byteArrayOf(1))
        advanceUntilIdle()
        assertFalse(viewModel.uiState.value.isReadingAvatar)
        assertEquals(1, viewModel.uiState.value.pendingAvatar?.single()?.toInt())
        assertFalse(viewModel.uiState.value.isUploadingAvatar)
    }

    @Test
    fun readErrorCannotReleaseActiveUploadLock() = runTest {
        val repository = InMemoryAuthRepository().apply { register("tester", "password1", "Test") }
        val uploading = CompletableDeferred<Unit>()
        var uploads = 0
        val tracking = object : AuthRepository by repository {
            override suspend fun updateAvatar(bytes: ByteArray, contentType: String): AuthSession {
                uploads++
                uploading.await()
                return repository.updateAvatar(bytes, contentType)
            }
        }
        val viewModel = ProfileViewModel(tracking)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        viewModel.previewAvatar(byteArrayOf(1))
        viewModel.confirmAvatar()
        advanceUntilIdle()
        viewModel.showAvatarError("Late read failure")
        viewModel.prepareAvatar({ error("Must not read during upload") }, "Read failed")
        viewModel.confirmAvatar()
        viewModel.cancelAvatar()
        advanceUntilIdle()
        assertTrue(viewModel.uiState.value.isUploadingAvatar)
        assertTrue(viewModel.uiState.value.pendingAvatar != null)
        assertEquals(1, uploads)
        uploading.complete(Unit)
        advanceUntilIdle()
        assertFalse(viewModel.uiState.value.isUploadingAvatar)
        assertEquals(null, viewModel.uiState.value.pendingAvatar)
    }

    @Test
    fun cancelledReadDoesNotBecomeUserFacingFailureAndCanRetry() = runTest {
        val repository = InMemoryAuthRepository().apply { register("tester", "password1", "Test") }
        val viewModel = ProfileViewModel(repository)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        viewModel.prepareAvatar({ throw CancellationException("Cancelled") }, "Read failed")
        advanceUntilIdle()
        assertFalse(viewModel.uiState.value.isReadingAvatar)
        assertEquals(null, viewModel.uiState.value.errorMessage)
        viewModel.prepareAvatar({ byteArrayOf(3) }, "Read failed")
        advanceUntilIdle()
        assertEquals(3, viewModel.uiState.value.pendingAvatar?.single()?.toInt())
    }

    private class FailingProfileRepository : AuthRepository {
        override val session: StateFlow<AuthSession?> =
            MutableStateFlow(
                AuthSession(
                    user = AuthUser(id = "user-1", accountName = "tester", displayName = "旧昵称"),
                    tokens = TokenPair("access", "refresh"),
                ),
            )

        override suspend fun login(accountName: String, password: String): AuthSession = error("unused")

        override suspend fun register(accountName: String, password: String, nickname: String): AuthSession = error("unused")

        override suspend fun updateProfile(nickname: String): AuthSession = error("保存失败")

        override suspend fun logout() = Unit
    }
}
