package com.redcode.im.androidapp.feature.rooms.v4

import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.JoinRequestStatus
import com.redcode.im.androidapp.data.rooms.GroupInviteJoinResultKind
import com.redcode.im.androidapp.data.rooms.GroupInviteLink
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkList
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkPreview
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkRepository
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkStatus
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.data.rooms.isInviteLinkEndpointMissing
import com.redcode.im.androidapp.ui.i18n.AppText
import java.time.Instant
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

/**
 * 服务端是否支持邀请链接（进程内记住）：v3 服务端 404/405 后不再请求，所有邀请链接入口隐藏。
 * 切换账号 / 服务端时由 [reset] 清除。
 */
object V4InviteLinkSupport {
    private val missing = MutableStateFlow(false)
    val isMissingFlow: StateFlow<Boolean> = missing.asStateFlow()
    val isMissing: Boolean get() = missing.value

    fun markMissing() {
        missing.value = true
    }

    fun reset() {
        missing.value = false
    }
}

// region 邀请链接管理

data class V4InviteLinksUiState(
    val phase: Phase = Phase.Loading,
    val links: List<GroupInviteLink> = emptyList(),
    val maxActiveLinks: Int = GroupInviteLinkList.DEFAULT_MAX_ACTIVE_LINKS,
    val isCreating: Boolean = false,
    val busyLinkId: String? = null,
    val errorMessage: String? = null,
    /** 一次性提示（轻提示），显示后由页面清除。 */
    val toast: String? = null,
) {
    sealed interface Phase {
        data object Loading : Phase
        data object Loaded : Phase
        data class Failed(val message: String) : Phase
        data object Unsupported : Phase
    }
}

class V4InviteLinksViewModel(
    private val roomId: String,
    private val repository: GroupInviteLinkRepository,
    private val now: () -> Instant = Instant::now,
) : ViewModel() {
    private val state = MutableStateFlow(V4InviteLinksUiState())
    val uiState: StateFlow<V4InviteLinksUiState> = state.asStateFlow()

    fun now(): Instant = now.invoke()

    fun stateOf(link: GroupInviteLink): V4InviteLinkState = V4InviteLinkState.derive(link, now())

    /** 当前链接：最新的有效链接（服务端新建的在前）。 */
    fun currentLink(links: List<GroupInviteLink> = state.value.links): GroupInviteLink? = links.firstOrNull { stateOf(it).isUsable }

    /** 其它链接（含已失效），用于状态列表。 */
    fun otherLinks(links: List<GroupInviteLink> = state.value.links): List<GroupInviteLink> {
        val current = currentLink(links)?.id
        return links.filter { it.id != current }
    }

    fun activeCount(links: List<GroupInviteLink> = state.value.links): Int = links.count { stateOf(it).isUsable }

    fun canCreateMore(value: V4InviteLinksUiState = state.value): Boolean = activeCount(value.links) < value.maxActiveLinks

    fun load() {
        if (V4InviteLinkSupport.isMissing) {
            state.update { it.copy(phase = V4InviteLinksUiState.Phase.Unsupported) }
            return
        }
        if (state.value.links.isEmpty()) state.update { it.copy(phase = V4InviteLinksUiState.Phase.Loading) }
        viewModelScope.launch {
            try {
                val list = repository.list(roomId)
                state.update { it.copy(phase = V4InviteLinksUiState.Phase.Loaded, links = list.links, maxActiveLinks = list.maxActiveLinks) }
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                if (error.isInviteLinkEndpointMissing()) {
                    V4InviteLinkSupport.markMissing()
                    state.update { it.copy(phase = V4InviteLinksUiState.Phase.Unsupported) }
                } else {
                    val message = v4GenericErrorText(error)
                    state.update {
                        if (it.links.isEmpty()) {
                            it.copy(phase = V4InviteLinksUiState.Phase.Failed(message))
                        } else {
                            it.copy(phase = V4InviteLinksUiState.Phase.Loaded, errorMessage = message)
                        }
                    }
                }
            }
        }
    }

    /** 创建新链接；设置不合法时不发请求，返回 false。群开启入群审批时 [forceReview]。 */
    fun create(draft: V4InviteLinkDraft, forceReview: Boolean = false): Boolean {
        draft.validate()?.let { problem ->
            state.update { it.copy(errorMessage = AppText.string(problem.messageRes)) }
            return false
        }
        if (state.value.isCreating) return false
        state.update { it.copy(isCreating = true, errorMessage = null) }
        viewModelScope.launch {
            try {
                val link = repository.create(roomId, draft.request(forceReview))
                state.update {
                    it.copy(
                        links = listOf(link) + it.links.filter { existing -> existing.id != link.id },
                        isCreating = false,
                        phase = V4InviteLinksUiState.Phase.Loaded,
                        toast = AppText.string(R.string.v4_groups_link_created),
                    )
                }
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                state.update { it.copy(isCreating = false, errorMessage = v4InviteLinkManageError(error)) }
            }
        }
        return true
    }

    /** 重置：撤销旧链接并以相同设置生成新链接。 */
    fun reset(link: GroupInviteLink) {
        if (state.value.busyLinkId != null) return
        state.update { it.copy(busyLinkId = link.id, errorMessage = null) }
        viewModelScope.launch {
            try {
                val result = repository.reset(roomId, link.id)
                state.update {
                    it.copy(
                        links =
                            listOf(result.link) +
                                it.links.map { existing -> if (existing.id == result.revoked.id) result.revoked else existing }.filter { existing -> existing.id != result.link.id },
                        busyLinkId = null,
                        toast = AppText.string(R.string.v4_groups_link_reset_done),
                    )
                }
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                state.update { it.copy(busyLinkId = null, errorMessage = v4InviteLinkManageError(error)) }
            }
        }
    }

    fun delete(link: GroupInviteLink) {
        if (state.value.busyLinkId != null) return
        state.update { it.copy(busyLinkId = link.id, errorMessage = null) }
        viewModelScope.launch {
            try {
                repository.delete(roomId, link.id)
                state.update {
                    it.copy(links = it.links.filter { existing -> existing.id != link.id }, busyLinkId = null, toast = AppText.string(R.string.v4_groups_link_deleted))
                }
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                state.update { it.copy(busyLinkId = null, errorMessage = v4InviteLinkManageError(error)) }
            }
        }
    }

    fun consumeToast() {
        state.update { it.copy(toast = null) }
    }

    fun clearError() {
        state.update { it.copy(errorMessage = null) }
    }
}

