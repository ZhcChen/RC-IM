package com.redcode.im.androidapp.feature.rooms.v4

import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.GroupBan
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.network.NetworkErrorKind
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.network.networkErrorPresentation
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

/** 群封禁名单页状态（D15）：仅群主 / 管理员可进入，服务端对其他人返回 403。 */
data class V4GroupBansUiState(
    val phase: Phase = Phase.Loading,
    val bans: List<GroupBan> = emptyList(),
    /** 服务端统计的仍生效封禁总数（解封后本地同步减 1）。 */
    val total: Long = 0,
    val nextCursor: String? = null,
    val hasMore: Boolean = false,
    val isLoadingMore: Boolean = false,
    /** 加载下一页失败的可读原因；已加载的列表保持不变，页面显示重试。 */
    val loadMoreError: String? = null,
    /** 正在解封的用户（提交锁，期间不重复提交）。 */
    val busyUserId: String? = null,
    /** 一次性提示（轻提示），显示后由页面清除。 */
    val toast: String? = null,
) {
    sealed interface Phase {
        data object Loading : Phase
        data object Loaded : Phase
        data class Failed(val message: String) : Phase
    }
}

class V4GroupBansViewModel(
    private val roomId: String,
    private val repository: RoomRepository,
    private val pageSize: Int = PAGE_SIZE,
) : ViewModel() {
    private val state = MutableStateFlow(V4GroupBansUiState())
    val uiState: StateFlow<V4GroupBansUiState> = state.asStateFlow()

    /** 每次整页刷新自增；过期的分页 / 刷新结果直接丢弃，避免旧页覆盖新列表。 */
    private var generation = 0L

    /** 加载（或刷新）第一页。已有列表时刷新失败只提示，不清空列表。 */
    fun load() {
        val requestGeneration = ++generation
        if (state.value.bans.isEmpty()) state.update { it.copy(phase = V4GroupBansUiState.Phase.Loading) }
        state.update { it.copy(isLoadingMore = false, loadMoreError = null) }
        viewModelScope.launch {
            try {
                val page = repository.listBans(roomId, pageSize, null)
                if (requestGeneration != generation) return@launch
                state.update {
                    it.copy(
                        phase = V4GroupBansUiState.Phase.Loaded,
                        bans = page.bans.distinctBy { ban -> ban.userId },
                        total = page.total,
                        nextCursor = page.nextCursor,
                        hasMore = page.hasMore,
                    )
                }
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                if (requestGeneration != generation) return@launch
                val message = errorText(error, R.string.v4_groups_bans_load_failed)
                state.update {
                    if (it.bans.isEmpty()) it.copy(phase = V4GroupBansUiState.Phase.Failed(message))
                    else it.copy(phase = V4GroupBansUiState.Phase.Loaded, toast = message)
                }
            }
        }
    }

    /** 上滑加载下一页；没有更多、正在加载或首屏未成功时不发请求。失败后再次调用即重试。 */
    fun loadMore() {
        val current = state.value
        if (current.phase != V4GroupBansUiState.Phase.Loaded || !current.hasMore || current.isLoadingMore) return
        val cursor = current.nextCursor?.takeIf { it.isNotBlank() } ?: return
        val requestGeneration = generation
        state.update { it.copy(isLoadingMore = true, loadMoreError = null) }
        viewModelScope.launch {
            try {
                val page = repository.listBans(roomId, pageSize, cursor)
                if (requestGeneration != generation) return@launch
                // 游标不前进会导致无限请求：视为响应不合法，停止翻页并提示。
                require(!page.hasMore || (!page.nextCursor.isNullOrBlank() && page.nextCursor != cursor)) {
                    AppText.string(R.string.v4_groups_bans_load_failed)
                }
                state.update {
                    val known = it.bans.mapTo(HashSet()) { ban -> ban.userId }
                    it.copy(
                        bans = it.bans + page.bans.filter { ban -> known.add(ban.userId) },
                        total = page.total,
                        nextCursor = page.nextCursor,
                        hasMore = page.hasMore,
                        isLoadingMore = false,
                    )
                }
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                if (requestGeneration != generation) return@launch
                state.update { it.copy(isLoadingMore = false, loadMoreError = errorText(error, R.string.v4_groups_bans_load_failed)) }
            }
        }
    }

    /**
     * 解除封禁：成功（204）后从列表移除；404 表示已不在封禁中，同样移除并重新拉取第一页校准；
     * 其他失败保留该行并给出可读错误（403 无权限、网络失败等）。
     */
    fun unban(ban: GroupBan) {
        if (state.value.busyUserId != null) return
        state.update { it.copy(busyUserId = ban.userId) }
        viewModelScope.launch {
            try {
                repository.unbanMember(roomId, ban.userId)
                state.update { it.removing(ban.userId, AppText.string(R.string.v4_groups_unban_done, ban.displayName)) }
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                if ((error as? NetworkFailure)?.statusCode == 404) {
                    state.update { it.removing(ban.userId, AppText.string(R.string.v4_groups_unban_already, ban.displayName)) }
                    load()
                } else {
                    state.update { it.copy(busyUserId = null, toast = errorText(error, R.string.v4_groups_unban_failed)) }
                }
            }
        }
    }

    fun consumeToast() {
        state.update { it.copy(toast = null) }
    }

    private fun V4GroupBansUiState.removing(userId: String, message: String): V4GroupBansUiState {
        val removed = bans.any { it.userId == userId }
        return copy(
            bans = bans.filterNot { it.userId == userId },
            total = if (removed) (total - 1).coerceAtLeast(0) else total,
            busyUserId = null,
            toast = message,
        )
    }

    private fun errorText(error: Throwable, fallbackRes: Int): String {
        when (error.networkErrorPresentation()?.kind) {
            NetworkErrorKind.Connection -> return AppText.string(R.string.network_unstable)
            NetworkErrorKind.Timeout -> return AppText.string(R.string.network_request_timeout)
            NetworkErrorKind.ServiceUnavailable -> return AppText.string(R.string.service_unavailable)
            null -> Unit
        }
        return localizeServerError(error) ?: AppText.string(fallbackRes)
    }

    companion object {
        const val PAGE_SIZE = 50
    }
}
