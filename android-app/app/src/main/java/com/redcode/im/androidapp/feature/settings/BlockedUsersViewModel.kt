package com.redcode.im.androidapp.feature.settings

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.core.model.BlockedUser
import com.redcode.im.androidapp.data.blocked.BlockedRepository
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError

data class BlockedUsersUiState(
    val isLoading: Boolean = false,
    val users: List<BlockedUser> = emptyList(),
    val operatingUserId: String? = null,
    val errorMessage: String? = null,
    val successMessage: String? = null,
)

class BlockedUsersViewModel(
    private val blockedRepository: BlockedRepository,
) : ViewModel() {
    private val _uiState = MutableStateFlow(BlockedUsersUiState())
    val uiState: StateFlow<BlockedUsersUiState> = _uiState.asStateFlow()

    fun refresh() {
        viewModelScope.launch {
            _uiState.update {
                it.copy(
                    isLoading = true,
                    errorMessage = null,
                    successMessage = null,
                )
            }
            runCatchingCancellable { blockedRepository.listBlocked() }
                .onSuccess { users ->
                    _uiState.update {
                        it.copy(
                            isLoading = false,
                            users = users,
                            errorMessage = null,
                        )
                    }
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            isLoading = false,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_blocked_load_failed),
                        )
                    }
                }
        }
    }

    fun unblock(userId: String) {
        val state = _uiState.value
        if (state.operatingUserId != null || state.users.none { it.userId == userId }) return
        _uiState.update {
            it.copy(
                operatingUserId = userId,
                errorMessage = null,
                successMessage = null,
            )
        }
        viewModelScope.launch {
            runCatchingCancellable { blockedRepository.unblockUser(userId) }
                .onSuccess {
                    _uiState.update {
                        it.copy(
                            operatingUserId = null,
                            users = it.users.filterNot { user -> user.userId == userId },
                            successMessage = AppText.string(R.string.g2_unblock_success),
                        )
                    }
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            operatingUserId = null,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_unblock_failed),
                        )
                    }
                }
        }
    }

    /**
     * 拉黑（011 T028 v4 资料页“加入黑名单”，组合现有 `blockUser` 接口）：成功后把对方并入列表并重新拉取；
     * 结果通过 [onResult] 交给调用方提示。
     */
    fun block(userId: String, username: String = "", nickname: String? = null, onResult: (Boolean) -> Unit = {}) {
        val state = _uiState.value
        if (state.operatingUserId != null || userId.isBlank()) return
        _uiState.update { it.copy(operatingUserId = userId, errorMessage = null, successMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable { blockedRepository.blockUser(userId) }
                .onSuccess {
                    _uiState.update {
                        it.copy(
                            operatingUserId = null,
                            users =
                                if (it.users.any { user -> user.userId == userId }) it.users
                                else listOf(BlockedUser(userId = userId, username = username, nickname = nickname)) + it.users,
                        )
                    }
                    onResult(true)
                    refresh()
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(
                            operatingUserId = null,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.v4_ct_block_failed),
                        )
                    }
                    onResult(false)
                }
        }
    }

    /** 解除拉黑并回调结果（资料页 / 黑名单页提示用）。 */
    fun unblock(userId: String, onResult: (Boolean) -> Unit) {
        val state = _uiState.value
        if (state.operatingUserId != null) return
        _uiState.update { it.copy(operatingUserId = userId, errorMessage = null, successMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable { blockedRepository.unblockUser(userId) }
                .onSuccess {
                    _uiState.update { it.copy(operatingUserId = null, users = it.users.filterNot { user -> user.userId == userId }) }
                    onResult(true)
                }
                .onFailure { error ->
                    _uiState.update {
                        it.copy(operatingUserId = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_unblock_failed))
                    }
                    onResult(false)
                }
        }
    }

    fun isBlocked(userId: String): Boolean = _uiState.value.users.any { it.userId == userId }

    fun dismissSuccess() {
        _uiState.update { it.copy(successMessage = null) }
    }
}
