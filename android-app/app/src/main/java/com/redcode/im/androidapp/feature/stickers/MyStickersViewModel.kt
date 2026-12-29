package com.redcode.im.androidapp.feature.stickers

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.data.emoji.EmojiRepository
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError

data class MyStickersUiState(
    val packs: List<StickerPack> = emptyList(),
    val isLoading: Boolean = false,
    val errorMessage: String? = null,
    val removingIds: Set<String> = emptySet(),
    val operationMessage: String? = null,
)

class MyStickersViewModel(
    private val emojiRepository: EmojiRepository,
) : ViewModel() {
    private val _uiState = MutableStateFlow(MyStickersUiState())
    val uiState: StateFlow<MyStickersUiState> = _uiState.asStateFlow()

    private var loadJob: Job? = null

    init {
        refresh()
        // 页面实例常驻（RedCodeApp 里 remember 一次）：商店 / 详情页 / 本页增删贴纸包后按服务端重新拉取。
        viewModelScope.launch {
            emojiRepository.stickerPacksVersion.drop(1).collect { reload() }
        }
    }

    fun refresh() {
        if (_uiState.value.isLoading) return
        reload()
    }

    /** 取消进行中的加载并重新拉取（变更通知不能因为“正在加载”被丢掉）。 */
    private fun reload() {
        loadJob?.cancel()
        loadJob = viewModelScope.launch {
            _uiState.update { it.copy(isLoading = true, errorMessage = null) }
            runCatchingCancellable { emojiRepository.fetchMyStickers() }
                .onSuccess { packs ->
                    _uiState.update { it.copy(packs = packs, isLoading = false, errorMessage = null) }
                }
                .onFailure { error ->
                    // 被下一次 reload 取消：不显示错误，由新的加载接管状态。
                    if (error is CancellationException) throw error
                    _uiState.update {
                        it.copy(
                            isLoading = false,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_stickers_load_failed),
                        )
                    }
                }
        }
    }

    fun removePack(pack: StickerPack) {
        if (pack.id in _uiState.value.removingIds) return
        _uiState.update {
            it.copy(
                removingIds = it.removingIds + pack.id,
                errorMessage = null,
                operationMessage = null,
            )
        }
        viewModelScope.launch {
            runCatchingCancellable { emojiRepository.removePack(pack.id) }
                .onSuccess {
                    _uiState.update { state ->
                        state.copy(
                            packs = state.packs.filterNot { it.id == pack.id },
                            removingIds = state.removingIds - pack.id,
                            operationMessage = AppText.string(R.string.g2_sticker_pack_removed),
                        )
                    }
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            removingIds = it.removingIds - pack.id,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_remove_failed_retry),
                        )
                    }
                }
        }
    }

    fun dismissMessage() {
        _uiState.update { it.copy(operationMessage = null) }
    }
}
