package com.redcode.im.androidapp.data.contacts

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.FriendRequest
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

class RemoteContactsRepository(
    private val remoteDataSource: FriendRemoteDataSource,
    private val session: StateFlow<AuthSession?>,
) : ContactsRepository {
    private val state = MutableStateFlow<List<Contact>>(emptyList())
    private val incomingState = MutableStateFlow<List<FriendRequest>>(emptyList())
    private val outgoingState = MutableStateFlow<List<FriendRequest>>(emptyList())

    override val contacts = state.asStateFlow()
    override val incomingRequests = incomingState.asStateFlow()
    override val outgoingRequests = outgoingState.asStateFlow()

    override suspend fun refreshContacts() {
        state.value =
            remoteDataSource
                .fetchFriends(requireToken())
                .map { it.toContact() }
                .sortedBy { it.displayName.lowercase() }
    }

    override suspend fun refreshFriendRequests() {
        val token = requireToken()
        incomingState.value =
            remoteDataSource
                .fetchFriendRequests(direction = "incoming", token = token)
                .map { it.toDomain() }
        outgoingState.value =
            remoteDataSource
                .fetchFriendRequests(direction = "outgoing", token = token)
                .map { it.toDomain() }
    }

    override suspend fun search(query: String): List<Contact> =
        remoteDataSource
            .searchUsers(keyword = query, token = requireToken())
            .map { it.toContact() }
            .sortedBy { it.displayName.lowercase() }

    override suspend fun addLocalContact(contact: Contact) {
        sendFriendRequest(contact.userId)
    }

    override suspend fun sendFriendRequest(targetUserId: String, message: String?) {
        val request =
            remoteDataSource
                .sendFriendRequest(targetUserId = targetUserId, message = message, token = requireToken())
                .toDomain()
        outgoingState.value = upsertRequest(outgoingState.value, request)
    }

    override suspend fun respondFriendRequest(requestId: String, accept: Boolean) {
        val request =
            remoteDataSource
                .respondFriendRequest(requestId = requestId, accept = accept, token = requireToken())
                .toDomain()
        incomingState.value =
            incomingState.value.map { if (it.id == requestId) request else it }
        if (accept) refreshContacts()
    }

    override suspend fun withdrawFriendRequest(requestId: String) {
        val request =
            remoteDataSource
                .withdrawFriendRequest(requestId = requestId, token = requireToken())
                .toDomain()
        outgoingState.value =
            outgoingState.value.map { if (it.id == requestId) request else it }
    }

    override suspend fun ensurePrivateChat(friendUserId: String): String =
        remoteDataSource.ensurePrivateChat(friendUserId = friendUserId, token = requireToken()).roomId

    override suspend fun fetchUser(userId: String): Contact =
        remoteDataSource.fetchUser(userId = userId, token = requireToken()).toContact()

    override suspend fun fetchUserCard(userId: String): UserCard =
        remoteDataSource.fetchUserCard(userId = userId, token = requireToken()).toDomain()

    override suspend fun updateFriendRemark(friendUserId: String, remark: String?) {
        val updatedRemark = remoteDataSource.updateFriendRemark(friendUserId = friendUserId, remark = remark, token = requireToken())
        state.value =
            state.value.map { contact ->
                if (contact.userId == friendUserId) contact.copy(remark = updatedRemark) else contact
            }
    }

    override suspend fun deleteFriend(friendUserId: String) {
        remoteDataSource.deleteFriend(friendUserId = friendUserId, token = requireToken())
        state.value = state.value.filterNot { it.userId == friendUserId }
    }

    override suspend fun clearLocalState() {
        incomingState.value = emptyList()
        outgoingState.value = emptyList()
    }

    private fun requireToken(): String =
        session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
            ?: throw IllegalStateException(AppText.string(R.string.g3_login_first))

    // 只替换同 id 的旧条目，保留已处理的申请：发出的 Tab 按处理日期分组显示已处理记录（011 T038），
    // 发送新申请后它们不应在下次刷新前消失。
    private fun upsertRequest(current: List<FriendRequest>, request: FriendRequest): List<FriendRequest> =
        listOf(request) + current.filterNot { it.id == request.id }
}
