package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.data.profile.InMemoryProfileSignatureRepository
import com.redcode.im.androidapp.data.profile.ProfileSignatureRepository
import com.redcode.im.androidapp.feature.settings.ProfileViewModel
import kotlinx.coroutines.ExperimentalCoroutinesApi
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

/** 019 FR-022：资料编辑页的个人简介。 */
@OptIn(ExperimentalCoroutinesApi::class)
class ProfileSignatureViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun signatureOnlyChangeSavesWithoutTouchingNickname() =
        runTest {
            val auth = InMemoryAuthRepository().apply { register("tester", "password1", "Nick") }
            val signatures = InMemoryProfileSignatureRepository("Hola")
            val viewModel = ProfileViewModel(auth, signatures)
            backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }

            assertFalse(viewModel.uiState.value.signatureEditable)
            viewModel.loadSignature()
            advanceUntilIdle()
            assertTrue(viewModel.uiState.value.signatureEditable)
            assertEquals("Hola", viewModel.uiState.value.signature)
            assertFalse(viewModel.uiState.value.canSave)

            viewModel.onSignatureChange("  Hola  ")
            assertFalse(viewModel.uiState.value.canSave) // 只差首尾空白不算修改
            viewModel.onSignatureChange("Nueva bio")
            assertTrue(viewModel.uiState.value.canSave)
            viewModel.save()
            advanceUntilIdle()

            assertEquals("Nueva bio", signatures.load())
            assertEquals("Nick", auth.session.value?.user?.displayName)
            assertFalse(viewModel.uiState.value.canSave)
        }

    @Test
    fun inputIsClampedToSeventyCodePointsAndEmptyClears() =
        runTest {
            val auth = InMemoryAuthRepository().apply { register("tester", "password1", "Nick") }
            val signatures = InMemoryProfileSignatureRepository("Hola")
            val viewModel = ProfileViewModel(auth, signatures)
            backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            viewModel.loadSignature()
            advanceUntilIdle()

            viewModel.onSignatureChange("😀".repeat(80))
            assertEquals(140, viewModel.uiState.value.signature.length) // 70 个 emoji（代理对）
            viewModel.onSignatureChange("")
            viewModel.save()
            advanceUntilIdle()
            assertEquals(null, signatures.load())
        }

    @Test
    fun failedLoadHidesSignatureEditing() =
        runTest {
            val auth = InMemoryAuthRepository().apply { register("tester", "password1", "Nick") }
            val failing =
                object : ProfileSignatureRepository {
                    override suspend fun load(): String? = throw IllegalStateException("offline")

                    override suspend fun save(signature: String): String? = error("unused")
                }
            val viewModel = ProfileViewModel(auth, failing)
            backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            viewModel.loadSignature()
            advanceUntilIdle()

            assertFalse(viewModel.uiState.value.signatureEditable)
        }
}
