package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.data.feedback.FeedbackAttachmentPurpose
import com.redcode.im.androidapp.data.feedback.FeedbackCategory
import com.redcode.im.androidapp.data.feedback.FeedbackClientInfo
import com.redcode.im.androidapp.data.feedback.FeedbackDiagnostics
import com.redcode.im.androidapp.data.feedback.FeedbackPayload
import com.redcode.im.androidapp.data.feedback.FeedbackRepository
import com.redcode.im.androidapp.data.feedback.InMemoryFeedbackRepository
import com.redcode.im.androidapp.feature.settings.FeedbackScreenshot
import com.redcode.im.androidapp.feature.settings.FeedbackViewModel
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class FeedbackViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private val info = FeedbackClientInfo("4.2.0", "420", "android", "Android 15 (SDK 35)", "Pixel", "wifi")

    private inner class FakeDiagnostics(private val log: ByteArray? = "log".toByteArray()) : FeedbackDiagnostics {
        var logRequests = 0

        override fun clientInfo(): FeedbackClientInfo = info

        override suspend fun diagnosticLog(): ByteArray? {
            logRequests++
            return log
        }
    }

    private fun shot(size: Int = 4) = FeedbackScreenshot(fileName = "a.png", contentType = "image/png", bytes = ByteArray(size) { 1 })

    @Test
    fun submit_uploadsScreenshotsAndLogThenSendsKeysCategoryAndClientInfo() =
        runTest {
            val repository = InMemoryFeedbackRepository()
            val diagnostics = FakeDiagnostics()
            val viewModel = FeedbackViewModel(repository, diagnostics)
            viewModel.onCategoryChange(FeedbackCategory.Feature)
            viewModel.onContentChange("希望支持深色模式")
            viewModel.onContactChange("tester@example.com")
            viewModel.addScreenshots(listOf(shot(), shot()))

            viewModel.submit()
            advanceUntilIdle()

            assertTrue(viewModel.uiState.value.isSuccess)
            assertFalse(viewModel.uiState.value.isSubmitting)
            val submission = repository.submissions.single()
            assertEquals(FeedbackCategory.Feature, submission.category)
            assertEquals("希望支持深色模式", submission.content)
            assertEquals("tester@example.com", submission.contact)
            assertEquals(listOf("feedbacks/mock/screenshot-1", "feedbacks/mock/screenshot-2"), submission.attachmentKeys)
            assertEquals("feedbacks/mock/diagnostic_log-3", submission.diagnosticLogKey)
            assertEquals(info, submission.clientInfo)
            assertEquals(listOf(FeedbackAttachmentPurpose.Screenshot, FeedbackAttachmentPurpose.Screenshot, FeedbackAttachmentPurpose.DiagnosticLog), repository.uploads.map { it.first })
        }

    @Test
    fun diagnosticsOff_sendsNeitherLogNorClientInfo() =
        runTest {
            val repository = InMemoryFeedbackRepository()
            val diagnostics = FakeDiagnostics()
            val viewModel = FeedbackViewModel(repository, diagnostics)
            assertTrue(viewModel.uiState.value.includeDiagnostics)
            viewModel.onIncludeDiagnosticsChange(false)
            viewModel.onContentChange("内容")

            viewModel.submit()
            advanceUntilIdle()

            val submission = repository.submissions.single()
            assertNull(submission.diagnosticLogKey)
            assertNull(submission.clientInfo)
            assertEquals(0, diagnostics.logRequests)
        }

    @Test
    fun screenshots_limitedToFourAndOversizedRejected() {
        val viewModel = FeedbackViewModel(InMemoryFeedbackRepository())
        viewModel.addScreenshots(List(3) { shot() })
        viewModel.addScreenshots(List(3) { shot() })
        assertEquals(4, viewModel.uiState.value.screenshots.size)
        assertFalse(viewModel.uiState.value.canAddScreenshot)
        viewModel.removeScreenshot(viewModel.uiState.value.screenshots.first().id)
        assertEquals(3, viewModel.uiState.value.screenshots.size)
        viewModel.addScreenshots(listOf(FeedbackScreenshot(fileName = "big.png", contentType = "image/png", bytes = ByteArray(10 * 1024 * 1024 + 1))))
        assertEquals(3, viewModel.uiState.value.screenshots.size)
        assertEquals("截图不能超过 10 MB", viewModel.uiState.value.errorMessage)
    }

    @Test
    fun submit_failureKeepsDraftAndUploadedKeysForRetry() =
        runTest {
            val repository = FlakyFeedbackRepository()
            val viewModel = FeedbackViewModel(repository, FakeDiagnostics(log = null))
            viewModel.onCategoryChange(FeedbackCategory.Performance)
            viewModel.onContentChange("打开消息列表偶尔卡顿")
            viewModel.addScreenshots(listOf(shot()))

            viewModel.submit()
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertFalse(state.isSuccess)
            assertEquals("反馈内容或附件不符合要求（类型、大小或格式）", state.errorMessage)
            assertEquals(FeedbackCategory.Performance, state.category)
            assertEquals("打开消息列表偶尔卡顿", state.content)
            assertEquals("k1", state.screenshots.single().uploadedKey)
            assertTrue(state.canSubmit)

            repository.failSubmit = false
            viewModel.submit()
            advanceUntilIdle()
            assertTrue(viewModel.uiState.value.isSuccess)
            // 已上传的截图不重复上传；没有日志时不传日志 key。
            assertEquals(1, repository.uploads)
            assertEquals(listOf("k1"), repository.lastPayload?.attachmentKeys)
            assertNull(repository.lastPayload?.diagnosticLogKey)
        }

    @Test
    fun logUploadFailure_doesNotBlockFeedback() =
        runTest {
            val repository = FlakyFeedbackRepository(failSubmit = false, failLog = true)
            val viewModel = FeedbackViewModel(repository, FakeDiagnostics())
            viewModel.onContentChange("内容")

            viewModel.submit()
            advanceUntilIdle()

            assertTrue(viewModel.uiState.value.isSuccess)
            assertNull(repository.lastPayload?.diagnosticLogKey)
            assertEquals(info, repository.lastPayload?.clientInfo)
        }

    @Test
    fun submit_emptyContentDoesNotCallRepository() {
        val repository = FlakyFeedbackRepository()
        val viewModel = FeedbackViewModel(repository)

        viewModel.submit()

        assertNull(repository.lastPayload)
        assertEquals(null, viewModel.uiState.value.errorMessage)
    }

    @Test
    fun continueFeedback_resetsForm() =
        runTest {
            val viewModel = FeedbackViewModel(InMemoryFeedbackRepository())
            viewModel.onContentChange("提交一条反馈")
            viewModel.submit()
            advanceUntilIdle()
            assertTrue(viewModel.uiState.value.isSuccess)

            viewModel.reset()

            val state = viewModel.uiState.value
            assertFalse(state.isSuccess)
            assertEquals(FeedbackCategory.Experience, state.category)
            assertEquals("", state.content)
            assertEquals("", state.contact)
            assertTrue(state.screenshots.isEmpty())
            assertTrue(state.includeDiagnostics)
            assertFalse(state.canSubmit)
        }

    @Test
    fun editingFieldsRejectsOverLimitInput() {
        val viewModel = FeedbackViewModel(InMemoryFeedbackRepository())

        viewModel.onContentChange("a".repeat(1000))
        viewModel.onContactChange("b".repeat(120))
        assertEquals(1000, viewModel.uiState.value.content.length)
        assertEquals(120, viewModel.uiState.value.contact.length)

        viewModel.onContentChange("a".repeat(1001))
        viewModel.onContactChange("b".repeat(121))
        assertEquals(1000, viewModel.uiState.value.content.length)
        assertEquals(120, viewModel.uiState.value.contact.length)
    }

    private class FlakyFeedbackRepository(
        var failSubmit: Boolean = true,
        private val failLog: Boolean = false,
    ) : FeedbackRepository {
        var uploads = 0
        var lastPayload: FeedbackPayload? = null

        override suspend fun submit(payload: FeedbackPayload): String {
            lastPayload = payload
            if (failSubmit) throw NetworkFailure(statusCode = 400, message = "参数错误", code = 42201)
            return "ok"
        }

        override suspend fun uploadAttachment(purpose: FeedbackAttachmentPurpose, bytes: ByteArray, contentType: String): String {
            if (purpose == FeedbackAttachmentPurpose.DiagnosticLog && failLog) throw IllegalStateException("log failed")
            uploads++
            return "k$uploads"
        }
    }
}
