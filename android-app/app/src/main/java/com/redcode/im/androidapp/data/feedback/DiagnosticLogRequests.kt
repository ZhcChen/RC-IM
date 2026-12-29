package com.redcode.im.androidapp.data.feedback

import com.redcode.im.androidapp.core.logging.AppLog
import com.redcode.im.androidapp.core.logging.DiagnosticLogs
import com.redcode.im.androidapp.core.logging.FeedbackLogPackager
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

@Serializable
data class PendingDiagnosticLogItem(
    val id: String,
    val platform: String = "all",
    val days: Int = 3,
    val silent: Boolean = false,
    val reason: String? = null,
    @SerialName("expires_at") val expiresAt: String = "",
    @SerialName("created_at") val createdAt: String = "",
)

@Serializable
data class PendingDiagnosticLogResponse(
    val requests: List<PendingDiagnosticLogItem> = emptyList(),
)

@Serializable
data class CompleteDiagnosticLogBody(
    @SerialName("diagnostic_log_key") val diagnosticLogKey: String,
    @SerialName("client_info") val clientInfo: FeedbackClientInfo? = null,
)

@Serializable
data class SimpleDiagnosticLogResponse(
    val success: Boolean = true,
    val status: String = "",
)

object DiagnosticLogRequestAPIEndpoint {
    fun pending(platform: String = "android") =
        APIEndpoint(HTTPMethod.GET, "/diagnostic-logs/pending?platform=$platform")

    fun complete(requestId: String) =
        APIEndpoint(HTTPMethod.POST, "/diagnostic-logs/$requestId/complete")

    fun decline(requestId: String) =
        APIEndpoint(HTTPMethod.POST, "/diagnostic-logs/$requestId/decline")
}

interface DiagnosticLogRequestRepository {
    suspend fun fetchPending(platform: String = "android"): List<PendingDiagnosticLogItem>
    suspend fun complete(requestId: String, key: String, clientInfo: FeedbackClientInfo?)
    suspend fun decline(requestId: String)
}

class RemoteDiagnosticLogRequestRepository(
    private val apiClient: APIClient,
    private val session: StateFlow<AuthSession?>,
) : DiagnosticLogRequestRepository {
    private fun requireToken(): String =
        session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
            ?: throw IllegalStateException("未登录")

    override suspend fun fetchPending(platform: String): List<PendingDiagnosticLogItem> =
        apiClient.get<PendingDiagnosticLogResponse>(
            DiagnosticLogRequestAPIEndpoint.pending(platform),
            bearerToken = requireToken(),
        ).requests

    override suspend fun complete(requestId: String, key: String, clientInfo: FeedbackClientInfo?) {
        apiClient.post<CompleteDiagnosticLogBody, SimpleDiagnosticLogResponse>(
            DiagnosticLogRequestAPIEndpoint.complete(requestId),
            CompleteDiagnosticLogBody(diagnosticLogKey = key, clientInfo = clientInfo),
            bearerToken = requireToken(),
        )
    }

    override suspend fun decline(requestId: String) {
        apiClient.post<Map<String, String>, SimpleDiagnosticLogResponse>(
            DiagnosticLogRequestAPIEndpoint.decline(requestId),
            emptyMap(),
            bearerToken = requireToken(),
        )
    }
}

/**
 * 管理后台下发诊断日志上报请求的协调器：
 * - `silent == true`（仅服务端对已标记测试账号下发）直接后台静默上报；
 * - `silent == false`（普通账号）进入弹窗队列，必须经用户点击同意后上传。
 */
