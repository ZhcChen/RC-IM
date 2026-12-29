package com.redcode.im.androidapp.feature.contacts

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.FriendRequest
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.data.settings.SettingsRepository
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.Job
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.delay
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import com.redcode.im.androidapp.ui.i18n.serverMessageRes

const val FRIEND_REQUEST_MESSAGE_LIMIT = 80

/** 服务端在西语请求下返回的「当前不允许撤回好友申请」译文（非中文界面发 X-App-Lang: es；中文原文经 serverMessageRes 识别）。 */
private const val WITHDRAW_DISABLED_MESSAGE_ES = "Actualmente no se permite retirar solicitudes de amistad"

private fun isWithdrawDisabledError(message: String?): Boolean {
    val text = message?.trim() ?: return false
    return text == WITHDRAW_DISABLED_MESSAGE_ES ||
        serverMessageRes(text) == R.string.server_msg_friend_request_withdraw_disabled
}

enum class FriendRequestTab {
    Incoming,
    Outgoing,
}

data class FriendRequestsState(
    val tab: FriendRequestTab = FriendRequestTab.Incoming,
    val submittingIds: Set<String> = emptySet(),
    val isRefreshing: Boolean = false,
    val error: String? = null,
)

data class ContactsFormState(
    val searchError: String? = null,
    val query: String = "",
    val friendRequestMessage: String = "",
    val searchResults: List<Contact> = emptyList(),
    val isRefreshing: Boolean = false,
    val isSearching: Boolean = false,
    val isSubmitting: Boolean = false,
    val isUpdatingRemark: Boolean = false,
    val isDeletingFriend: Boolean = false,
    val errorMessage: String? = null,
)

data class ContactsUiState(
    val searchError: String? = null,
    val contacts: List<Contact> = emptyList(),
    val incomingRequests: List<FriendRequest> = emptyList(),
    val outgoingRequests: List<FriendRequest> = emptyList(),
    val query: String = "",
    val friendRequestMessage: String = "",
    val searchResults: List<Contact> = emptyList(),
    val isRefreshing: Boolean = false,
    val isSearching: Boolean = false,
    val isSubmitting: Boolean = false,
    val isUpdatingRemark: Boolean = false,
    val isDeletingFriend: Boolean = false,
    val errorMessage: String? = null,
    val requestTab: FriendRequestTab = FriendRequestTab.Incoming,
    val submittingRequestIds: Set<String> = emptySet(),
    val isRefreshingRequests: Boolean = false,
    val requestsError: String? = null,
    val groupDirectoryCount: Int? = null,
    /** 后台是否允许撤回已发出的好友申请；为 false 时不展示“撤回”入口。 */
    val canWithdrawRequests: Boolean = true,
)

