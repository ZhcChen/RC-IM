package com.redcode.im.androidapp.data.feedback

import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

private class FakeDiagLogRepo(
    private val pending: List<PendingDiagnosticLogItem>,
) : DiagnosticLogRequestRepository {
    val completed = mutableListOf<Pair<String, String>>()
    val declined = mutableListOf<String>()

    override suspend fun fetchPending(platform: String): List<PendingDiagnosticLogItem> = pending

    override suspend fun complete(requestId: String, key: String, clientInfo: FeedbackClientInfo?) {
        completed += requestId to key
    }

    override suspend fun decline(requestId: String) {
        declined += requestId
    }
}

private class FakeDiagFeedbackRepo : FeedbackRepository {
    val uploaded = mutableListOf<FeedbackAttachmentPurpose>()

    override suspend fun submit(payload: FeedbackPayload): String = "fb-1"

    override suspend fun uploadAttachment(
        purpose: FeedbackAttachmentPurpose,
        bytes: ByteArray,
        contentType: String,
    ): String {
        uploaded += purpose
        return "feedbacks/u1/20261225/log_test.txt"
    }
}

@OptIn(ExperimentalCoroutinesApi::class)
class DiagnosticLogRequestCoordinatorTest {
    @Test
    fun silentRequestUploadsWithoutPrompting() =
        runTest {
            val repo = FakeDiagLogRepo(listOf(PendingDiagnosticLogItem(id = "r-silent", days = 2, silent = true)))
            val fb = FakeDiagFeedbackRepo()
            val coordinator =
                DiagnosticLogRequestCoordinator(
                    repository = repo,
                    feedbackRepository = fb,
                    scope = this,
                    logBuilder = { "logs-$it".encodeToByteArray() },
                )

            coordinator.checkPending(force = true)
            advanceUntilIdle()

            assertNull(coordinator.activePrompt.value)
            assertEquals(listOf("r-silent" to "feedbacks/u1/20261225/log_test.txt"), repo.completed)
            assertEquals(listOf(FeedbackAttachmentPurpose.DiagnosticLog), fb.uploaded)
        }

    @Test
    fun nonSilentRequestPromptsAndRespectsDeclineAndApprove() =
        runTest {
            val repo =
                FakeDiagLogRepo(
                    listOf(
                        PendingDiagnosticLogItem(id = "r-1", days = 3, silent = false, reason = "排查"),
                        PendingDiagnosticLogItem(id = "r-2", days = 1, silent = false),
                    ),
                )
            val fb = FakeDiagFeedbackRepo()
            val coordinator =
                DiagnosticLogRequestCoordinator(
                    repository = repo,
                    feedbackRepository = fb,
                    scope = this,
                    logBuilder = { "ok".encodeToByteArray() },
                )

            coordinator.checkPending(force = true)
            assertEquals("r-1", coordinator.activePrompt.value?.id)

            coordinator.declineActivePrompt()
            advanceUntilIdle()
            assertEquals("r-2", coordinator.activePrompt.value?.id)
            assertEquals(listOf("r-1"), repo.declined)

            coordinator.approveActivePrompt()
            advanceUntilIdle()
            assertNull(coordinator.activePrompt.value)
            assertEquals(listOf("r-2" to "feedbacks/u1/20261225/log_test.txt"), repo.completed)
        }
}
