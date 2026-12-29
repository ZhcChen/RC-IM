package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.FavoriteMessage
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

data class FavoritesUiState(
    val favorites: List<FavoriteMessage> = emptyList(),
    val isLoading: Boolean = false,
    val errorMessage: String? = null,
    val removingIds: Set<String> = emptySet(),
    val removalError: String? = null,
)

class FavoritesViewModel(
    private val chatRepository: ChatRepository,
) : ViewModel() {
    private val _uiState = MutableStateFlow(FavoritesUiState())
    val uiState: StateFlow<FavoritesUiState> = _uiState.asStateFlow()

    init {
        refresh()
    }

    fun refresh() {
        if (_uiState.value.isLoading) return
        viewModelScope.launch {
            _uiState.update { it.copy(isLoading = true, errorMessage = null) }
            runCatchingCancellable { chatRepository.fetchFavorites() }
                .onSuccess { favorites ->
                    _uiState.value = FavoritesUiState(favorites = favorites, isLoading = false)
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            isLoading = false,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_favorites_load_failed),
                        )
                    }
                }
        }
    }

    fun removeFavorite(favorite: FavoriteMessage) {
        if (favorite.messageId in _uiState.value.removingIds) return
        _uiState.update {
            it.copy(
                removingIds = it.removingIds + favorite.messageId,
                removalError = null,
            )
        }
        viewModelScope.launch {
            runCatchingCancellable {
                chatRepository.favoriteMessage(
                    roomId = favorite.roomId,
                    messageId = favorite.messageId,
                    favorite = false,
                )
            }
                .onSuccess {
                    _uiState.update { state ->
                        state.copy(
                            favorites = state.favorites.filterNot { it.messageId == favorite.messageId },
                            removingIds = state.removingIds - favorite.messageId,
                        )
                    }
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            removingIds = it.removingIds - favorite.messageId,
                            removalError = localizeServerError(error) ?: AppText.string(R.string.g1_unfavorite_failed_retry),
                        )
                    }
                }
        }
    }

    fun dismissRemovalError() {
        _uiState.update { it.copy(removalError = null) }
    }
}
