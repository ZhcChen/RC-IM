package com.redcode.im.androidapp.feature.discover

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.data.qr.QRRepository
import com.redcode.im.androidapp.data.qr.QrSessionStatus
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

enum class QrConfirmPhase {
    Loading,
    Pending,
    Confirmed,
    Rejected,
    Expired,
    Error,
}

data class QrLoginConfirmUiState(
    val phase: QrConfirmPhase = QrConfirmPhase.Loading,
    val errorMessage: String? = null,
    val isSubmitting: Boolean = false,
)

class QrLoginConfirmViewModel(
    private val qrRepository: QRRepository,
    private val qrId: String,
) : ViewModel() {
    private val _uiState = MutableStateFlow(QrLoginConfirmUiState())
    val uiState: StateFlow<QrLoginConfirmUiState> = _uiState.asStateFlow()

    init {
        refresh()
    }

    fun refresh() {
        viewModelScope.launch {
            _uiState.update { it.copy(phase = QrConfirmPhase.Loading, errorMessage = null, isSubmitting = false) }
            runCatchingCancellable { qrRepository.sessionStatus(qrId) }
                .onSuccess { status ->
                    _uiState.value =
                        QrLoginConfirmUiState(
                            phase =
                                when (status.status) {
                                    QrSessionStatus.Pending -> QrConfirmPhase.Pending
                                    QrSessionStatus.Confirmed -> QrConfirmPhase.Confirmed
                                    QrSessionStatus.Cancelled -> QrConfirmPhase.Rejected
                                    QrSessionStatus.Expired -> QrConfirmPhase.Expired
                                    QrSessionStatus.Unknown -> QrConfirmPhase.Error
                                },
                            errorMessage =
                                if (status.status == QrSessionStatus.Unknown) {
                                    AppText.string(R.string.g1_qr_login_status_unknown)
                                } else {
                                    null
                                },
                        )
                }
                .onFailure { error ->
                    _uiState.value =
                        QrLoginConfirmUiState(
                            phase = QrConfirmPhase.Error,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.login_request_load_failed),
                        )
                }
        }
    }

    fun confirm(
        deviceName: String? = null,
        platform: String? = null,
    ) {
        if (_uiState.value.phase != QrConfirmPhase.Pending || _uiState.value.isSubmitting) return
        _uiState.update { it.copy(isSubmitting = true, errorMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable {
                qrRepository.confirm(
                    qrId = qrId,
                    deviceName = deviceName,
                    platform = platform,
                )
            }
                .onSuccess {
                    _uiState.value = QrLoginConfirmUiState(phase = QrConfirmPhase.Confirmed)
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            phase = QrConfirmPhase.Pending,
                            isSubmitting = false,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_confirm_failed_retry),
                        )
                    }
                }
        }
    }

    fun reject() {
        if (_uiState.value.phase != QrConfirmPhase.Pending || _uiState.value.isSubmitting) return
        _uiState.update { it.copy(isSubmitting = true, errorMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable { qrRepository.cancel(qrId) }
                .onSuccess {
                    _uiState.value = QrLoginConfirmUiState(phase = QrConfirmPhase.Rejected)
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            phase = QrConfirmPhase.Pending,
                            isSubmitting = false,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_reject_failed_retry),
                        )
                    }
                }
        }
    }
}
