package com.redcode.im.androidapp.persistence

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.FriendRequest
import com.redcode.im.androidapp.core.model.friendRemarkMap
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.data.contacts.FriendRemoteDataSource
import com.redcode.im.androidapp.data.contacts.UserCard
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.first

class CachedRemoteContactsRepository(
    private val remoteDataSource: FriendRemoteDataSource,
    private val session: StateFlow<AuthSession?>,
    private val localRepository: RoomContactsRepository,
    /** 好友列表刷新失败后做延迟重试的作用域；为 null 时不重试（单测与无后台作用域场景）。 */
    private val retryScope: CoroutineScope? = null,
    /** 重试前的等待时长（毫秒），长度即重试上限，默认 2 次指数退避。 */
    private val retryDelaysMillis: List<Long> = listOf(3_000L, 9_000L),
) : ContactsRepository {
    private var retryJob: Job? = null

    private val incomingState = MutableStateFlow<List<FriendRequest>>(emptyList())
    private val outgoingState = MutableStateFlow<List<FriendRequest>>(emptyList())

    /**
     * 好友备注（userId -> 备注）的内存镜像，叠加在本地缓存之上。备注已持久化到 `contacts.remark`（v18 迁移），
     * 冷启动时先由本地缓存恢复，这层只负责在远端刷新、改备注、删好友后即时覆盖，
     * 避免群聊发送者名、成员列表、已读名单（V23-28/V23-30/V23-31）在刷新失败时退回昵称。
     */
    private val remarkState = MutableStateFlow<Map<String, String>>(emptyMap())

    /**
     * 好友原昵称与个性签名（userId -> 远端好友对象）的内存镜像：缓存表同样没有这两列，v4 联系人页
     * “备注优先并保留原昵称”需要它们。与 [remarkState] 同时更新；冷启动刷新成功前为空（只显示合成后的显示名）。
     */
    private val profileState = MutableStateFlow<Map<String, Contact>>(emptyMap())

    override val contacts: Flow<List<Contact>> =
        combine(localRepository.contacts, remarkState, profileState) { contacts, remarks, profiles ->
            if (remarks.isEmpty() && profiles.isEmpty()) {
                contacts
            } else {
                contacts.map { contact ->
                    val withRemark = remarks[contact.userId]?.let { contact.copy(remark = it) } ?: contact
                    profiles[contact.userId]?.let { remote ->
                        withRemark.copy(
                            nickname = withRemark.nickname ?: remote.nickname,
                            signature = withRemark.signature ?: remote.signature,
                        )
                    } ?: withRemark
                }
            }
        }
    override val incomingRequests = incomingState.asStateFlow()
    override val outgoingRequests = outgoingState.asStateFlow()

    override suspend fun refreshContacts() {
        try {
            fetchAndStoreContacts()
            retryJob?.cancel()
            retryJob = null
        } catch (error: CancellationException) {
            throw error
        } catch (error: Exception) {
            scheduleRetry()
            throw error
        }
    }

    private fun scheduleRetry() {
        val scope = retryScope ?: return
        if (retryDelaysMillis.isEmpty() || retryJob?.isActive == true) return
        if (session.value?.tokens?.accessToken.isNullOrBlank()) return
        retryJob =
            scope.launch {
                for (delayMillis in retryDelaysMillis) {
                    delay(delayMillis)
                    try {
                        fetchAndStoreContacts()
                        return@launch
                    } catch (error: CancellationException) {
                        throw error
                    } catch (_: Exception) {
                        // 静默：到上限仍失败就保留本地缓存（含已持久化备注），等下一次事件或手动刷新。
                    }
                }
            }
    }

    private suspend fun fetchAndStoreContacts() {
        val contacts =
            remoteDataSource
                .fetchFriends(requireToken())
                .map { it.toContact() }
                .sortedBy { it.displayName.lowercase() }
        localRepository.syncContacts(contacts)
        remarkState.value = contacts.friendRemarkMap()
        profileState.value = contacts.associateBy { it.userId }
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
        val normalized = updatedRemark?.trim()?.takeIf { it.isNotEmpty() }
        remarkState.value =
            if (normalized != null) remarkState.value + (friendUserId to normalized) else remarkState.value - friendUserId
        val current = localRepository.contacts.first().firstOrNull { it.userId == friendUserId }
        if (current != null) {
            localRepository.addLocalContact(current.copy(remark = normalized))
        }
        // 缓存表的 displayName 由「备注 > 昵称 > 账号」生成，改备注后需要重新拉一次好友列表才会更新；失败不影响备注本身已生效。
        try {
            refreshContacts()
        } catch (error: CancellationException) {
            throw error
        } catch (_: Exception) {
            // 备注已写入远端与内存镜像；displayName 等下次刷新。
        }
    }

    override suspend fun deleteFriend(friendUserId: String) {
        remoteDataSource.deleteFriend(friendUserId = friendUserId, token = requireToken())
        remarkState.value = remarkState.value - friendUserId
        profileState.value = profileState.value - friendUserId
        localRepository.remove(friendUserId)
    }

    override suspend fun clearLocalState() {
        retryJob?.cancel()
        retryJob = null
        incomingState.value = emptyList()
        outgoingState.value = emptyList()
        remarkState.value = emptyMap()
        profileState.value = emptyMap()
        localRepository.clear()
    }

    private fun requireToken(): String =
        session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
            ?: throw IllegalStateException(AppText.string(R.string.g3_login_first))

    // 只替换同 id 的旧条目，保留已处理的申请：发出的 Tab 按处理日期分组显示已处理记录（011 T038），
    // 发送新申请后它们不应在下次刷新前消失。
    private fun upsertRequest(current: List<FriendRequest>, request: FriendRequest): List<FriendRequest> =
        listOf(request) + current.filterNot { it.id == request.id }
}
