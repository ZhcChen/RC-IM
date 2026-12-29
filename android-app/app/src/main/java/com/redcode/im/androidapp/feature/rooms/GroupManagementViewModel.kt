package com.redcode.im.androidapp.feature.rooms

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.GroupAdmin
import com.redcode.im.androidapp.core.model.GroupAnnouncement
import com.redcode.im.androidapp.core.model.GroupInvitation
import com.redcode.im.androidapp.core.model.GroupInvitationStatus
import com.redcode.im.androidapp.core.model.GroupInvitationSubmitResult
import com.redcode.im.androidapp.core.model.GroupInviteApproval
import com.redcode.im.androidapp.core.model.GroupJoinRequest
import com.redcode.im.androidapp.core.model.InviteApprovalStatus
import com.redcode.im.androidapp.core.model.GroupMute
import com.redcode.im.androidapp.core.model.GroupOperationLog
import com.redcode.im.androidapp.core.model.GroupRule
import com.redcode.im.androidapp.core.model.GroupSettingsSnapshot
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.network.networkErrorPresentation
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.flatMapLatest
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.launch
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import com.redcode.im.androidapp.ui.i18n.serverMessageRes

data class GroupManagementFormState(
    val join: GroupJoinState = GroupJoinState(),
    val groupName: String = "",
    val groupDescription: String = "",
    val selectedMemberIds: Set<String> = emptySet(),
    val createMemberSearch: String = "",
    val selectedRoomId: String? = null,
    val editName: String = "",
    val editDescription: String = "",
    val ruleTitle: String = "",
    val ruleContent: String = "",
    val editingRuleId: String? = null,
    val membersLoadedRoomId: String? = null,
    val canLoadMoreLogs: Boolean = false,
    val isLogsLoading: Boolean = false,
    val logsError: String? = null,
    val logsNextCursor: String? = null,
    val logsRetryFirstPage: Boolean = false,
    val directoryEntries: List<RoomInfo> = emptyList(),
    val invitations: List<GroupInvitation> = emptyList(),
    val joinRequests: List<GroupJoinRequest> = emptyList(),
    val inviteApprovals: List<GroupInviteApproval> = emptyList(),
    val announcement: GroupAnnouncement? = null,
    val announcementDraft: String = "",
    val inviteSelection: Set<String> = emptySet(),
    val inviteMessage: String = "",
    val memberSearch: String = "",
    val selectedTransferUserId: String? = null,
    val admins: List<GroupAdmin> = emptyList(),
    val mutes: List<GroupMute> = emptyList(),
    val rules: List<GroupRule> = emptyList(),
    val logs: List<GroupOperationLog> = emptyList(),
    val isLoading: Boolean = false,
    val isSubmitting: Boolean = false,
    val isUploadingAvatar: Boolean = false,
    val isInvitationsLoading: Boolean = false,
    val errorMessage: String? = null,
    val invitationsError: String? = null,
    val infoMessage: String? = null,
    val sectionErrors: Map<String, String> = emptyMap(),
)

data class GroupManagementUiState(
    val join: GroupJoinState = GroupJoinState(),
    val rooms: List<RoomInfo> = emptyList(),
    val contacts: List<Contact> = emptyList(),
    val createMemberContacts: List<Contact> = emptyList(),
    val selectedRoom: RoomInfo? = null,
    val members: List<RoomMember> = emptyList(),
    val settings: GroupSettingsSnapshot? = null,
    val groupName: String = "",
    val groupDescription: String = "",
    val selectedMemberIds: Set<String> = emptySet(),
    val createMemberSearch: String = "",
    val editName: String = "",
    val editDescription: String = "",
    val ruleTitle: String = "",
    val ruleContent: String = "",
    val editingRuleId: String? = null,
    val canLoadMoreLogs: Boolean = false,
    val isLogsLoading: Boolean = false,
    val logsError: String? = null,
    val directoryEntries: List<RoomInfo> = emptyList(),
    val invitations: List<GroupInvitation> = emptyList(),
    val joinRequests: List<GroupJoinRequest> = emptyList(),
    val inviteApprovals: List<GroupInviteApproval> = emptyList(),
    val announcement: GroupAnnouncement? = null,
    val announcementDraft: String = "",
    val inviteSelection: Set<String> = emptySet(),
    val inviteMessage: String = "",
    val memberSearch: String = "",
    val selectedTransferUserId: String? = null,
    val admins: List<GroupAdmin> = emptyList(),
    val mutes: List<GroupMute> = emptyList(),
    val rules: List<GroupRule> = emptyList(),
    val logs: List<GroupOperationLog> = emptyList(),
    val isLoading: Boolean = false,
    val isSubmitting: Boolean = false,
    val isUploadingAvatar: Boolean = false,
    val isInvitationsLoading: Boolean = false,
    val errorMessage: String? = null,
    val invitationsError: String? = null,
    val infoMessage: String? = null,
    val sectionErrors: Map<String, String> = emptyMap(),
) {
    /** 当前用户给群成员的好友备注（userId -> 备注），供群成员显示名与搜索使用。 */
    val memberRemarks: Map<String, String> by lazy { mergeMemberRemarks(contacts, members) }
}