// endregion

// region 通过链接加群

data class V4JoinByLinkUiState(
    val code: String? = null,
    val phase: Phase = Phase.Idle,
    val isSubmitting: Boolean = false,
    /** 加入失败但页面状态不变时的提示（网络等）。 */
    val notice: String? = null,
    /** 已加入（或本就在群内）后的群 ID。 */
    val joinedRoomId: String? = null,
    /** 粘贴的内容无法识别。 */
    val inputInvalid: Boolean = false,
    /** 刚加入成功（页面据此提示并刷新会话列表），显示后清除。 */
    val justJoined: Boolean = false,
) {
    sealed interface Phase {
        /** 还没有邀请码（“通过链接加入”入口，等待粘贴）。 */
        data object Idle : Phase
        data object Loading : Phase
        data class Ready(val preview: GroupInviteLinkPreview, val state: V4InviteJoinState) : Phase
        data class Failed(val error: V4InviteJoinError) : Phase
    }

    val preview: GroupInviteLinkPreview? get() = (phase as? Phase.Ready)?.preview
    val joinState: V4InviteJoinState? get() = (phase as? Phase.Ready)?.state
    val roomId: String? get() = preview?.room?.id ?: joinedRoomId
}

class V4GroupJoinByLinkViewModel(
    private val repository: GroupInviteLinkRepository,
    private val roomRepository: RoomRepository,
    initialCode: String? = null,
) : ViewModel() {
    private val state = MutableStateFlow(V4JoinByLinkUiState(code = initialCode?.let(V4InviteLinkCode::code)))
    val uiState: StateFlow<V4JoinByLinkUiState> = state.asStateFlow()
    private var generation = 0L

    /** 粘贴 / 输入链接：识别出邀请码才查询；识别不了标红。返回是否识别成功。 */
    fun submitInput(text: String): Boolean {
        val parsed = V4InviteLinkCode.code(text)
        if (parsed == null) {
            state.update { it.copy(inputInvalid = text.isNotBlank()) }
            return false
        }
        generation++
        state.update { V4JoinByLinkUiState(code = parsed) }
        load()
        return true
    }

    fun clearInvalid() {
        if (state.value.inputInvalid) state.update { it.copy(inputInvalid = false) }
    }

    fun load() {
        val code = state.value.code ?: return
        val current = ++generation
        state.update { it.copy(phase = V4JoinByLinkUiState.Phase.Loading, notice = null) }
        viewModelScope.launch {
            try {
                val preview = repository.preview(code)
                if (current != generation) return@launch
                var approved = false
                // 需审核且已有申请被通过：用现有加群状态接口确认，之后沿用 `/rooms/{id}/join` 入群。
                val roomId = preview.room?.id
                if (preview.requireReview && !preview.isMember && !preview.pendingReview &&
                    preview.status == GroupInviteLinkStatus.Active && roomId != null
                ) {
                    approved =
                        try {
                            roomRepository.fetchJoinStatus(roomId).request?.status == JoinRequestStatus.Approved
                        } catch (error: CancellationException) {
                            throw error
                        } catch (_: Exception) {
                            false
                        }
                }
                if (current != generation) return@launch
                val joinState = V4InviteJoinState.from(preview, approved)
                state.update {
                    it.copy(
                        phase = V4JoinByLinkUiState.Phase.Ready(preview, joinState),
                        joinedRoomId = if (joinState == V4InviteJoinState.Member) roomId else it.joinedRoomId,
                    )
                }
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                if (current != generation) return@launch
                val classified = V4InviteJoinError.classify(error)
                if (classified == V4InviteJoinError.Unsupported) V4InviteLinkSupport.markMissing()
                state.update { it.copy(phase = V4JoinByLinkUiState.Phase.Failed(classified)) }
            }
        }
    }

    /** 底部主按钮：加入 / 申请加入 / 审核通过后加入。打开群聊由页面处理。 */
    fun performPrimary() {
        val snapshot = state.value
        val ready = snapshot.phase as? V4JoinByLinkUiState.Phase.Ready ?: return
        val code = snapshot.code ?: return
        if (snapshot.isSubmitting) return
        val action = ready.state.action
        if (action == V4InviteJoinState.Action.OpenChat || action == V4InviteJoinState.Action.None) return
        val current = generation
        state.update { it.copy(isSubmitting = true, notice = null) }
        viewModelScope.launch {
            try {
                when (action) {
                    V4InviteJoinState.Action.Join, V4InviteJoinState.Action.Apply -> {
                        val result = repository.join(code)
                        if (current != generation) return@launch
                        when (result.result) {
                            GroupInviteJoinResultKind.Joined -> {
                                val joined = result.roomId ?: ready.preview.room?.id
                                state.update {
                                    it.copy(phase = ready.copy(state = V4InviteJoinState.Member), joinedRoomId = joined, isSubmitting = false, justJoined = true)
                                }
                            }
                            else -> state.update { it.copy(phase = ready.copy(state = V4InviteJoinState.PendingReview), isSubmitting = false) }
                        }
                    }
                    V4InviteJoinState.Action.JoinApproved -> {
                        val roomId = ready.preview.room?.id
                        if (roomId == null) {
                            state.update { it.copy(isSubmitting = false) }
                            return@launch
                        }
                        roomRepository.joinGroup(roomId)
                        if (current != generation) return@launch
                        state.update { it.copy(phase = ready.copy(state = V4InviteJoinState.Member), joinedRoomId = roomId, isSubmitting = false, justJoined = true) }
                    }
                    else -> state.update { it.copy(isSubmitting = false) }
                }
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                if (current != generation) return@launch
                val classified = V4InviteJoinError.classify(error)
                val next = classified.joinState
                state.update {
                    if (next != null) {
                        it.copy(
                            phase = ready.copy(state = next),
                            joinedRoomId = if (next == V4InviteJoinState.Member) ready.preview.room?.id else it.joinedRoomId,
                            isSubmitting = false,
                        )
                    } else {
                        it.copy(isSubmitting = false, notice = classified.message)
                    }
                }
            }
        }
    }

    fun consumeJustJoined() {
        state.update { it.copy(justJoined = false) }
    }
}

// endregion