class DiagnosticLogRequestCoordinator(
    private val repository: DiagnosticLogRequestRepository,
    private val feedbackRepository: FeedbackRepository,
    private val scope: CoroutineScope,
    private val logBuilder: suspend (days: Int) -> ByteArray?,
    private val clientInfoProvider: () -> FeedbackClientInfo? = { null },
    private val minIntervalMs: Long = 15_000L,
    private val clockMs: () -> Long = { System.currentTimeMillis() },
) {
    private val checkMutex = Mutex()
    private val handledIds = linkedSetOf<String>()
    private val inFlightIds = linkedSetOf<String>()
    private val promptQueue = ArrayDeque<PendingDiagnosticLogItem>()
    private var lastCheckAtMs: Long = 0L

    private val _activePrompt = MutableStateFlow<PendingDiagnosticLogItem?>(null)
    val activePrompt: StateFlow<PendingDiagnosticLogItem?> = _activePrompt.asStateFlow()

    private val _isUploading = MutableStateFlow(false)
    val isUploading: StateFlow<Boolean> = _isUploading.asStateFlow()

    suspend fun checkPending(force: Boolean = false) {
        val allowed =
            checkMutex.withLock {
                val now = clockMs()
                if (!force && lastCheckAtMs > 0L && now - lastCheckAtMs < minIntervalMs) {
                    false
                } else {
                    lastCheckAtMs = now
                    true
                }
            }
        if (!allowed) return

        val items =
            try {
                repository.fetchPending("android")
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (error: Throwable) {
                AppLog.w("diag-req", "fetch pending failed", error)
                return
            }

        for (item in items) {
            if (item.id in handledIds || item.id in inFlightIds) continue
            if (item.silent) {
                inFlightIds.add(item.id)
                scope.launch { performUpload(item) }
            } else if (_activePrompt.value?.id != item.id && promptQueue.none { it.id == item.id }) {
                if (_activePrompt.value == null) {
                    _activePrompt.value = item
                } else {
                    promptQueue.addLast(item)
                }
            }
        }
    }

    fun approveActivePrompt() {
        val item = _activePrompt.value ?: return
        if (_isUploading.value) return
        inFlightIds.add(item.id)
        _isUploading.value = true
        scope.launch {
            performUpload(item)
            _isUploading.value = false
            advancePrompt()
        }
    }

    fun declineActivePrompt() {
        val item = _activePrompt.value ?: return
        if (_isUploading.value || item.id in inFlightIds) return
        handledIds.add(item.id)
        advancePrompt()
        scope.launch {
            runCatching { repository.decline(item.id) }
        }
    }

    fun reset() {
        _activePrompt.value = null
        _isUploading.value = false
        promptQueue.clear()
        inFlightIds.clear()
        handledIds.clear()
        lastCheckAtMs = 0L
    }

    private fun advancePrompt() {
        _activePrompt.value = promptQueue.removeFirstOrNull()
    }

    private suspend fun performUpload(item: PendingDiagnosticLogItem) {
        try {
            val bytes = logBuilder(item.days.coerceIn(1, 7))
            if (bytes == null || bytes.isEmpty()) {
                handledIds.add(item.id)
                AppLog.w("diag-req", "no diagnostic logs available id=${item.id}")
                return
            }
            val key =
                feedbackRepository.uploadAttachment(
                    purpose = FeedbackAttachmentPurpose.DiagnosticLog,
                    bytes = bytes,
                    contentType = "text/plain",
                )
            repository.complete(item.id, key, clientInfoProvider())
            handledIds.add(item.id)
            AppLog.i("diag-req", "uploaded id=${item.id} silent=${item.silent} bytes=${bytes.size}")
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (error: Throwable) {
            AppLog.w("diag-req", "upload failed id=${item.id}", error)
        } finally {
            inFlightIds.remove(item.id)
        }
    }
}

suspend fun buildAndroidDiagnosticLogForDays(days: Int): ByteArray? =
    withContext(Dispatchers.IO) {
        val logs = DiagnosticLogs.current ?: return@withContext null
        AppLog.flushBlocking(2_000)
        runCatching {
            FeedbackLogPackager.build(logs.exporter, logs.exportInfo(), days = days.coerceIn(1, 7))
        }.getOrNull()?.takeIf { it.isNotEmpty() }
    }