@OptIn(ExperimentalCoroutinesApi::class)
class GroupManagementViewModel(
    private val roomRepository: RoomRepository,
    private val contactsRepository: ContactsRepository,
    /** 011 T045：群实时事件；成员 / 群主 / 设置已写入房间仓储，这里只重读仓储外的公告、管理员与禁言列表。 */
    private val groupSignals: kotlinx.coroutines.flow.Flow<com.redcode.im.androidapp.realtime.GroupRealtimeSignal> =
        com.redcode.im.androidapp.realtime.GroupRealtimeSignals.events,
) : ViewModel() {
    private var joinGeneration = 0L
    private var selectionGeneration = 0L
    private var logsGeneration = 0L
    private var invitationResponseGeneration = 0L
    private val pendingInvitationResponses = mutableSetOf<String>()
    private var suppressPendingFeedback = false
    private val formState = MutableStateFlow(GroupManagementFormState())
    private val selectedRoomMembers =
        formState
            .flatMapLatest { form ->
                form.selectedRoomId?.let(roomRepository::members) ?: flowOf(emptyList())
            }
    private val selectedRoomSettings =
        formState
            .flatMapLatest { form ->
                form.selectedRoomId?.let(roomRepository::settings) ?: flowOf(null)
            }

    /** 待处理的收到的群邀请数量，用于联系人入口与 Tab 角标。 */
    val pendingInvitationCount: StateFlow<Int> =
        formState
            .map { countPendingInvitations(it.invitations) }
            .distinctUntilChanged()
            .stateIn(viewModelScope, SharingStarted.Eagerly, 0)

    val uiState: StateFlow<GroupManagementUiState> =
        combine(
            roomRepository.rooms,
            contactsRepository.contacts,
            selectedRoomMembers,
            selectedRoomSettings,
            formState,
        ) { rooms, contacts, members, settings, form ->
            GroupManagementUiState(
                join = form.join,
                rooms = rooms.filter { it.roomType.lowercase() == "group" },
                contacts = contacts,
                createMemberContacts = contacts.filterCreateMemberMatches(form.createMemberSearch),
                selectedRoom = rooms.firstOrNull { it.id == form.selectedRoomId }?.let { room ->
                    room.copy(memberCount = if (form.membersLoadedRoomId == room.id) members.size else null)
                },
                members = members,
                settings = settings,
                groupName = form.groupName,
                groupDescription = form.groupDescription,
                selectedMemberIds = form.selectedMemberIds,
                createMemberSearch = form.createMemberSearch,
                editName = form.editName,
                editDescription = form.editDescription,
                ruleTitle = form.ruleTitle,
                ruleContent = form.ruleContent,
                editingRuleId = form.editingRuleId,
                canLoadMoreLogs = form.canLoadMoreLogs,
                isLogsLoading = form.isLogsLoading,
                logsError = form.logsError,
                directoryEntries = form.directoryEntries,
                invitations = form.invitations,
                joinRequests = form.joinRequests,
                inviteApprovals = form.inviteApprovals,
                announcement = form.announcement,
                announcementDraft = form.announcementDraft,
                inviteSelection = form.inviteSelection,
                inviteMessage = form.inviteMessage,
                memberSearch = form.memberSearch,
                selectedTransferUserId = form.selectedTransferUserId,
                admins = form.admins,
                mutes = form.mutes,
                rules = form.rules,
                logs = form.logs,
                isLoading = form.isLoading,
                isSubmitting = form.isSubmitting,
                isUploadingAvatar = form.isUploadingAvatar,
                isInvitationsLoading = form.isInvitationsLoading,
                errorMessage = form.errorMessage,
                invitationsError = form.invitationsError,
                infoMessage = form.infoMessage,
                sectionErrors = form.sectionErrors,
            )
        }.stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), GroupManagementUiState())

    init {
        refreshAll()
        viewModelScope.launch { groupSignals.collect(::onGroupSignal) }
    }

    /** 打开中的群资料 / 管理页随 WS 群事件刷新（011 T045）。 */
    private suspend fun onGroupSignal(signal: com.redcode.im.androidapp.realtime.GroupRealtimeSignal) {
        val roomId = formState.value.selectedRoomId ?: return
        if (signal.roomId != roomId) return
        val generation = selectionGeneration
        when (signal.kind) {
            com.redcode.im.androidapp.realtime.GroupRealtimeSignal.Kind.Announcement -> loadAnnouncement(roomId, generation)
            com.redcode.im.androidapp.realtime.GroupRealtimeSignal.Kind.Members -> {
                runCatchingCancellable { roomRepository.listAdmins(roomId) }.onSuccess { admins -> updateRoomForm(roomId, generation) { it.copy(admins = admins) } }
                runCatchingCancellable { roomRepository.listMutes(roomId) }.onSuccess { mutes -> updateRoomForm(roomId, generation) { it.copy(mutes = mutes) } }
            }
            // 群主转让后本人角色可能变化：管理列表的可见范围随之变化，整体重读。
            com.redcode.im.androidapp.realtime.GroupRealtimeSignal.Kind.OwnerTransferred -> reloadManagementLists(roomId, generation)
            // 群设置写入仓储后经 Flow 更新；本人已被移出时群资料随房间列表重读消失（AppContainer）。
            com.redcode.im.androidapp.realtime.GroupRealtimeSignal.Kind.Settings,
            com.redcode.im.androidapp.realtime.GroupRealtimeSignal.Kind.RemovedSelf,
            -> Unit
        }
    }

    fun onGroupNameChange(value: String) {
        formState.update { it.copy(groupName = value, errorMessage = null, infoMessage = null) }
    }

    fun onJoinGroupIdChange(value: String) {
        joinGeneration++
        formState.update { it.copy(join = GroupJoinState(groupId = value.trim())) }
    }

    fun onJoinMessageChange(value: String) {
        if (formState.value.join.busy) return
        formState.update { it.copy(join = it.join.copy(message = value.take(200), error = null)) }
    }

    fun refreshJoinStatus() {
        val state = formState.value.join
        if (state.busy) return
        val roomId = state.groupId
        val valid = runCatching { java.util.UUID.fromString(roomId).toString().equals(roomId, ignoreCase = true) }.getOrDefault(false)
        if (!valid) {
            formState.update { it.copy(join = it.join.copy(status = null, error = GroupJoinError.InvalidId)) }
            return
        }
        val generation = ++joinGeneration
        formState.update { it.copy(join = it.join.copy(isLoading = true, error = null)) }
        viewModelScope.launch {
            try {
                val status = roomRepository.fetchJoinStatus(roomId)
                require(status.room.id.equals(roomId, ignoreCase = true) && status.room.roomType == "group")
                updateJoin(generation) { it.copy(status = status, isLoading = false) }
            } catch (error: kotlinx.coroutines.CancellationException) {
                throw error
            } catch (error: Exception) {
                updateJoin(generation) { it.copy(status = null, isLoading = false, error = error.toJoinError()) }
            } finally {
                updateJoin(generation) { it.copy(isLoading = false) }
            }
        }
    }

    fun submitJoinRequest() {
        val state = formState.value.join
        val status = state.status ?: return
        if (state.busy || status.isMember || !status.joinApprovalRequired ||
            status.request?.status in setOf(com.redcode.im.androidapp.core.model.JoinRequestStatus.Pending, com.redcode.im.androidapp.core.model.JoinRequestStatus.Approved)) return
        val generation = joinGeneration
        formState.update { it.copy(join = it.join.copy(isSubmitting = true, error = null)) }
        viewModelScope.launch {
            try {
                val request = requireNotNull(roomRepository.createJoinRequest(status.room.id, state.message.trim().takeIf { it.isNotEmpty() }))
                require(request.roomId == status.room.id)
                updateJoin(generation) { it.copy(status = status.copy(request = request), isSubmitting = false) }
            } catch (error: kotlinx.coroutines.CancellationException) {
                throw error
            } catch (error: Exception) {
                updateJoin(generation) { it.copy(isSubmitting = false, error = error.toJoinError()) }
            } finally {
                updateJoin(generation) { it.copy(isSubmitting = false) }
            }
        }
    }

    fun joinApprovedGroup() {
        val state = formState.value.join
        val status = state.status ?: return
        if (state.busy || status.isMember || (status.joinApprovalRequired && status.request?.status != com.redcode.im.androidapp.core.model.JoinRequestStatus.Approved)) return
        val generation = joinGeneration
        formState.update { it.copy(join = it.join.copy(isSubmitting = true, error = null)) }
        viewModelScope.launch {
            try {
                roomRepository.joinGroup(status.room.id)
                updateJoin(generation) { it.copy(status = status.copy(isMember = true), isSubmitting = false) }
                // Joining succeeded independently of the optional directory refresh.
                try { roomRepository.refreshRooms() } catch (error: kotlinx.coroutines.CancellationException) { throw error } catch (_: Exception) { }
                try {
                    val entries = roomRepository.refreshGroupDirectory()
                    formState.update { it.copy(directoryEntries = entries) }
                } catch (error: kotlinx.coroutines.CancellationException) { throw error } catch (_: Exception) { }
            } catch (error: kotlinx.coroutines.CancellationException) {
                throw error
            } catch (error: Exception) {
                updateJoin(generation) { it.copy(isSubmitting = false, error = error.toJoinError()) }
            } finally {
                updateJoin(generation) { it.copy(isSubmitting = false) }
            }
        }
    }

    private fun updateJoin(generation: Long, transform: (GroupJoinState) -> GroupJoinState) {
        if (generation == joinGeneration) formState.update { it.copy(join = transform(it.join)) }
    }

    private fun Throwable.toJoinError(): GroupJoinError = when (networkErrorPresentation()?.kind) {
        com.redcode.im.androidapp.network.NetworkErrorKind.Connection -> GroupJoinError.Connection
        com.redcode.im.androidapp.network.NetworkErrorKind.Timeout -> GroupJoinError.Timeout
        com.redcode.im.androidapp.network.NetworkErrorKind.ServiceUnavailable -> GroupJoinError.Unavailable
        null -> GroupJoinError.Failed
    }

    fun onGroupDescriptionChange(value: String) {
        formState.update { it.copy(groupDescription = value, errorMessage = null, infoMessage = null) }
    }

    fun toggleCreateMember(userId: String) {
        formState.update { form ->
            val next =
                if (userId in form.selectedMemberIds) {
                    form.selectedMemberIds - userId
                } else {
                    form.selectedMemberIds + userId
                }
            form.copy(selectedMemberIds = next, errorMessage = null, infoMessage = null)
        }
    }

    fun onCreateMemberSearchChange(value: String) {
        formState.update { it.copy(createMemberSearch = value, errorMessage = null, infoMessage = null) }
    }

    fun onEditNameChange(value: String) {
        formState.update { it.copy(editName = value, errorMessage = null, infoMessage = null) }
    }

    fun onEditDescriptionChange(value: String) {
        formState.update { it.copy(editDescription = value, errorMessage = null, infoMessage = null) }
    }

    fun onRuleTitleChange(value: String) {
        formState.update { it.copy(ruleTitle = value, errorMessage = null, infoMessage = null) }
    }

    fun onRuleContentChange(value: String) {
        formState.update { it.copy(ruleContent = value, errorMessage = null, infoMessage = null) }
    }

    fun onMemberSearchChange(value: String) {
        formState.update { it.copy(memberSearch = value, errorMessage = null, infoMessage = null) }
    }

    fun onAnnouncementDraftChange(value: String) {
        formState.update { it.copy(announcementDraft = value.take(500), errorMessage = null, infoMessage = null) }
    }

    fun onInviteMessageChange(value: String) {
        formState.update { it.copy(inviteMessage = value.take(200), errorMessage = null, infoMessage = null) }
    }

    fun toggleInviteMember(userId: String) {
        formState.update { form ->
            val next =
                if (userId in form.inviteSelection) {
                    form.inviteSelection - userId
                } else {
                    form.inviteSelection + userId
                }
            form.copy(inviteSelection = next, errorMessage = null, infoMessage = null)
        }
    }

    fun onTransferTargetChange(userId: String) {
        formState.update { it.copy(selectedTransferUserId = userId, errorMessage = null, infoMessage = null) }
    }

    fun refreshAll() {
        viewModelScope.launch {
            formState.update { it.copy(isLoading = true, errorMessage = null) }
            runCatchingCancellable {
                coroutineScope {
                    launch { contactsRepository.refreshContacts() }
                    launch { roomRepository.refreshRooms() }
                }
            }.onFailure { error ->
                formState.update { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.group_chats_load_failed)) }
            }
            formState.update { it.copy(isLoading = false) }
        }
        refreshGroupDirectory()
        refreshInvitations()
    }

    fun refreshGroupDirectory() {
        viewModelScope.launch {
            runCatchingCancellable {
                roomRepository.refreshGroupDirectory()
            }.onSuccess { entries ->
                formState.update { it.copy(directoryEntries = entries, errorMessage = null) }
            }.onFailure { error ->
                formState.update { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_group_directory_load_failed)) }
            }
        }
    }

    fun refreshInvitations() {
        viewModelScope.launch {
            formState.update { it.copy(isInvitationsLoading = true, invitationsError = null) }
            runCatchingCancellable {
                roomRepository.listReceivedInvitations()
            }
                .onSuccess { invitations ->
                    formState.update {
                        it.copy(invitations = invitations, isInvitationsLoading = false, invitationsError = null)
                    }
                }
                .onFailure { error ->
                    formState.update {
                        it.copy(
                            invitationsError = localizeServerError(error) ?: AppText.string(R.string.g2_group_invitations_load_failed),
                            isInvitationsLoading = false,
                        )
                    }
                }
        }
    }

    fun respondInvitation(invitation: GroupInvitation, accepted: Boolean) {
        if (formState.value.isSubmitting) return
        if ((formState.value.invitations.firstOrNull { it.id == invitation.id } ?: invitation).status != GroupInvitationStatus.Pending) return
        if (!pendingInvitationResponses.add(invitation.id)) return
        val generation = selectionGeneration
        val responseGeneration = ++invitationResponseGeneration
        formState.update { it.copy(isSubmitting = true, errorMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable {
                roomRepository.respondToInvitation(invitation.roomId, invitation.id, accepted)
                val updated = invitation.copy(status = if (accepted) GroupInvitationStatus.Accepted else GroupInvitationStatus.Declined)
                formState.update { form ->
                    form.copy(invitations = form.invitations.filterNot { it.id == invitation.id } + updated)
                }
                refreshInvitations()
            }.onFailure { error ->
                if (generation == selectionGeneration && responseGeneration == invitationResponseGeneration && !suppressPendingFeedback) {
                    formState.update { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_handle_group_invitation_failed)) }
                }
            }
            pendingInvitationResponses.remove(invitation.id)
            if (generation == selectionGeneration && responseGeneration == invitationResponseGeneration) {
                formState.update { it.copy(isSubmitting = false) }
                suppressPendingFeedback = false
            }
        }
    }

    fun createInvitations() {
        if (formState.value.isSubmitting) return
        val roomId = formState.value.selectedRoomId ?: return
        val generation = selectionGeneration
        val userIds = formState.value.inviteSelection.toList()
        if (userIds.isEmpty()) {
            formState.update { it.copy(errorMessage = AppText.string(R.string.g2_pick_invitee)) }
            return
        }
        formState.update { it.copy(isSubmitting = true, errorMessage = null, infoMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable {
                roomRepository.submitInvitations(roomId, userIds, formState.value.inviteMessage)
            }.onSuccess { result ->
                updateRoomForm(roomId, generation) {
                    it.copy(
                        inviteSelection = emptySet(),
                        inviteMessage = "",
                        infoMessage = inviteSubmitFeedback(result),
                    )
                }
                refreshInvitations()
                loadInviteApprovals(roomId, generation)
            }.onFailure { error ->
                updateRoomForm(roomId, generation) { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_create_invitation_failed)) }
            }
            updateRoomForm(roomId, generation) { it.copy(isSubmitting = false) }
        }
    }

    fun saveAnnouncement() {
        if (formState.value.isSubmitting) return
        val roomId = formState.value.selectedRoomId ?: return
        val generation = selectionGeneration
        val content = formState.value.announcementDraft
        if (content.isBlank()) {
            formState.update { it.copy(errorMessage = AppText.string(R.string.g2_announcement_empty)) }
            return
        }
        formState.update { it.copy(isSubmitting = true, errorMessage = null, infoMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable {
                roomRepository.updateAnnouncement(roomId, content)
            }.onSuccess { announcement ->
                updateRoomForm(roomId, generation) {
                    it.copy(
                        announcement = announcement,
                        announcementDraft = announcement.content,
                        infoMessage = AppText.string(R.string.g2_announcement_published),
                    )
                }
            }.onFailure { error ->
                updateRoomForm(roomId, generation) { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_announcement_publish_failed)) }
            }
            updateRoomForm(roomId, generation) { it.copy(isSubmitting = false) }
        }
    }

    fun deleteAnnouncement() {
        val generation = selectionGeneration
        settingsMutation { roomId ->
            roomRepository.deleteAnnouncement(roomId)
            updateRoomForm(roomId, generation) {
                it.copy(announcement = null, announcementDraft = "", infoMessage = AppText.string(R.string.g2_announcement_deleted))
            }
        }
    }

    fun toggleDirectoryFavorite(roomId: String) {
        val current = formState.value.directoryEntries.firstOrNull { it.id == roomId }?.isFavorited ?: false
        viewModelScope.launch {
            runCatchingCancellable {
                roomRepository.setDirectoryFavorite(roomId, !current)
                refreshGroupDirectory()
            }.onFailure { error ->
                formState.update { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_group_favorite_failed)) }
            }
        }
    }

    fun reportAvatarReadFailure(roomId: String, message: String) {
        updateRoomForm(roomId) { it.copy(errorMessage = message, infoMessage = null) }
    }

    fun uploadRoomAvatar(roomId: String, file: AttachmentUploadPayload, onUpdated: (RoomInfo) -> Unit) {
        if (formState.value.isUploadingAvatar) return
        val generation = selectionGeneration
        updateRoomForm(roomId, generation) { it.copy(isUploadingAvatar = true, errorMessage = null, infoMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable {
                roomRepository.uploadRoomAvatar(roomId, file)
            }.onSuccess { room ->
                if (generation == selectionGeneration) onUpdated(room)
                updateRoomForm(roomId, generation) { it.copy(infoMessage = AppText.string(R.string.g2_group_avatar_updated)) }
            }.onFailure { error ->
                updateRoomForm(roomId, generation) { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_group_avatar_upload_failed)) }
            }
            updateRoomForm(roomId, generation) { it.copy(isUploadingAvatar = false) }
        }
    }

    fun transferOwner() {
        val generation = selectionGeneration
        val roomId = formState.value.selectedRoomId ?: return
        val newOwnerId = formState.value.selectedTransferUserId ?: return
        if (formState.value.isSubmitting) return
        formState.update { it.copy(isSubmitting = true, errorMessage = null, infoMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable {
                roomRepository.transferOwner(roomId, newOwnerId)
            }.onSuccess {
                updateRoomForm(roomId, generation) { it.copy(selectedTransferUserId = null, infoMessage = AppText.string(R.string.g2_owner_transferred)) }
                if (generation == selectionGeneration) loadSelectedRoomDetails(roomId)
            }.onFailure { error ->
                updateRoomForm(roomId, generation) { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_transfer_owner_failed)) }
            }
            updateRoomForm(roomId, generation) { it.copy(isSubmitting = false) }
        }
    }

    fun reviewJoinRequest(request: GroupJoinRequest, accepted: Boolean) {
        val roomId = formState.value.selectedRoomId ?: return
        val generation = selectionGeneration
        if (formState.value.isSubmitting) return
        formState.update { it.copy(isSubmitting = true, errorMessage = null, infoMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable {
                roomRepository.reviewJoinRequest(
                    roomId = roomId,
                    requestId = request.id,
                    status = if (accepted) "approved" else "rejected",
                )
                updateRoomForm(roomId, generation) { it.copy(infoMessage = AppText.string(R.string.g2_join_request_handled)) }
                loadJoinRequests(roomId, generation)
                runCatchingCancellable { roomRepository.refreshMembers(roomId) }.onSuccess {
                    updateRoomForm(roomId, generation) { it.copy(membersLoadedRoomId = roomId) }
                }
            }.onFailure { error ->
                updateRoomForm(roomId, generation) { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_join_request_review_failed)) }
            }
            updateRoomForm(roomId, generation) { it.copy(isSubmitting = false) }
        }
    }

    /** 审核入群邀请：批准或拒绝（拒绝可带 ≤200 字原因）；成功后刷新，403/404 给本地化提示并刷新。 */
    fun reviewInviteApproval(approval: GroupInviteApproval, approve: Boolean, reason: String? = null) {
        val roomId = formState.value.selectedRoomId ?: return
        val generation = selectionGeneration
        if (formState.value.isSubmitting) return
        formState.update { it.copy(isSubmitting = true, errorMessage = null, infoMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable {
                if (approve) {
                    roomRepository.approveInviteApproval(roomId, approval.id)
                } else {
                    roomRepository.rejectInviteApproval(roomId, approval.id, reason?.trim()?.takeIf { it.isNotEmpty() }?.take(200))
                }
            }.onSuccess {
                updateRoomForm(roomId, generation) {
                    it.copy(infoMessage = AppText.string(if (approve) R.string.invite_approval_approved else R.string.invite_approval_rejected))
                }
                loadInviteApprovals(roomId, generation)
            }.onFailure { error ->
                if (error is kotlinx.coroutines.CancellationException) throw error
                updateRoomForm(roomId, generation) { it.copy(errorMessage = inviteApprovalErrorMessage(error)) }
                // 记录可能已被处理或权限变化：刷新列表与群设置。
                loadInviteApprovals(roomId, generation)
            }
            updateRoomForm(roomId, generation) { it.copy(isSubmitting = false) }
        }
    }

    fun refreshInviteApprovals() {
        val roomId = formState.value.selectedRoomId ?: return
        val generation = selectionGeneration
        viewModelScope.launch { loadInviteApprovals(roomId, generation) }
    }

    fun createGroup(onCreated: (RoomInfo) -> Unit = {}) {
        val form = formState.value
        if (form.groupName.isBlank()) {
            formState.update { it.copy(errorMessage = AppText.string(R.string.g2_enter_group_name_first)) }
            return
        }
        if (form.selectedMemberIds.isEmpty()) {
            formState.update { it.copy(errorMessage = AppText.string(R.string.g2_pick_friend)) }
            return
        }
        viewModelScope.launch {
            formState.update { it.copy(isSubmitting = true, errorMessage = null, infoMessage = null) }
            runCatchingCancellable {
                roomRepository.createGroup(
                    name = form.groupName,
                    description = form.groupDescription,
                    memberIds = form.selectedMemberIds.toList(),
                )
            }.onSuccess { room ->
                formState.update {
                    it.copy(
                        groupName = "",
                        groupDescription = "",
                        selectedMemberIds = emptySet(),
                        createMemberSearch = "",
                        selectedRoomId = room.id,
                        editName = room.name,
                        editDescription = room.description.orEmpty(),
                        infoMessage = AppText.string(R.string.g2_group_created),
                    )
                }
                loadSelectedRoomDetails(room.id)
                onCreated(room)
            }.onFailure { error ->
                formState.update { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_create_group_failed)) }
            }
            formState.update { it.copy(isSubmitting = false) }
        }
    }

    private fun List<Contact>.filterCreateMemberMatches(keyword: String): List<Contact> {
        val normalized = keyword.trim()
        if (normalized.isEmpty()) return this
        return filter { contact ->
            listOf(contact.displayName, contact.accountName, contact.remark, contact.signature)
                .filterNotNull()
                .any { it.contains(normalized, ignoreCase = true) }
        }
    }

    fun selectRoom(room: RoomInfo) {
        clearSelection()
        formState.update {
            it.copy(
                selectedRoomId = room.id,
                editName = room.name,
                editDescription = room.description.orEmpty(),
                errorMessage = null,
                infoMessage = null,
            )
        }
        loadSelectedRoomDetails(room.id)
    }

    fun openRoomSettings(roomId: String) {
        val generation = ++selectionGeneration
        viewModelScope.launch {
            runCatchingCancellable { roomRepository.getRoom(roomId) }
                .onSuccess { room ->
                    if (room != null && generation == selectionGeneration) {
                        selectRoom(room)
                    }
                }
        }
    }

    fun clearSelection() {
        suppressPendingFeedback = false
        selectionGeneration++
        logsGeneration++
        formState.update {
            it.copy(
                selectedRoomId = null,
                admins = emptyList(),
                mutes = emptyList(),
                rules = emptyList(),
                logs = emptyList(),
                joinRequests = emptyList(),
                inviteApprovals = emptyList(),
                announcement = null,
                announcementDraft = "",
                inviteSelection = emptySet(),
                inviteMessage = "",
                selectedTransferUserId = null,
                ruleTitle = "",
                ruleContent = "",
                editingRuleId = null,
                membersLoadedRoomId = null,
                canLoadMoreLogs = false,
                isLogsLoading = false,
                logsError = null,
                logsNextCursor = null,
                logsRetryFirstPage = false,
                isSubmitting = false,
                isLoading = false,
                isUploadingAvatar = false,
                errorMessage = null,
                infoMessage = null,
                sectionErrors = emptyMap(),
            )
        }
    }

    fun updateSelectedRoom() {
        val form = formState.value
        val generation = selectionGeneration
        settingsMutation { roomId ->
            roomRepository.updateRoom(roomId, name = form.editName, description = form.editDescription)
            updateRoomForm(roomId, generation) { it.copy(infoMessage = AppText.string(R.string.g2_group_info_updated)) }
        }
    }

    fun addSelectedContactsToRoom() {
        val form = formState.value
        val roomId = form.selectedRoomId ?: return
        viewModelScope.launch {
            formState.update { it.copy(isSubmitting = true, errorMessage = null, infoMessage = null) }
            runCatchingCancellable {
                roomRepository.addMembers(roomId, form.selectedMemberIds.toList())
            }.onSuccess { result ->
                formState.update {
                    it.copy(
                        selectedMemberIds = emptySet(),
                        infoMessage = addMembersNotice(result),
                    )
                }
            }.onFailure { error ->
                formState.update { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_add_members_failed)) }
            }
            formState.update { it.copy(isSubmitting = false) }
        }
    }

    /**
     * 加成员结果提示：原“已添加 / 已跳过”，019 FR-034 起再追加“已向 N 人发送邀请”“N 人无法添加”；
     * 没有人直接加入但有邀请 / 被拒时只显示后两句。
     */
    private fun addMembersNotice(result: com.redcode.im.androidapp.core.model.AddMembersResult): String {
        val outcome = com.redcode.im.androidapp.data.rooms.GroupAddOutcome.from(result)
        val base = AppText.string(R.string.g2_members_added_skipped, result.addedUserIds.size, result.skippedUserIds.size)
        if (!outcome.needsNotice) return base
        val lines = outcome.noticeLines()
        return if (result.addedUserIds.isEmpty() && result.skippedUserIds.isEmpty()) lines.joinToString("\n") else (listOf(base) + lines).joinToString("\n")
    }

    fun removeMember(member: RoomMember) {
        settingsMutation { roomId -> roomRepository.removeMember(roomId, member.userId) }
    }

    /**
     * 批量移除成员（对齐 ui-v3 24-3830「移除（n）」）：按选择顺序逐个请求，沿用单个移除的提交锁与错误通道；
     * `ban = true` 时对普通成员调用封禁并移出（管理员仍仅移出，避免触发服务端“不能封禁群主或管理员”）；
     * 任何一个失败即停止后续请求并展示该错误（已处理的保持已处理）。空列表不发请求。
     */
    fun removeMembers(members: List<RoomMember>, ban: Boolean = false) {
        val targets = members.distinctBy { it.userId }
        if (targets.isEmpty()) return
        settingsMutation { roomId ->
            targets.forEach { target ->
                if (ban && target.role.equals("member", ignoreCase = true)) {
                    roomRepository.banMember(roomId, target.userId)
                } else {
                    roomRepository.removeMember(roomId, target.userId)
                }
            }
        }
    }

    fun toggleJoinApproval() {
        val current = uiState.value.settings?.settings ?: return
        settingsMutation { roomId -> roomRepository.updateGroupSettings(roomId, joinApprovalRequired = !current.joinApprovalRequired) }
    }

    fun updatePermissions(currentUserId: String, joinApproval: Boolean? = null, canInvite: Boolean? = null, canAddFriends: Boolean? = null, maxMembers: Int? = null, canPinMessages: Boolean? = null, inviteRequiresApproval: Boolean? = null, memberCanCreatePolls: Boolean? = null, memberCanContactAdmins: Boolean? = null) {
        val room = uiState.value.selectedRoom ?: return
        if (currentUserId != room.ownerId && uiState.value.admins.none { it.adminId == currentUserId }) return
        if (maxMembers != null && (maxMembers <= 0 || maxMembers < uiState.value.members.size)) return
        settingsMutation { roomId ->
            roomRepository.updateGroupSettings(roomId, joinApprovalRequired = joinApproval, memberCanInvite = canInvite, memberCanAddFriends = canAddFriends, memberCanPinMessages = canPinMessages, inviteRequiresApproval = inviteRequiresApproval, memberCanCreatePolls = memberCanCreatePolls, maxMembers = maxMembers, memberCanContactAdmins = memberCanContactAdmins)
        }
    }

    private fun settingsMutation(write: suspend (String) -> Unit) {
        val roomId = formState.value.selectedRoomId ?: return
        val generation = selectionGeneration
        if (formState.value.isSubmitting) return
        formState.update { it.copy(isSubmitting = true, errorMessage = null, infoMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable { write(roomId) }.onFailure { error ->
                updateRoomForm(roomId, generation) { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_update_group_settings_failed)) }
            }
            updateRoomForm(roomId, generation) { it.copy(isSubmitting = false) }
        }
    }

    fun clearFeedback() {
        // A completed request may update data after navigation, but its message belongs to the old page.
        suppressPendingFeedback = formState.value.isSubmitting || formState.value.isUploadingAvatar
        formState.update { it.copy(errorMessage = null, infoMessage = null) }
    }

    fun retrySelectedRoom() {
        val roomId = formState.value.selectedRoomId ?: return
        if (!formState.value.isLoading && !formState.value.isSubmitting) loadSelectedRoomDetails(roomId)
    }

    fun toggleGlobalMute() {
        val current = uiState.value.settings?.settings ?: return
        settingsMutation { roomId ->
                // 011 T044：与 iOS / 服务端语义一致——不带原因、不带时长（永久，直到手动关闭）；
                // 原来写死中文原因并固定 60 分钟后自动解除。
                roomRepository.updateGlobalMute(
                    roomId = roomId,
                    enabled = !current.globalMuteEnabled,
                    reason = null,
                    durationMinutes = null,
                )
        }
    }

    fun setRoomPinned(pinned: Boolean) {
        val roomId = formState.value.selectedRoomId ?: return
        viewModelScope.launch {
            runCatchingCancellable {
                roomRepository.setRoomPinned(roomId, pinned)
            }.onSuccess {
                formState.update { it.copy(infoMessage = if (pinned) AppText.string(R.string.g2_group_pinned) else AppText.string(R.string.g2_unpinned)) }
            }.onFailure { error ->
                formState.update { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_update_pin_failed)) }
            }
        }
    }

    fun setRoomMuted(muted: Boolean) {
        val roomId = formState.value.selectedRoomId ?: return
        viewModelScope.launch {
            runCatchingCancellable {
                roomRepository.updateNotificationSettings(roomId, if (muted) 2 else 0)
            }.onSuccess {
                formState.update { it.copy(infoMessage = if (muted) AppText.string(R.string.g2_muted_notifications_on) else AppText.string(R.string.g2_muted_notifications_off)) }
            }.onFailure { error ->
                formState.update { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_update_dnd_failed)) }
            }
        }
    }

    fun appointAdmin(member: RoomMember) {
        managementMutation { roomId -> roomRepository.appointAdmin(roomId, member.userId) }
    }

    fun removeAdmin(admin: GroupAdmin) {
        managementMutation { roomId -> roomRepository.removeAdmin(roomId, admin.adminId) }
    }

    fun muteMember(member: RoomMember, durationHours: Int = 1) {
        if (durationHours !in setOf(1, 2, 24)) return
        managementMutation { roomId ->
            roomRepository.muteUser(roomId, member.userId, reason = null, muteDurationHours = durationHours)
        }
    }

    /**
     * 封禁成员（群主 / 管理员；服务端会同时移出群，解封前不能再加入）。成功后立即从成员列表移除并提示，
     * 失败时展示服务端原因。沿用管理操作的提交锁，进行中不重复提交。
     */
    fun banMember(member: RoomMember) {
        val roomId = formState.value.selectedRoomId ?: return
        val generation = selectionGeneration
        if (formState.value.isSubmitting) return
        formState.update { it.copy(isSubmitting = true, errorMessage = null, infoMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable { roomRepository.banMember(roomId, member.userId) }.onSuccess {
                updateRoomForm(roomId, generation) { it.copy(infoMessage = AppText.string(R.string.v4_groups_ban_done, member.displayName)) }
                reloadManagementLists(roomId, generation)
            }.onFailure { error ->
                if (error is kotlinx.coroutines.CancellationException) throw error
                updateRoomForm(roomId, generation) { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.v4_groups_ban_failed)) }
            }
            updateRoomForm(roomId, generation) { it.copy(isSubmitting = false) }
        }
    }

    fun unmute(mute: GroupMute) {
        managementMutation { roomId -> roomRepository.unmuteUser(roomId, mute.userId) }
    }

    private fun managementMutation(write: suspend (String) -> Unit) {
        val roomId = formState.value.selectedRoomId ?: return
        val generation = selectionGeneration
        if (formState.value.isSubmitting) return
        formState.update { it.copy(isSubmitting = true, errorMessage = null, infoMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable { write(roomId) }.onSuccess {
                updateRoomForm(roomId, generation) { it.copy(infoMessage = AppText.string(R.string.g2_group_admin_action_saved)) }
                reloadManagementLists(roomId, generation)
            }.onFailure { error ->
                updateRoomForm(roomId, generation) { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_group_admin_action_failed)) }
            }
            updateRoomForm(roomId, generation) { it.copy(isSubmitting = false) }
        }
    }

    fun createRule() {
        val generation = selectionGeneration
        val form = formState.value
        val roomId = form.selectedRoomId ?: return
        if (form.isSubmitting || form.ruleTitle.isBlank() || form.ruleContent.isBlank()) return
        formState.update { it.copy(isSubmitting = true, errorMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable {
                if (form.editingRuleId == null) {
                    roomRepository.createRule(roomId, form.ruleTitle, form.ruleContent)
                } else {
                    roomRepository.updateRule(roomId, form.editingRuleId, title = form.ruleTitle, content = form.ruleContent)
                }
            }.onSuccess {
                updateRoomForm(roomId, generation) { it.copy(ruleTitle = "", ruleContent = "", editingRuleId = null, infoMessage = AppText.string(R.string.g2_rules_saved)) }
                refreshRulesAfterWrite(roomId, generation)
            }.onFailure { error ->
                updateRoomForm(roomId, generation) { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_rules_save_failed)) }
            }
            updateRoomForm(roomId, generation) { it.copy(isSubmitting = false) }
        }
    }

    fun editRule(rule: GroupRule) {
        if (formState.value.isSubmitting) return
        formState.update { it.copy(editingRuleId = rule.id, ruleTitle = rule.title, ruleContent = rule.content) }
    }

    fun cancelRuleEdit() {
        formState.update { it.copy(editingRuleId = null, ruleTitle = "", ruleContent = "") }
    }

    fun moveRule(rule: GroupRule, direction: Int) {
        val generation = selectionGeneration
        val form = formState.value
        val roomId = form.selectedRoomId ?: return
        if (form.isSubmitting || direction !in setOf(-1, 1)) return
        val reordered = form.rules.toMutableList()
        val index = reordered.indexOfFirst { it.id == rule.id }
        val target = index + direction
        if (index < 0 || target !in reordered.indices) return
        reordered.add(target, reordered.removeAt(index))
        formState.update { it.copy(isSubmitting = true, errorMessage = null) }
        viewModelScope.launch {
            // The API updates one rule at a time. Always reload after partial failure.
            val result = runCatchingCancellable {
                reordered.forEachIndexed { order, item ->
                    roomRepository.updateRule(roomId, item.id, orderIndex = order)
                }
            }
            runCatchingCancellable { roomRepository.listRules(roomId) }.onSuccess { rules ->
                updateRoomForm(roomId, generation) { it.copy(rules = rules) }
            }.onFailure { error ->
                updateRoomForm(roomId, generation) { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_rules_refresh_failed)) }
            }
            updateRoomForm(roomId, generation) {
                it.copy(
                    isSubmitting = false,
                    errorMessage = result.exceptionOrNull()
                        ?.let { error -> localizeServerError(error) ?: AppText.string(R.string.error_unexpected_generic) }
                        ?: it.errorMessage,
                )
            }
        }
    }

    fun loadMoreLogs() {
        val generation = selectionGeneration
        val logGeneration = logsGeneration
        val form = formState.value
        val roomId = form.selectedRoomId ?: return
        if (form.isLogsLoading || !form.canLoadMoreLogs) return
        val firstPage = form.logsRetryFirstPage
        val requestCursor = if (firstPage) null else form.logsNextCursor
        formState.update { it.copy(isLogsLoading = true, logsError = null, errorMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable {
                roomRepository.listOperationLogsPage(roomId, limit = 20, cursor = requestCursor).also {
                    require(!it.hasMore || (!it.nextCursor.isNullOrBlank() && it.nextCursor != requestCursor)) { AppText.string(R.string.g2_logs_load_failed_refresh) }
                }
            }.onSuccess { page ->
                    if (logGeneration == logsGeneration) updateRoomForm(roomId, generation) {
                        val logs = if (firstPage) page.logs.distinctBy { it.id } else (it.logs + page.logs).distinctBy { it.id }
                        it.copy(logs = logs, logsNextCursor = page.nextCursor, canLoadMoreLogs = page.hasMore, logsError = null, logsRetryFirstPage = false)
                    }
                }.onFailure { error ->
                    if (logGeneration == logsGeneration) updateRoomForm(roomId, generation) {
                        it.copy(logsError = localizeServerError(error) ?: AppText.string(R.string.g2_logs_load_failed), canLoadMoreLogs = true)
                    }
                }
            if (logGeneration == logsGeneration) updateRoomForm(roomId, generation) { it.copy(isLogsLoading = false) }
        }
    }

    private fun updateRoomForm(roomId: String, generation: Long = selectionGeneration, transform: (GroupManagementFormState) -> GroupManagementFormState) {
        formState.update { previous ->
            if (previous.selectedRoomId != roomId || generation != selectionGeneration) previous
            else transform(previous).let { next ->
                if (suppressPendingFeedback) next.copy(errorMessage = null, infoMessage = null) else next
            }
        }
        if (!formState.value.isSubmitting && !formState.value.isUploadingAvatar) suppressPendingFeedback = false
    }

    fun setRuleActive(rule: GroupRule, isActive: Boolean) {
        ruleMutation { roomId -> roomRepository.updateRule(roomId, rule.id, isActive = isActive) }
    }

    fun deleteRule(rule: GroupRule) {
        ruleMutation { roomId -> roomRepository.deleteRule(roomId, rule.id) }
    }

    private fun ruleMutation(write: suspend (String) -> Unit) {
        val roomId = formState.value.selectedRoomId ?: return
        val generation = selectionGeneration
        if (formState.value.isSubmitting) return
        formState.update { it.copy(isSubmitting = true, errorMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable { write(roomId) }.onSuccess {
                updateRoomForm(roomId, generation) { it.copy(infoMessage = AppText.string(R.string.g2_rules_updated)) }
                refreshRulesAfterWrite(roomId, generation)
            }.onFailure { error ->
                updateRoomForm(roomId, generation) { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_rules_update_failed)) }
            }
            updateRoomForm(roomId, generation) { it.copy(isSubmitting = false) }
        }
    }

    private suspend fun refreshRulesAfterWrite(roomId: String, generation: Long) {
        runCatchingCancellable { roomRepository.listRules(roomId) }.onSuccess { rules ->
            updateRoomForm(roomId, generation) { it.copy(rules = rules) }
        }.onFailure {
            updateRoomForm(roomId, generation) { it.copy(errorMessage = AppText.string(R.string.g2_rules_saved_refresh_failed)) }
        }
    }

    fun leaveSelectedRoom(onDone: (roomId: String) -> Unit = {}) {
        val generation = selectionGeneration
        settingsMutation { roomId ->
            roomRepository.leaveRoom(roomId)
            if (generation == selectionGeneration) clearSelection()
            onDone(roomId)
        }
    }

    fun dissolveSelectedRoom(onDone: (roomId: String) -> Unit = {}) {
        val generation = selectionGeneration
        settingsMutation { roomId ->
            roomRepository.dissolveRoom(roomId)
            if (generation == selectionGeneration) clearSelection()
            onDone(roomId)
        }
    }

    // ---- v4 群组页面（011 T029）：只组合现有接口 ----

    /** v4 禁言时长：1 小时 / 1 天 / 7 天 / 30 天 / 永久（0）。 */
    fun muteMemberFor(member: RoomMember, durationHours: Int) {
        if (durationHours < 0) return
        managementMutation { roomId ->
            roomRepository.muteUser(roomId, member.userId, reason = null, muteDurationHours = durationHours)
        }
    }

    fun unmuteUser(userId: String) {
        managementMutation { roomId -> roomRepository.unmuteUser(roomId, userId) }
    }

    /** 撤销管理员：按成员 userId 找到管理员记录（服务端按 adminId 删除）。 */
    fun removeAdminByUserId(userId: String) {
        val admin = formState.value.admins.firstOrNull { it.adminId == userId } ?: return
        removeAdmin(admin)
    }

    /** “全部同意”：逐个同意待处理的入群申请；任一失败即停止并提示，已同意的保持。 */
    fun approveAllJoinRequests() {
        val roomId = formState.value.selectedRoomId ?: return
        val generation = selectionGeneration
        val pending = formState.value.joinRequests.filter { it.status == com.redcode.im.androidapp.core.model.JoinRequestStatus.Pending }
        if (pending.isEmpty() || formState.value.isSubmitting) return
        formState.update { it.copy(isSubmitting = true, errorMessage = null, infoMessage = null) }
        viewModelScope.launch {
            runCatchingCancellable {
                pending.forEach { request -> roomRepository.reviewJoinRequest(roomId = roomId, requestId = request.id, status = "approved") }
            }.onSuccess {
                updateRoomForm(roomId, generation) { it.copy(infoMessage = AppText.string(R.string.g2_join_request_handled)) }
            }.onFailure { error ->
                updateRoomForm(roomId, generation) { it.copy(errorMessage = localizeServerError(error) ?: AppText.string(R.string.g2_join_request_review_failed)) }
            }
            loadJoinRequests(roomId, generation)
            runCatchingCancellable { roomRepository.refreshMembers(roomId) }.onSuccess {
                updateRoomForm(roomId, generation) { it.copy(membersLoadedRoomId = roomId) }
            }
            updateRoomForm(roomId, generation) { it.copy(isSubmitting = false) }
        }
    }

    private val groupOwnerState = MutableStateFlow<Map<String, String>>(emptyMap())

    /**
     * 群主 ID（roomId -> ownerId）：`GET /rooms` 与群目录都不带群主，v4“我创建的”分栏按 `GET /rooms/{id}` 逐个补齐
     * （只查尚未知道的群，失败忽略）。
     */
    val groupOwners: StateFlow<Map<String, String>> = groupOwnerState

    fun loadGroupOwners(roomIds: Collection<String>) {
        val missing = roomIds.filter { it !in groupOwnerState.value }.distinct()
        if (missing.isEmpty()) return
        viewModelScope.launch {
            missing.forEach { roomId ->
                try {
                    roomRepository.getRoom(roomId)?.ownerId?.takeIf { it.isNotBlank() }?.let { owner ->
                        groupOwnerState.update { it + (roomId to owner) }
                    }
                } catch (error: kotlinx.coroutines.CancellationException) {
                    throw error
                } catch (_: Exception) {
                }
            }
        }
    }

    /** 进入 v4 加群申请 / 群管理页时刷新入群申请与邀请审批（角标与列表不依赖重新打开群资料）。 */
    fun refreshJoinRequests() {
        val roomId = formState.value.selectedRoomId ?: return
        val generation = selectionGeneration
        viewModelScope.launch {
            loadJoinRequests(roomId, generation)
            loadInviteApprovals(roomId, generation)
        }
    }

    /** 转让给指定成员（v4 选人页）。 */
    fun transferOwnerTo(userId: String) {
        onTransferTargetChange(userId)
        transferOwner()
    }

    /** 清空建群草稿（v4 建群页进入时）。 */
    fun resetCreateDraft() {
        formState.update { it.copy(groupName = "", groupDescription = "", selectedMemberIds = emptySet(), createMemberSearch = "", errorMessage = null, infoMessage = null) }
    }

    fun resetInviteSelection() {
        formState.update { it.copy(inviteSelection = emptySet(), inviteMessage = "", errorMessage = null, infoMessage = null) }
    }

    private fun loadSelectedRoomDetails(roomId: String) {
        val generation = selectionGeneration
        updateRoomForm(roomId, generation) { it.copy(isLoading = true, errorMessage = null, sectionErrors = emptyMap()) }
        viewModelScope.launch {
            runCatchingCancellable {
                roomRepository.getRoom(roomId)
                roomRepository.refreshMembers(roomId)
                updateRoomForm(roomId, generation) { it.copy(membersLoadedRoomId = roomId) }
                roomRepository.fetchGroupSettings(roomId)
                loadAnnouncement(roomId, generation)
                reloadManagementLists(roomId, generation)
            }.onFailure { error ->
                updateRoomForm(roomId, generation) { it.copy(sectionErrors = it.sectionErrors + ("details" to (localizeServerError(error) ?: AppText.string(R.string.g2_group_details_load_failed)))) }
            }
            updateRoomForm(roomId, generation) { it.copy(isLoading = false) }
        }
    }

    private suspend fun reloadManagementLists(roomId: String, generation: Long = selectionGeneration) {
        // Each domain has its own permission boundary; a denied log must not hide rules.
        runCatchingCancellable { roomRepository.listAdmins(roomId) }.onSuccess { admins ->
            updateRoomForm(roomId, generation) { it.copy(admins = admins) }
        }.onFailure {
            updateRoomForm(roomId, generation) { it.copy(sectionErrors = it.sectionErrors + ("admins" to AppText.string(R.string.g2_admins_unavailable))) }
        }
        runCatchingCancellable { roomRepository.listMutes(roomId) }.onSuccess { mutes ->
            updateRoomForm(roomId, generation) { it.copy(mutes = mutes) }
        }.onFailure {
            updateRoomForm(roomId, generation) { it.copy(sectionErrors = it.sectionErrors + ("mutes" to AppText.string(R.string.g2_mutes_unavailable))) }
        }
        runCatchingCancellable { roomRepository.listRules(roomId) }.onSuccess { rules ->
            updateRoomForm(roomId, generation) { it.copy(rules = rules) }
        }.onFailure {
            updateRoomForm(roomId, generation) { it.copy(sectionErrors = it.sectionErrors + ("rules" to AppText.string(R.string.g2_rules_unavailable))) }
        }
        if (generation != selectionGeneration) return
        val logGeneration = ++logsGeneration
        updateRoomForm(roomId, generation) { it.copy(isLogsLoading = true, logsError = null) }
        runCatchingCancellable {
            roomRepository.listOperationLogsPage(roomId).also {
                require(!it.hasMore || !it.nextCursor.isNullOrBlank()) { AppText.string(R.string.g2_logs_load_failed_refresh) }
            }
        }.onSuccess { page ->
            if (logGeneration == logsGeneration) updateRoomForm(roomId, generation) {
                it.copy(logs = page.logs.distinctBy { log -> log.id }, logsNextCursor = page.nextCursor, canLoadMoreLogs = page.hasMore, logsError = null, logsRetryFirstPage = false)
            }
        }.onFailure { error ->
            if (logGeneration == logsGeneration) updateRoomForm(roomId, generation) {
                it.copy(logsError = localizeServerError(error) ?: AppText.string(R.string.g2_logs_load_failed), canLoadMoreLogs = true, logsRetryFirstPage = true)
            }
        }
        if (logGeneration == logsGeneration) updateRoomForm(roomId, generation) { it.copy(isLogsLoading = false) }
        loadJoinRequests(roomId, generation)
        loadInviteApprovals(roomId, generation)
    }

    private suspend fun loadAnnouncement(roomId: String, generation: Long = selectionGeneration) {
        runCatchingCancellable {
            roomRepository.fetchAnnouncement(roomId)
        }.onSuccess { announcement ->
            updateRoomForm(roomId, generation) {
                it.copy(announcement = announcement, announcementDraft = announcement?.content.orEmpty())
            }
        }.onFailure {
            updateRoomForm(roomId, generation) { it.copy(sectionErrors = it.sectionErrors + ("announcement" to AppText.string(R.string.g2_announcement_unavailable))) }
        }
    }

    private suspend fun loadInviteApprovals(roomId: String, generation: Long = selectionGeneration) {
        runCatchingCancellable {
            roomRepository.listInviteApprovals(roomId, "all")
        }.onSuccess { approvals ->
            updateRoomForm(roomId, generation) { it.copy(inviteApprovals = approvals) }
        }.onFailure { error ->
            if (error is kotlinx.coroutines.CancellationException) throw error
            updateRoomForm(roomId, generation) { it.copy(sectionErrors = it.sectionErrors + ("invite-approvals" to AppText.string(R.string.invite_approvals_unavailable))) }
        }
    }

    private suspend fun loadJoinRequests(roomId: String, generation: Long = selectionGeneration) {
        runCatchingCancellable {
            roomRepository.listJoinRequests(roomId)
        }.onSuccess { requests ->
            updateRoomForm(roomId, generation) { it.copy(joinRequests = requests) }
        }.onFailure {
            updateRoomForm(roomId, generation) { it.copy(sectionErrors = it.sectionErrors + ("join-requests" to AppText.string(R.string.g2_join_requests_unavailable))) }
        }
    }
}

