package com.redcode.im.androidapp.feature.contacts

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.data.reports.ReportContextMessage
import com.redcode.im.androidapp.data.reports.ReportContextOptions
import com.redcode.im.androidapp.data.reports.ReportRepository
import com.redcode.im.androidapp.data.reports.ReportTargetType
import com.redcode.im.androidapp.data.reports.reportRequiresScreenshot
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError

data class ReportScreenshot(
    val key: String,
    val name: String,
)

data class ReportUiState(
    val reason: String? = null,
    val detail: String = "",
    val screenshots: List<ReportScreenshot> = emptyList(),
    val isUploading: Boolean = false,
    val isSubmitting: Boolean = false,
    val errorMessage: String? = null,
    val success: Boolean = false,
    /** 019 FR-033：附带最近 20 条聊天记录，默认勾选；勾选时截图可选。 */
    val includeRecentMessages: Boolean = true,
) {
    val screenshotRequired: Boolean
        get() = reportRequiresScreenshot(ReportContextOptions(includeRecentMessages = includeRecentMessages))

    val canSubmit: Boolean
        get() = !reason.isNullOrBlank() && detail.isNotBlank() && (screenshots.isNotEmpty() || !screenshotRequired) && !isSubmitting && !isUploading
}

/**
 * E2EE / relay_only 运行时由客户端提供最近消息（服务端拿不到明文）；非 E2EE 返回 null（不传 `context_messages`）。
 * 参数：举报类型、目标 id、上下文会话（user 举报可为 null，表示私聊）。
 */
fun interface ReportContextProvider {
    suspend fun recentMessages(targetType: ReportTargetType, targetId: String, roomId: String?): List<ReportContextMessage>?
}

class ReportViewModel(
    private val reportRepository: ReportRepository,
    private val contextProvider: ReportContextProvider? = null,
) : ViewModel() {
    private val _uiState = MutableStateFlow(ReportUiState())
    val uiState: StateFlow<ReportUiState> = _uiState.asStateFlow()

    fun onReasonChange(reason: String) {
        _uiState.update { it.copy(reason = reason, errorMessage = null) }
    }

    fun onIncludeRecentMessagesChange(enabled: Boolean) {
        _uiState.update { it.copy(includeRecentMessages = enabled, errorMessage = null) }
    }

    fun showScreenshotReadError(message: String) {
        _uiState.update { it.copy(errorMessage = message) }
    }

    fun onDetailChange(detail: String) {
        _uiState.update {
            it.copy(detail = detail.take(500), errorMessage = null)
        }
    }

    fun uploadScreenshots(files: List<AttachmentUploadPayload>) {
        if (_uiState.value.isUploading || files.isEmpty()) return
        val allowed = files.take((4 - _uiState.value.screenshots.size).coerceAtLeast(0))
        if (allowed.isEmpty()) {
            _uiState.update { it.copy(errorMessage = AppText.string(R.string.g2_max_screenshots)) }
            return
        }
        viewModelScope.launch {
            _uiState.update { it.copy(isUploading = true, errorMessage = null) }
            val uploaded = mutableListOf<ReportScreenshot>()
            allowed.forEach { file ->
                runCatchingCancellable {
                    reportRepository.uploadScreenshot(file)
                }.onSuccess { key ->
                    uploaded += ReportScreenshot(key = key, name = file.fileName)
                }.onFailure { error ->
                    _uiState.update {
                        it.copy(
                            isUploading = false,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_screenshot_upload_failed),
                        )
                    }
                }
            }
            _uiState.update {
                it.copy(
                    screenshots = (it.screenshots + uploaded).take(4),
                    isUploading = false,
                )
            }
        }
    }

    fun removeScreenshot(index: Int) {
        if (_uiState.value.isUploading) return
        _uiState.update { state ->
            state.copy(
                screenshots = state.screenshots.filterIndexed { itemIndex, _ -> itemIndex != index },
                errorMessage = null,
            )
        }
    }

    /** [contextRoomId]：附带记录的会话（user 举报可指定共同会话，缺省服务端取私聊；room 举报即该群）。 */
    fun submit(targetType: ReportTargetType, targetId: String, contextRoomId: String? = null) {
        val state = _uiState.value
        if (!state.canSubmit) {
            val message =
                when {
                    state.reason.isNullOrBlank() -> AppText.string(R.string.g2_report_pick_reason)
                    state.detail.isBlank() -> AppText.string(R.string.g2_report_fill_detail)
                    state.screenshots.isEmpty() && state.screenshotRequired -> AppText.string(R.string.g2_report_add_screenshot)
                    else -> AppText.string(R.string.g2_report_wait_upload)
                }
            _uiState.update { it.copy(errorMessage = message) }
            return
        }
        viewModelScope.launch {
            _uiState.update { it.copy(isSubmitting = true, errorMessage = null) }
            runCatchingCancellable {
                val roomId = contextRoomId ?: targetId.takeIf { targetType == ReportTargetType.Room }
                val contextMessages =
                    if (state.includeRecentMessages) {
                        runCatchingCancellable { contextProvider?.recentMessages(targetType, targetId, roomId) }
                            .onFailure { if (it is kotlinx.coroutines.CancellationException) throw it }
                            .getOrNull()
                    } else {
                        null
                    }
                reportRepository.submit(
                    targetType = targetType,
                    targetId = targetId,
                    content = state.detail,
                    attachmentKeys = state.screenshots.map { it.key },
                    context =
                        ReportContextOptions(
                            includeRecentMessages = state.includeRecentMessages,
                            roomId = contextRoomId,
                            contextMessages = contextMessages,
                        ),
                )
            }.onSuccess {
                _uiState.update { it.copy(isSubmitting = false, success = true, errorMessage = null) }
            }.onFailure { error ->
                if (error is kotlinx.coroutines.CancellationException) throw error
                _uiState.update {
                    it.copy(isSubmitting = false, errorMessage = reportSubmitErrorMessage(error, state.includeRecentMessages, hasScreenshots = state.screenshots.isNotEmpty()))
                }
            }
        }
    }

    fun reset() {
        _uiState.value = ReportUiState()
    }
}

/**
 * 019 FR-033：附带记录时服务端的两类拒绝给明确提示：400 = 与对方没有共同会话（仍需截图），403 = 指定会话不是双方共同会话。
 * 其它错误沿用服务端文案。
 */
internal fun reportSubmitErrorMessage(error: Throwable, includeRecentMessages: Boolean, hasScreenshots: Boolean): String {
    if (includeRecentMessages && error is NetworkFailure) {
        when (error.statusCode) {
            400 -> if (!hasScreenshots) return AppText.string(R.string.v4_019p_report_no_common_chat)
            403 -> return AppText.string(R.string.v4_019p_report_context_forbidden)
        }
    }
    return localizeServerError(error) ?: AppText.string(R.string.g2_report_submit_failed)
}