class ContactsViewModel(
    private val contactsRepository: ContactsRepository,
    private val groupDirectoryCountProvider: (suspend () -> Int)? = null,
    /** 全局设置唯一缓存，提供后台“允许撤回好友申请”开关（/settings/general）；为 null 时保持允许。 */
    private val settingsRepository: SettingsRepository? = null,
) : ViewModel() {
    private val formState = MutableStateFlow(ContactsFormState())
    private var searchJob: Job? = null
    private var searchGeneration = 0L
    private data class RemarkMutation(val revision: Long, val remark: String?, val generation: Long = 0L)
    private val remarkMutations = mutableMapOf<String, RemarkMutation>()
    private val requestState =
        MutableStateFlow(
            FriendRequestsState(
                tab = FriendRequestTab.Incoming,
                submittingIds = emptySet(),
                isRefreshing = false,
                error = null,
            ),
        )
    private val groupDirectoryCountState = MutableStateFlow<Int?>(null)
    private val withdrawEnabledFlow =
        settingsRepository?.settings?.map { it.friendRequestWithdrawEnabled }?.distinctUntilChanged() ?: flowOf(true)

    private fun withdrawEnabledNow(): Boolean = settingsRepository?.settings?.value?.friendRequestWithdrawEnabled ?: true
    val uiState: StateFlow<ContactsUiState> =
        combine(
            combine(
                contactsRepository.contacts,
                contactsRepository.incomingRequests,
                contactsRepository.outgoingRequests,
            ) { contacts, incoming, outgoing ->
                Triple(contacts, incoming, outgoing)
            },
            formState,
            requestState,
            groupDirectoryCountState,
            withdrawEnabledFlow,
        ) { (contacts, incoming, outgoing), form, requests, groupCount, canWithdraw ->
            ContactsUiState(
                contacts = contacts,
                incomingRequests = incoming,
                outgoingRequests = outgoing,
                query = form.query,
                friendRequestMessage = form.friendRequestMessage,
                searchResults = form.searchResults,
                searchError = form.searchError,
                isRefreshing = form.isRefreshing,
                isSearching = form.isSearching,
                isSubmitting = form.isSubmitting,
                isUpdatingRemark = form.isUpdatingRemark,
                isDeletingFriend = form.isDeletingFriend,
                errorMessage = form.errorMessage,
                requestTab = requests.tab,
                submittingRequestIds = requests.submittingIds,
                isRefreshingRequests = requests.isRefreshing,
                requestsError = requests.error,
                groupDirectoryCount = groupCount,
                canWithdrawRequests = canWithdraw,
            )
        }.stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), ContactsUiState(canWithdrawRequests = withdrawEnabledNow()))

    init {
        refresh()
    }

    fun onQueryChange(value: String) {
        formState.update { it.copy(query = value, searchResults = emptyList(), errorMessage = null) }
        startSearch(debounce = true)
    }

    fun onFriendRequestMessageChange(value: String) {
        formState.update { it.copy(friendRequestMessage = value.take(FRIEND_REQUEST_MESSAGE_LIMIT)) }
    }

    fun search() {
        startSearch(debounce = false)
    }

    private fun startSearch(debounce: Boolean) {
        searchJob?.cancel()
        val generation = ++searchGeneration
        val query = formState.value.query.trim()
        formState.update { it.copy(isSearching = query.isNotEmpty(), searchResults = emptyList(), errorMessage = null, searchError = null) }
        if (query.isEmpty()) return
        searchJob = viewModelScope.launch {
            if (debounce) delay(300)
            try {
                val results = contactsRepository.search(query)
                if (generation == searchGeneration) formState.update { it.copy(searchResults = results) }
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                if (generation == searchGeneration) {
                    formState.update { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_search_users_failed), searchError = localizeServerError(error) ?: AppText.string(R.string.g2_search_users_failed)) }
                }
            } finally {
                if (generation == searchGeneration) formState.update { it.copy(isSearching = false) }
            }
        }
    }

    /** 发送好友申请；[onResult] 为 v4 页面提示用（成功 / 失败文案，失败同时写入 [ContactsUiState.errorMessage]）。 */
    fun addContact(contact: Contact, onResult: ((Boolean, String?) -> Unit)? = null) {
        viewModelScope.launch {
            formState.update { it.copy(isSubmitting = true, errorMessage = null) }
            runCatchingCancellable {
                formState.value.friendRequestMessage.trim().takeIf { it.isNotBlank() }.let { message ->
                    contactsRepository.sendFriendRequest(contact.userId, message)
                }
            }.onSuccess {
                formState.update { it.copy(friendRequestMessage = "") }
                onResult?.invoke(true, null)
            }.onFailure { error ->
                val message = localizeServerError(error) ?: AppText.string(R.string.g2_send_friend_request_failed)
                formState.update { it.copy(errorMessage = message) }
                onResult?.invoke(false, message)
            }
            formState.update { it.copy(isSubmitting = false) }
        }
    }

    fun clearError() {
        formState.update { it.copy(errorMessage = null) }
    }

    fun refresh() {
        viewModelScope.launch {
            formState.update { it.copy(isRefreshing = true, errorMessage = null) }
            runCatchingCancellable {
                contactsRepository.refreshContacts()
                contactsRepository.refreshFriendRequests()
            }.onFailure { error ->
                formState.update { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_contacts_load_failed)) }
            }
            refreshGroupDirectoryCount()
            refreshWithdrawEnabledIfStale()
            formState.update { it.copy(isRefreshing = false) }
        }
    }

    private fun refreshGroupDirectoryCount() {
        val provider = groupDirectoryCountProvider ?: return
        viewModelScope.launch {
            runCatchingCancellable { provider() }
                .onSuccess { count -> groupDirectoryCountState.value = count }
                .onFailure { groupDirectoryCountState.value = null }
        }
    }

    /** 进入“新的朋友”页：界面已直接展示缓存值，这里只在缓存过期时后台刷新。 */
    fun onRequestsPageShown() {
        refreshWithdrawEnabledIfStale()
    }

    private fun refreshWithdrawEnabledIfStale() {
        val repository = settingsRepository ?: return
        viewModelScope.launch { repository.refreshGeneralSettingsIfStale() }
    }

    /** 下拉刷新：强制刷新；失败时仓库保留上次已知值，避免把已确认关闭的开关因网络抖动误恢复为允许。 */
    private fun refreshWithdrawEnabledForced() {
        val repository = settingsRepository ?: return
        viewModelScope.launch {
            try {
                repository.refreshGeneralSettings()
            } catch (error: CancellationException) {
                throw error
            } catch (_: Exception) {
            }
        }
    }

    fun selectRequestTab(tab: FriendRequestTab) {
        requestState.update { it.copy(tab = tab) }
    }

    fun refreshRequests() {
        viewModelScope.launch {
            requestState.update { it.copy(isRefreshing = true, error = null) }
            refreshWithdrawEnabledForced()
            runCatchingCancellable {
                contactsRepository.refreshFriendRequests()
            }.onFailure { error ->
                requestState.update { it.copy(error = localizeServerError(error) ?: AppText.string(R.string.g2_friend_requests_load_failed)) }
            }
            requestState.update { it.copy(isRefreshing = false) }
        }
    }

    fun respondRequest(requestId: String, accept: Boolean, onResult: ((Boolean) -> Unit)? = null) {
        viewModelScope.launch {
            requestState.update { it.copy(submittingIds = it.submittingIds + requestId, error = null) }
            runCatchingCancellable {
                contactsRepository.respondFriendRequest(requestId, accept)
            }.onSuccess {
                onResult?.invoke(true)
            }.onFailure { error ->
                requestState.update { it.copy(error = localizeServerError(error) ?: AppText.string(R.string.g2_handle_friend_request_failed)) }
                onResult?.invoke(false)
            }
            requestState.update { it.copy(submittingIds = it.submittingIds - requestId) }
        }
    }

    fun withdrawRequest(requestId: String) {
        if (!withdrawEnabledNow()) return
        viewModelScope.launch {
            requestState.update { it.copy(submittingIds = it.submittingIds + requestId, error = null) }
            runCatchingCancellable {
                contactsRepository.withdrawFriendRequest(requestId)
            }.onFailure { error ->
                // 后台已关闭撤回（界面开关尚未刷新到）：同步隐藏撤回入口。
                if (isWithdrawDisabledError(error.message)) {
                    settingsRepository?.markFriendRequestWithdrawDisabled()
                }
                requestState.update { it.copy(error = localizeServerError(error) ?: AppText.string(R.string.g2_withdraw_friend_request_failed)) }
            }
            requestState.update { it.copy(submittingIds = it.submittingIds - requestId) }
        }
    }

    /**
     * 打开（必要时创建）与对方的私聊。onFailed 非空时失败信息交给调用方（群内资料卡在弹窗内展示），
     * 未拿到房间号也视为失败；为空时保持原行为（写入通讯录页错误）。
     */
    fun openPrivateChat(contact: Contact, onFailed: ((String) -> Unit)? = null, onOpened: (String) -> Unit) {
        viewModelScope.launch {
            formState.update { it.copy(isSubmitting = true, errorMessage = null) }
            runCatchingCancellable {
                contactsRepository.ensurePrivateChat(contact.userId)
            }.onSuccess { roomId ->
                if (!roomId.isNullOrBlank()) {
                    onOpened(roomId)
                } else {
                    onFailed?.invoke(AppText.string(R.string.g2_open_direct_chat_failed))
                }
            }.onFailure { error ->
                val message = localizeServerError(error) ?: AppText.string(R.string.g2_open_direct_chat_failed)
                if (onFailed != null) onFailed(message) else formState.update { it.copy(errorMessage = message) }
            }
            formState.update { it.copy(isSubmitting = false) }
        }
    }

    fun fetchUser(contact: Contact, onLoaded: (Contact) -> Unit) {
        val requestRevision = remarkMutations[contact.userId]?.revision ?: 0L
        val requestGeneration = remarkMutations[contact.userId]?.generation ?: 0L
        viewModelScope.launch {
            runCatchingCancellable {
                contactsRepository.fetchUser(contact.userId)
            }.onSuccess { fetched ->
                fetched?.let {
                    val mutation = remarkMutations[contact.userId]
                    if ((mutation?.generation ?: 0L) != requestGeneration) return@onSuccess
                    val remark = if (mutation != null && mutation.revision != requestRevision) {
                        // Only a mutation completed during this request supersedes its snapshot.
                        mutation.remark
                    } else {
                        contact.remark ?: it.remark
                    }
                    onLoaded(it.copy(remark = remark))
                }
            }.onFailure { error ->
                formState.update { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_contact_profile_load_failed)) }
            }
        }
    }

    fun updateRemark(contact: Contact, remark: String, onUpdated: (Contact) -> Unit) {
        val normalized = remark.trim().takeIf { it.isNotEmpty() }
        viewModelScope.launch {
            formState.update { it.copy(isUpdatingRemark = true, errorMessage = null) }
            runCatchingCancellable {
                contactsRepository.updateFriendRemark(contact.userId, normalized)
            }.onSuccess {
                remarkMutations[contact.userId] = RemarkMutation(
                    revision = (remarkMutations[contact.userId]?.revision ?: 0L) + 1L,
                    remark = normalized,
                    generation = remarkMutations[contact.userId]?.generation ?: 0L,
                )
                onUpdated(contact.copy(remark = normalized))
            }.onFailure { error ->
                formState.update { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_edit_remark_failed)) }
            }
            formState.update { it.copy(isUpdatingRemark = false) }
        }
    }

    fun deleteFriend(contact: Contact, onDeleted: () -> Unit) {
        viewModelScope.launch {
            formState.update { it.copy(isDeletingFriend = true, errorMessage = null) }
            runCatchingCancellable {
                contactsRepository.deleteFriend(contact.userId)
            }.onSuccess {
                val previous = remarkMutations[contact.userId]
                remarkMutations[contact.userId] = RemarkMutation(
                    revision = (previous?.revision ?: 0L) + 1L,
                    remark = null,
                    generation = (previous?.generation ?: 0L) + 1L,
                )
                onDeleted()
            }.onFailure { error ->
                formState.update { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_delete_friend_failed)) }
            }
            formState.update { it.copy(isDeletingFriend = false) }
        }
    }
}