/** 邀请提交反馈中需要展示的资源，按顺序；created 仅在有直接邀请时携带数量。 */
internal fun inviteFeedbackResIds(result: GroupInvitationSubmitResult): List<Int> =
    buildList {
        if (result.pendingApprovals.isNotEmpty()) add(R.string.invite_submitted_pending_approval)
        result.skipped.map { it.reason }.distinct().forEach { reason ->
            add(
                when (reason) {
                    com.redcode.im.androidapp.core.model.InviteSkipReason.Self -> R.string.invite_skipped_self
                    com.redcode.im.androidapp.core.model.InviteSkipReason.UserNotFound -> R.string.invite_skipped_user_not_found
                    com.redcode.im.androidapp.core.model.InviteSkipReason.AlreadyMember -> R.string.invite_skipped_already_member
                    com.redcode.im.androidapp.core.model.InviteSkipReason.AlreadyPending -> R.string.invite_skipped_already_pending
                    com.redcode.im.androidapp.core.model.InviteSkipReason.AlreadyInvited -> R.string.invite_skipped_already_invited
                    com.redcode.im.androidapp.core.model.InviteSkipReason.Blocked -> R.string.invite_skipped_blocked
                    com.redcode.im.androidapp.core.model.InviteSkipReason.Unknown -> R.string.invite_skipped_unknown
                },
            )
        }
    }

