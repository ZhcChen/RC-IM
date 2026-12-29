package com.redcode.im.androidapp.data.contacts

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.FriendRequest
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.flowOf

interface ContactsRepository {
    val contacts: Flow<List<Contact>>

    val incomingRequests: Flow<List<FriendRequest>>
        get() = flowOf(emptyList())

    val outgoingRequests: Flow<List<FriendRequest>>
        get() = flowOf(emptyList())

    suspend fun refreshContacts() = Unit

    suspend fun refreshFriendRequests() = Unit

    suspend fun search(query: String): List<Contact>

    suspend fun addLocalContact(contact: Contact)

    suspend fun sendFriendRequest(targetUserId: String, message: String? = null) = Unit

    suspend fun respondFriendRequest(requestId: String, accept: Boolean) = Unit

    suspend fun withdrawFriendRequest(requestId: String) = Unit

    suspend fun ensurePrivateChat(friendUserId: String): String? = null

    suspend fun fetchUser(userId: String): Contact? = null

    /**
     * 扫码加好友名片。失败以 [NetworkFailure] 抛出：
     * 403 无权限、404 用户不存在/已封禁，statusCode 为空表示网络层失败。
     * 默认实现基于 [fetchUser] 与本地联系人，仅供内存/测试仓库使用。
     */
    suspend fun fetchUserCard(userId: String): UserCard {
        val contact = fetchUser(userId) ?: throw NetworkFailure(statusCode = 404, message = AppText.string(R.string.g3_user_not_found), clientLocalized = true)
        val isFriend = contacts.first().any { it.userId == userId }
        return UserCard(contact = contact, isFriend = isFriend)
    }

    suspend fun updateFriendRemark(friendUserId: String, remark: String?) = Unit

    suspend fun deleteFriend(friendUserId: String) = Unit

    suspend fun clearLocalState() = Unit
}
