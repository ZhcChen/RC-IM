package com.redcode.im.androidapp.feature.stickers

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.data.emoji.EmojiRepository
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError

data class StickerPackDetailUiState(
    val pack: StickerPack? = null,
    val isLoading: Boolean = false,
    val isMutating: Boolean = false,
    val errorMessage: String? = null,
)

class StickerPackDetailViewModel(
    private val emojiRepository: EmojiRepository,
    private val packId: String,
) : ViewModel() {
    private val _uiState = MutableStateFlow(StickerPackDetailUiState())
    val uiState: StateFlow<StickerPackDetailUiState> = _uiState.asStateFlow()

    init {
        refresh()
        // 其它入口（商店列表、我的贴纸）增删同一个包后同步“已添加”状态。
        viewModelScope.launch {
            emojiRepository.stickerPacksVersion.drop(1).collect { refresh() }
        }
    }

    fun refresh() {
        if (_uiState.value.isLoading) return
        viewModelScope.launch {
            _uiState.update { it.copy(isLoading = true, errorMessage = null) }
            runCatchingCancellable {
                val available = emojiRepository.fetchAvailablePacks()
                val mine = emojiRepository.fetchMyStickers()
                resolvePack(available, mine)
            }
                .onSuccess { pack ->
                    _uiState.update { it.copy(pack = pack, isLoading = false, isMutating = false) }
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            isLoading = false,
                            isMutating = false,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_sticker_pack_load_failed),
                        )
                    }
                }
        }
    }

    fun togglePack() {
        val current = _uiState.value.pack ?: return
        if (_uiState.value.isMutating) return
        _uiState.update { it.copy(isMutating = true, errorMessage = null) }
        viewModelScope.launch {
            val action =
                runCatchingCancellable {
                    if (current.isAdded) {
                        emojiRepository.removePack(current.id)
                    } else {
                        emojiRepository.addPack(current.id, isSuite = current.isSuite)
                    }
                }
            action
                .onSuccess { refresh() }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            isMutating = false,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_operation_failed_retry),
                        )
                    }
                }
        }
    }

    private fun resolvePack(
        available: List<StickerPack>,
        mine: List<StickerPack>,
    ): StickerPack {
        val metadata =
            available.firstOrNull { it.id == packId }
                ?: mine.firstOrNull { it.id == packId }
                ?: error(AppText.string(R.string.sticker_pack_not_found))
        val added = metadata.isAdded || mine.any { it.id == packId }
        val items =
            if (metadata.isSuite) {
                mine.filter { it.suiteId == packId }.flatMap { it.items }
            } else {
                mine.firstOrNull { it.id == packId }?.items.orEmpty()
            }
        return metadata.copy(items = items, isAdded = added)
    }
}
