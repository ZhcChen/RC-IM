package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Job

data class MessageForwardUiState(
    val sourceRoomId: String = "",
    val messageId: String = "",
    val messagePreview: String = "",
    val chats: List<ChatSummary> = emptyList(),
    val query: String = "",
    val selectedRoomIds: Set<String> = emptySet(),
    val isSubmitting: Boolean = false,
    val isLoading: Boolean = true,
    val loadError: String? = null,
    val errorMessage: String? = null,
    val forwardedCount: Int = 0,
    /** v4 多条转发：按时间顺序的消息 id（单条时只有 [messageId]）。 */
    val messageIds: List<String> = listOfNotNull(messageId.takeIf { it.isNotBlank() }),
    /** 附言（仅明文模式提供，见 [MessageForwardViewModel.supportsNote]）。 */
    val note: String = "",
    /** 全部目标都成功后置为 true，界面据此关闭并提示。 */
    val completed: Boolean = false,
) {
    val filteredChats: List<ChatSummary>
        get() {
            val normalized = query.trim()
            return chats
                .filter { it.roomId != sourceRoomId }
                // 019 FR-015 / T045：对方已注销的私聊不能再发消息（服务端 40306），不作为转发目标。
                .filterNot { it.peerDeleted }
                .filter { normalized.isBlank() || it.title.contains(normalized, ignoreCase = true) }
        }
}

class MessageForwardViewModel(
    private val chatRepository: ChatRepository,
    sourceRoomId: String,
    messageIds: List<String>,
    messagePreview: String,
    /** 附言发送（明文模式才注入）；为 null 时界面不显示附言输入框。 */
    private val noteSender: (suspend (targetRoomId: String, text: String) -> Unit)? = null,
) : ViewModel() {
    constructor(
        chatRepository: ChatRepository,
        sourceRoomId: String,
        messageId: String,
        messagePreview: String,
    ) : this(chatRepository, sourceRoomId, listOf(messageId), messagePreview, null)

    val supportsNote: Boolean get() = noteSender != null

    private val _uiState =
        MutableStateFlow(
            MessageForwardUiState(
                sourceRoomId = sourceRoomId,
                messageId = messageIds.firstOrNull().orEmpty(),
                messagePreview = messagePreview,
                messageIds = messageIds,
            ),
        )
    val uiState: StateFlow<MessageForwardUiState> = _uiState.asStateFlow()
    private var loadJob: Job? = null

    init {
        loadTargets()
    }

    fun onQueryChange(value: String) {
        _uiState.update { it.copy(query = value, errorMessage = null) }
    }

    fun toggleTarget(roomId: String) {
        _uiState.update { state ->
            state.copy(
                selectedRoomIds =
                    if (roomId in state.selectedRoomIds) {
                        state.selectedRoomIds - roomId
                    } else {
                        state.selectedRoomIds + roomId
                    },
                errorMessage = null,
            )
        }
    }

    fun onNoteChange(value: String) {
        _uiState.update { it.copy(note = value) }
    }

    /**
     * 对每个目标会话：按时间顺序逐条转发，再（有附言且支持时）发附言；任一步失败即记为该目标失败、跳过它剩下的步骤。
     * 成功的目标从选择里移除，全部成功时 [MessageForwardUiState.completed] 为 true。
     */
    fun submit() {
        val state = _uiState.value
        if (state.isSubmitting || state.selectedRoomIds.isEmpty() || state.messageIds.isEmpty()) return
        val targets = state.chats.map { it.roomId }.filter { it in state.selectedRoomIds } + (state.selectedRoomIds - state.chats.map { it.roomId }.toSet())
        val plan = com.redcode.im.androidapp.feature.chat.v4.v4ForwardPlan(targets, state.messageIds, state.note.takeIf { noteSender != null })
        viewModelScope.launch {
            _uiState.update { it.copy(isSubmitting = true, errorMessage = null) }
            val failures = mutableListOf<String>()
            val succeeded = mutableSetOf<String>()
            plan.forEachIndexed { index, steps ->
                val target = targets[index]
                val result =
                    runCatchingCancellable {
                        steps.forEach { step ->
                            when (step) {
                                is com.redcode.im.androidapp.feature.chat.v4.V4ForwardStep.Forward ->
                                    chatRepository.forwardMessage(targetRoomId = step.targetRoomId, originalMessageId = step.messageId)
                                is com.redcode.im.androidapp.feature.chat.v4.V4ForwardStep.Note ->
                                    noteSender?.invoke(step.targetRoomId, step.text)
                            }
                        }
                    }
                result.onSuccess { succeeded += target }.onFailure { error ->
                    if (error is CancellationException) throw error
                    failures += (error as? com.redcode.im.androidapp.data.translation.TranslationFailure)?.let { AppText.string(translationFailureRes(it.kind)) }
                        ?: localizeServerError(error) ?: AppText.string(R.string.g1_forward_failed)
                }
            }
            _uiState.update {
                it.copy(
                    isSubmitting = false,
                    forwardedCount = succeeded.size,
                    errorMessage = failures.firstOrNull(),
                    selectedRoomIds = if (failures.isEmpty()) it.selectedRoomIds else it.selectedRoomIds - succeeded,
                    completed = failures.isEmpty() && succeeded.isNotEmpty(),
                )
            }
        }
    }

    fun resetAfterSuccess() {
        _uiState.update {
            it.copy(
                selectedRoomIds = emptySet(),
                forwardedCount = 0,
                completed = false,
                note = "",
                errorMessage = null,
                isSubmitting = false,
            )
        }
    }

    fun loadTargets() {
        if (loadJob?.isActive == true) return
        loadJob = viewModelScope.launch {
            _uiState.update { it.copy(isLoading = true, loadError = null) }
            runCatchingCancellable {
                chatRepository.refreshChats()
                chatRepository.chats.first()
            }.onSuccess { chats ->
                _uiState.update { it.copy(chats = chats, isLoading = false, loadError = null) }
            }.onFailure { error ->
                if (error is CancellationException) throw error
                _uiState.update { it.copy(isLoading = false, loadError = localizeServerError(error) ?: AppText.string(R.string.g1_forward_chats_load_failed)) }
            }
        }
    }
}