private fun inviteSubmitFeedback(result: GroupInvitationSubmitResult): String {
    val parts = mutableListOf<String>()
    if (result.invitations.isNotEmpty()) parts += AppText.string(R.string.g2_invitations_created, result.invitations.size)
    inviteFeedbackResIds(result).forEach { parts += AppText.string(it) }
    if (parts.isEmpty()) parts += AppText.string(R.string.g2_invitations_created, 0)
    return parts.joinToString("\n")
}

internal fun inviteApprovalErrorMessage(error: Throwable): String {
    val failure = generateSequence(error) { it.cause }.take(8).filterIsInstance<com.redcode.im.androidapp.network.NetworkFailure>().firstOrNull()
    return when {
        failure?.statusCode == 404 -> AppText.string(R.string.invite_approval_not_found)
        failure?.statusCode == 403 ->
            serverMessageRes(error.message)?.let { AppText.string(it) } ?: AppText.string(R.string.invite_approval_forbidden)
        else -> localizeServerError(error) ?: AppText.string(R.string.invite_approval_review_failed)
    }
}

/** 待审核数量（徽标）。 */
internal fun List<GroupInviteApproval>.pendingCount(): Int = count { it.status == InviteApprovalStatus.Pending }

/** 只统计状态仍为 Pending 的邀请。 */
fun countPendingInvitations(invitations: List<GroupInvitation>): Int =
    invitations.count { it.status == GroupInvitationStatus.Pending }
