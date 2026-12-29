package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ChatDetailErrorToastTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun showErrorThenClearErrorResetsTransientMessage() =
        runTest {
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-general",
                    currentUserId = "user-me",
                    currentUserName = "Me",
                )
            backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
                viewModel.uiState.collect()
            }

            viewModel.showError("表情资源不可访问")
            assertEquals("表情资源不可访问", viewModel.uiState.value.errorMessage)

            viewModel.clearError()
            assertEquals(null, viewModel.uiState.value.errorMessage)
        }
}
