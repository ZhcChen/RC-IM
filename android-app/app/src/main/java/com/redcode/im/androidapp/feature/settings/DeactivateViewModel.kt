package com.redcode.im.androidapp.feature.settings

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.data.auth.AuthRepository
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError

data class DeactivateUiState(
    val confirmation: String = "",
    val agreed: Boolean = false,
    val isSubmitting: Boolean = false,
    val errorMessage: String? = null,
    val isSuccess: Boolean = false,
) {
    val canSubmit: Boolean
        get() = confirmation == AppText.string(R.string.deactivate_account) && agreed && !isSubmitting
}

class DeactivateViewModel(
    private val authRepository: AuthRepository,
) : ViewModel() {
    private val _uiState = MutableStateFlow(DeactivateUiState())
    val uiState: StateFlow<DeactivateUiState> = _uiState.asStateFlow()

    fun onConfirmationChange(value: String) {
        if (value.length > MAX_CONFIRMATION_LENGTH) return
        updateFields { copy(confirmation = value) }
    }

    fun onAgreedChange(agreed: Boolean) {
        updateFields { copy(agreed = agreed) }
    }

    fun submit() {
        val state = _uiState.value
        if (!state.canSubmit) return
        _uiState.update { it.copy(isSubmitting = true, errorMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable { authRepository.deactivateAccount() }
                .onSuccess {
                    _uiState.value = DeactivateUiState(isSuccess = true)
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            isSubmitting = false,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_deactivate_failed),
                        )
                    }
                }
        }
    }

    fun reset() {
        _uiState.value = DeactivateUiState()
    }

    private fun updateFields(block: DeactivateUiState.() -> DeactivateUiState) {
        _uiState.update { it.block().copy(errorMessage = null, isSuccess = false) }
    }

    private companion object {
        const val MAX_CONFIRMATION_LENGTH = 20
    }
}
