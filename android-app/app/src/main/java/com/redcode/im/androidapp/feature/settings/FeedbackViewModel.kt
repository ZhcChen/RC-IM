package com.redcode.im.androidapp.feature.settings

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.data.feedback.FeedbackAttachmentPurpose
import com.redcode.im.androidapp.data.feedback.FeedbackCategory
import com.redcode.im.androidapp.data.feedback.FeedbackDiagnostics
import com.redcode.im.androidapp.data.feedback.FeedbackLimits
import com.redcode.im.androidapp.data.feedback.FeedbackPayload
import com.redcode.im.androidapp.data.feedback.FeedbackRepository
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import java.util.UUID
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

object FeedbackCategories {
    /** 提交给服务端的分类（019 FR-032 起为 `category` 字段）。 */
    val all: List<FeedbackCategory> = FeedbackCategory.entries

    /** 界面显示用的本地化标签。 */
    @androidx.annotation.StringRes
    fun labelRes(category: FeedbackCategory): Int =
        when (category) {
            FeedbackCategory.Experience -> R.string.feedback_category_experience
            FeedbackCategory.Feature -> R.string.feedback_category_feature
            FeedbackCategory.Performance -> R.string.feedback_category_performance
            FeedbackCategory.Other -> R.string.feedback_category_other
        }
}

/** 待上传的截图：上传成功后记住 key，重试提交时不重复上传。 */
class FeedbackScreenshot(
    val id: String = UUID.randomUUID().toString(),
    val fileName: String,
    val contentType: String,
    val bytes: ByteArray,
    val uploadedKey: String? = null,
) {
    fun withKey(key: String) = FeedbackScreenshot(id, fileName, contentType, bytes, key)
}

data class FeedbackUiState(
    val category: FeedbackCategory = FeedbackCategory.Experience,
    val content: String = "",
    val contact: String = "",
    val screenshots: List<FeedbackScreenshot> = emptyList(),
    /** 附带设备信息与诊断日志（默认开）。 */
    val includeDiagnostics: Boolean = true,
    val isSubmitting: Boolean = false,
    val errorMessage: String? = null,
    val isSuccess: Boolean = false,
) {
    val contentCount: Int
        get() = content.length

    val canSubmit: Boolean
        get() = content.trim().isNotEmpty() && !isSubmitting

    val canAddScreenshot: Boolean
        get() = screenshots.size < FeedbackLimits.MAX_SCREENSHOTS && !isSubmitting
}

class FeedbackViewModel(
    private val feedbackRepository: FeedbackRepository,
    private val diagnostics: FeedbackDiagnostics? = null,
) : ViewModel() {
    private val _uiState = MutableStateFlow(FeedbackUiState())
    val uiState: StateFlow<FeedbackUiState> = _uiState.asStateFlow()

    fun onCategoryChange(category: FeedbackCategory) {
        updateFields { copy(category = category) }
    }

    fun onContentChange(value: String) {
        if (value.length > FeedbackLimits.MAX_CONTENT_LENGTH) return
        updateFields { copy(content = value) }
    }

    fun onContactChange(value: String) {
        if (value.length > MAX_CONTACT_LENGTH) return
        updateFields { copy(contact = value) }
    }

    fun onIncludeDiagnosticsChange(enabled: Boolean) {
        updateFields { copy(includeDiagnostics = enabled) }
    }

    /** 追加截图（超过 4 张的部分丢弃；单张超过 10 MB 提示）。 */
    fun addScreenshots(files: List<FeedbackScreenshot>) {
        val state = _uiState.value
        if (state.isSubmitting) return
        val tooLarge = files.any { it.bytes.size > FeedbackAttachmentPurpose.Screenshot.maxBytes }
        val accepted = files.filter { it.bytes.isNotEmpty() && it.bytes.size <= FeedbackAttachmentPurpose.Screenshot.maxBytes }
        val room = FeedbackLimits.MAX_SCREENSHOTS - state.screenshots.size
        _uiState.update {
            it.copy(
                screenshots = it.screenshots + accepted.take(room.coerceAtLeast(0)),
                errorMessage = if (tooLarge) AppText.string(R.string.v4_019s_feedback_error_too_large) else null,
                isSuccess = false,
            )
        }
    }

    fun removeScreenshot(id: String) {
        if (_uiState.value.isSubmitting) return
        updateFields { copy(screenshots = screenshots.filterNot { it.id == id }) }
    }

    fun showError(message: String) {
        _uiState.update { it.copy(errorMessage = message) }
    }

    fun submit() {
        val state = _uiState.value
        if (!state.canSubmit) return
        _uiState.update { it.copy(isSubmitting = true, errorMessage = null) }
        viewModelScope.launch {
            try {
                // 1. 截图：逐张上传，已上传的复用 key。
                val keys = mutableListOf<String>()
                for (shot in state.screenshots) {
                    val key = shot.uploadedKey ?: feedbackRepository.uploadAttachment(FeedbackAttachmentPurpose.Screenshot, shot.bytes, shot.contentType)
                    keys += key
                    if (shot.uploadedKey == null) {
                        _uiState.update { current -> current.copy(screenshots = current.screenshots.map { if (it.id == shot.id) it.withKey(key) else it }) }
                    }
                }
                // 2. 诊断日志（可选）：失败不阻断反馈本身。
                var logKey: String? = null
                if (state.includeDiagnostics && diagnostics != null) {
                    logKey =
                        runCatchingCancellable {
                            diagnostics.diagnosticLog()?.let { bytes -> feedbackRepository.uploadAttachment(FeedbackAttachmentPurpose.DiagnosticLog, bytes, "text/plain") }
                        }.getOrElse { error -> if (error is CancellationException) throw error else null }
                }
                feedbackRepository.submit(
                    FeedbackPayload(
                        category = state.category,
                        content = state.content,
                        contact = state.contact,
                        attachmentKeys = keys,
                        diagnosticLogKey = logKey,
                        clientInfo = if (state.includeDiagnostics) diagnostics?.clientInfo() else null,
                    ),
                )
                _uiState.value = FeedbackUiState(isSuccess = true)
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (error: Throwable) {
                _uiState.update { it.copy(isSubmitting = false, errorMessage = feedbackErrorMessage(error)) }
            }
        }
    }

    fun reset() {
        _uiState.value = FeedbackUiState()
    }

    private fun updateFields(block: FeedbackUiState.() -> FeedbackUiState) {
        _uiState.update { it.block().copy(errorMessage = null, isSuccess = false) }
    }

    private companion object {
        const val MAX_CONTACT_LENGTH = 120
    }
}

/** 反馈错误文案：参数 / 附件不合规（400/42201）给明确提示，其余沿用服务端文案本地化。 */
internal fun feedbackErrorMessage(error: Throwable): String {
    val failure = error as? NetworkFailure
    return when {
        failure?.code == 42201 -> AppText.string(R.string.v4_019s_feedback_error_invalid)
        failure?.statusCode == 413 -> AppText.string(R.string.v4_019s_feedback_error_too_large)
        failure?.statusCode == 429 -> AppText.string(R.string.v4_019s_feedback_error_rate_limited)
        else -> localizeServerError(error) ?: AppText.string(R.string.g2_feedback_submit_failed)
    }
}
