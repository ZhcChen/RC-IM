package com.redcode.im.androidapp.feature.settings

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.core.model.AuthDevice
import com.redcode.im.androidapp.data.auth.AuthRepository
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError

data class LoginDevicesUiState(
    val isLoading: Boolean = false,
    val devices: List<AuthDevice> = emptyList(),
    val operatingDeviceId: String? = null,
    val errorMessage: String? = null,
    val successMessage: String? = null,
) {
    val activeDevices: List<AuthDevice>
        get() = devices.filter { it.revokedAt == null }
}

class LoginDevicesViewModel(
    private val authRepository: AuthRepository,
) : ViewModel() {
    private val _uiState = MutableStateFlow(LoginDevicesUiState())
    val uiState: StateFlow<LoginDevicesUiState> = _uiState.asStateFlow()

    init {
        refresh()
    }

    fun refresh() {
        viewModelScope.launch {
            _uiState.update { it.copy(isLoading = true, errorMessage = null) }
            runCatchingCancellable { authRepository.listAuthDevices() }
                .onSuccess { devices ->
                    _uiState.value =
                        _uiState.value.copy(
                            isLoading = false,
                            devices = devices,
                            errorMessage = null,
                        )
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            isLoading = false,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_devices_load_failed),
                        )
                    }
                }
        }
    }

    fun revoke(deviceId: String) {
        val state = _uiState.value
        val device = state.activeDevices.firstOrNull { it.deviceId == deviceId } ?: return
        if (device.isCurrent || state.operatingDeviceId != null) return
        _uiState.update {
            it.copy(
                operatingDeviceId = deviceId,
                errorMessage = null,
                successMessage = null,
            )
        }
        viewModelScope.launch {
            runCatchingCancellable { authRepository.revokeAuthDevice(deviceId) }
                .onSuccess {
                    _uiState.update {
                        it.copy(
                            operatingDeviceId = null,
                            devices = it.devices.filterNot { active -> active.deviceId == deviceId },
                            successMessage = AppText.string(R.string.g2_device_revoked),
                        )
                    }
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            operatingDeviceId = null,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_revoke_failed),
                        )
                    }
                }
        }
    }

    fun dismissSuccess() {
        _uiState.update { it.copy(successMessage = null) }
    }
}
