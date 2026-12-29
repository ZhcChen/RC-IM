package com.redcode.im.androidapp.feature.settings

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.core.model.LoginHistoryRecord
import com.redcode.im.androidapp.data.auth.AuthRepository
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError

data class LoginHistoryUiState(
    val isLoading: Boolean = false,
    val records: List<LoginHistoryRecord> = emptyList(),
    val errorMessage: String? = null,
)

class LoginHistoryViewModel(
    private val authRepository: AuthRepository,
) : ViewModel() {
    private val _uiState = MutableStateFlow(LoginHistoryUiState())
    val uiState: StateFlow<LoginHistoryUiState> = _uiState.asStateFlow()

    fun refresh() {
        viewModelScope.launch {
            _uiState.update { it.copy(isLoading = true, errorMessage = null) }
            runCatchingCancellable { authRepository.loginHistory() }
                .onSuccess { records ->
                    _uiState.value =
                        _uiState.value.copy(
                            isLoading = false,
                            records = records,
                            errorMessage = null,
                        )
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            isLoading = false,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_login_history_load_failed),
                        )
                    }
                }
        }
    }
}
