package com.redcode.im.androidapp.feature.stickers

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.data.emoji.EmojiRepository
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError

data class StickerStoreUiState(
    val query: String = "",
    val packs: List<StickerPack> = emptyList(),
    val isLoading: Boolean = false,
    val errorMessage: String? = null,
    val mutatingIds: Set<String> = emptySet(),
)

class StickerStoreViewModel(
    private val emojiRepository: EmojiRepository,
) : ViewModel() {
    private val _uiState = MutableStateFlow(StickerStoreUiState())
    val uiState: StateFlow<StickerStoreUiState> = _uiState.asStateFlow()

    private var searchJob: Job? = null

    init {
        refresh()
        // 在“我的贴纸”或详情页增删后，静默刷新“已添加”状态（不显示加载态，失败保留当前列表）。
        viewModelScope.launch {
            emojiRepository.stickerPacksVersion.drop(1).collect {
                val query = _uiState.value.query.trim()
                runCatchingCancellable {
                    if (query.isBlank()) emojiRepository.fetchAvailablePacks() else emojiRepository.searchAvailablePacks(query)
                }.onSuccess { packs ->
                    _uiState.update { state -> if (state.query.trim() == query) state.copy(packs = packs) else state }
                }
            }
        }
    }

    fun onQueryChange(value: String) {
        val normalized = value.take(MAX_QUERY_LENGTH)
        _uiState.update {
            it.copy(
                query = normalized,
                errorMessage = null,
            )
        }
        searchJob?.cancel()
        if (normalized.isBlank()) {
            refresh()
        } else {
            searchJob =
                viewModelScope.launch {
                    delay(SEARCH_DEBOUNCE_MS)
                    searchInternal(normalized.trim())
                }
        }
    }

    fun refresh() {
        if (_uiState.value.isLoading) return
        viewModelScope.launch {
            _uiState.update { it.copy(isLoading = true, errorMessage = null) }
            runCatchingCancellable { emojiRepository.fetchAvailablePacks() }
                .onSuccess { packs ->
                    _uiState.update { it.copy(packs = packs, isLoading = false) }
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            isLoading = false,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_sticker_store_load_failed),
                        )
                    }
                }
        }
    }

    fun togglePack(pack: StickerPack) {
        if (pack.id in _uiState.value.mutatingIds) return
        _uiState.update {
            it.copy(
                mutatingIds = it.mutatingIds + pack.id,
                errorMessage = null,
            )
        }
        viewModelScope.launch {
            val action =
                runCatchingCancellable {
                    if (pack.isAdded) {
                        emojiRepository.removePack(pack.id)
                    } else {
                        emojiRepository.addPack(pack.id, isSuite = pack.isSuite)
                    }
                }
            action
                .onSuccess {
                    _uiState.update { state ->
                        state.copy(
                            packs =
                                state.packs.map { current ->
                                    if (current.id == pack.id) {
                                        current.copy(isAdded = !pack.isAdded)
                                    } else {
                                        current
                                    }
                                },
                            mutatingIds = state.mutatingIds - pack.id,
                        )
                    }
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            mutatingIds = it.mutatingIds - pack.id,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_operation_failed_retry),
                        )
                    }
                }
        }
    }

    private fun searchInternal(keyword: String) {
        viewModelScope.launch {
            _uiState.update { it.copy(isLoading = true, errorMessage = null) }
            runCatchingCancellable { emojiRepository.searchAvailablePacks(keyword) }
                .onSuccess { packs ->
                    _uiState.update { it.copy(packs = packs, isLoading = false) }
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            isLoading = false,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_search_failed_retry),
                        )
                    }
                }
        }
    }

    private companion object {
        const val MAX_QUERY_LENGTH = 80
        const val SEARCH_DEBOUNCE_MS = 300L
    }
}
