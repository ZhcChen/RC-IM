package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.data.reports.InMemoryReportRepository
import com.redcode.im.androidapp.data.reports.ReportContextOptions
import com.redcode.im.androidapp.data.reports.ReportRepository
import com.redcode.im.androidapp.data.reports.ReportTargetType
import com.redcode.im.androidapp.feature.contacts.ReportViewModel
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ReportViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun report_uploadsScreenshotAndSubmitsUserReport() =
        runTest {
            val viewModel = ReportViewModel(InMemoryReportRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }

            viewModel.uploadScreenshots(
                listOf(
                    AttachmentUploadPayload(
                        bytes = "screenshot".encodeToByteArray(),
                        fileName = "proof.png",
                        mime = "image/png",
                    ),
                ),
            )
            advanceUntilIdle()
            viewModel.onReasonChange("骚扰信息")
            viewModel.onDetailChange("持续发送骚扰消息")
            viewModel.submit(ReportTargetType.User, "user-b")
            advanceUntilIdle()

            assertEquals(1, viewModel.uiState.value.screenshots.size)
            assertEquals(true, viewModel.uiState.value.success)
            assertEquals(null, viewModel.uiState.value.errorMessage)
            assertEquals(false, viewModel.uiState.value.isSubmitting)
            collectJob.cancel()
        }

    @Test
    fun report_failureKeepsReasonDetailAndScreenshots() =
        runTest {
            val viewModel = ReportViewModel(FailingReportRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }

            viewModel.uploadScreenshots(
                listOf(
                    AttachmentUploadPayload(
                        bytes = "screenshot".encodeToByteArray(),
                        fileName = "proof.png",
                        mime = "image/png",
                    ),
                ),
            )
            advanceUntilIdle()
            viewModel.onReasonChange("欺诈风险")
            viewModel.onDetailChange("疑似诈骗")
            viewModel.submit(ReportTargetType.User, "user-b")
            advanceUntilIdle()

            assertEquals(false, viewModel.uiState.value.success)
            assertEquals("举报提交失败", viewModel.uiState.value.errorMessage)
            assertEquals("欺诈风险", viewModel.uiState.value.reason)
            assertEquals("疑似诈骗", viewModel.uiState.value.detail)
            assertEquals(1, viewModel.uiState.value.screenshots.size)
            assertEquals(false, viewModel.uiState.value.isSubmitting)
            collectJob.cancel()
        }

    @Test
    fun report_validationBlocksWithoutScreenshots() =
        runTest {
            val viewModel = ReportViewModel(InMemoryReportRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }

            viewModel.onReasonChange("其他")
            viewModel.onDetailChange("说明")
            viewModel.onIncludeRecentMessagesChange(false)
            viewModel.submit(ReportTargetType.User, "user-b")
            advanceUntilIdle()

            assertEquals("请至少添加一张相关截图", viewModel.uiState.value.errorMessage)
            assertEquals(false, viewModel.uiState.value.isSubmitting)
            collectJob.cancel()
        }

    @Test
    fun screenshotReadErrorPreservesDraftAndUploadedEvidence() = runTest {
        val viewModel = ReportViewModel(InMemoryReportRepository())
        viewModel.onReasonChange("其他")
        viewModel.onDetailChange("Keep this detail")
        viewModel.uploadScreenshots(listOf(AttachmentUploadPayload(bytes = byteArrayOf(1), fileName = "proof.png", mime = "image/png")))
        advanceUntilIdle()
        viewModel.showScreenshotReadError("Unable to read screenshots")
        assertEquals("Unable to read screenshots", viewModel.uiState.value.errorMessage)
        assertEquals("Keep this detail", viewModel.uiState.value.detail)
        assertEquals("其他", viewModel.uiState.value.reason)
        assertEquals(1, viewModel.uiState.value.screenshots.size)
        assertEquals(false, viewModel.uiState.value.isUploading)
    }

    private class FailingReportRepository : ReportRepository {
        override suspend fun uploadScreenshot(file: AttachmentUploadPayload): String =
            "reports/mock/fail.png"

        override suspend fun submit(
            targetType: ReportTargetType,
            targetId: String,
            content: String,
            attachmentKeys: List<String>,
            context: ReportContextOptions,
        ): String = throw IllegalStateException("举报提交失败")
    }
}
