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

data class PasswordUiState(
    val currentPassword: String = "",
    val newPassword: String = "",
    val confirmation: String = "",
    val isSubmitting: Boolean = false,
    val errorMessage: String? = null,
    val isSuccess: Boolean = false,
) {
    val canSubmit: Boolean
        get() = currentPassword.isNotEmpty() && newPassword.isNotEmpty() && confirmation.isNotEmpty() && !isSubmitting
}

class PasswordViewModel(private val authRepository: AuthRepository) : ViewModel() {
    private val _uiState = MutableStateFlow(PasswordUiState())
    val uiState: StateFlow<PasswordUiState> = _uiState.asStateFlow()

    fun onCurrentPasswordChange(value: String) = updateFields { copy(currentPassword = value) }
    fun onNewPasswordChange(value: String) = updateFields { copy(newPassword = value) }
    fun onConfirmationChange(value: String) = updateFields { copy(confirmation = value) }

    fun submit() {
        val state = _uiState.value
        if (!state.canSubmit) return
        val error = validate(state)
        if (error != null) {
            _uiState.update { it.copy(errorMessage = error) }
            return
        }
        _uiState.update { it.copy(isSubmitting = true, errorMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable { authRepository.changePassword(state.currentPassword, state.newPassword) }
                .onSuccess { _uiState.value = PasswordUiState(isSuccess = true) }
                .onFailure { error ->
                    _uiState.update { it.copy(isSubmitting = false, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_password_change_failed)) }
                }
        }
    }

    fun reset() {
        _uiState.value = PasswordUiState()
    }

    private fun updateFields(block: PasswordUiState.() -> PasswordUiState) {
        _uiState.update { it.block().copy(errorMessage = null, isSuccess = false) }
    }

    private fun validate(state: PasswordUiState): String? =
        when {
            state.newPassword.length < 8 -> AppText.string(R.string.g2_new_password_too_short)
            !state.newPassword.any(Char::isLetter) || !state.newPassword.any(Char::isDigit) -> AppText.string(R.string.g2_new_password_need_mix)
            state.newPassword.any(Char::isWhitespace) -> AppText.string(R.string.g2_new_password_no_space)
            state.newPassword != state.confirmation -> AppText.string(R.string.g2_new_password_mismatch)
            state.currentPassword == state.newPassword -> AppText.string(R.string.g2_new_password_same)
            else -> null
        }
}
