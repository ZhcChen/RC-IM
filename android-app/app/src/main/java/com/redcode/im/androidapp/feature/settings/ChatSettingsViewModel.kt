package com.redcode.im.androidapp.feature.settings

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.data.preferences.UserPreferenceStore
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError

data class ChatSettingsUiState(
    val autoDownloadMedia: Boolean = false,
    val cacheSizeBytes: Long = 0,
    val isClearingCache: Boolean = false,
    val cacheMessage: String? = null,
    val cacheError: String? = null,
)

class ChatSettingsViewModel(
    private val userPreferenceStore: UserPreferenceStore,
    private val mediaCacheSize: suspend () -> Long,
    private val clearMediaCache: suspend () -> Unit,
) : ViewModel() {
    private val _uiState = MutableStateFlow(ChatSettingsUiState())
    val uiState: StateFlow<ChatSettingsUiState> = _uiState.asStateFlow()

    init {
        load()
    }

    fun load() {
        viewModelScope.launch {
            val autoDownloadMedia = userPreferenceStore.privacy.first().autoDownloadMedia
            val size = runCatchingCancellable { mediaCacheSize() }.getOrDefault(0L)
            _uiState.value =
                _uiState.value.copy(
                    autoDownloadMedia = autoDownloadMedia,
                    cacheSizeBytes = size,
                    cacheMessage = null,
                    cacheError = null,
                )
        }
    }

    fun setAutoDownloadMedia(enabled: Boolean) {
        viewModelScope.launch {
            val current = userPreferenceStore.privacy.first()
            userPreferenceStore.setPrivacy(current.copy(autoDownloadMedia = enabled))
            _uiState.update { it.copy(autoDownloadMedia = enabled) }
        }
    }

    fun clearCache() {
        if (_uiState.value.isClearingCache) return
        _uiState.update { it.copy(isClearingCache = true, cacheMessage = null, cacheError = null) }
        viewModelScope.launch {
            runCatchingCancellable { clearMediaCache() }
                .onSuccess {
                    val size = runCatchingCancellable { mediaCacheSize() }.getOrDefault(0L)
                    _uiState.update {
                        it.copy(
                            isClearingCache = false,
                            cacheSizeBytes = size,
                            cacheMessage = AppText.string(R.string.g2_cache_cleared),
                        )
                    }
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            isClearingCache = false,
                            cacheError = localizeServerError(error) ?: AppText.string(R.string.g2_cache_clear_failed),
                        )
                    }
                }
        }
    }

    fun dismissCacheMessage() {
        _uiState.update { it.copy(cacheMessage = null, cacheError = null) }
    }
}
