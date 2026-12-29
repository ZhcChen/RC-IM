package com.redcode.im.androidapp.data.blocked

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.BlockedUser
import com.redcode.im.androidapp.data.auth.AuthSessionStore
import com.redcode.im.androidapp.ui.i18n.AppText

class RemoteBlockedRepository(
    private val remoteDataSource: BlockedRemoteDataSource,
    sessionStore: AuthSessionStore,
) : BlockedRepository {
    override val session = sessionStore.session

    override suspend fun listBlocked(): List<BlockedUser> {
        val current = session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))
        return remoteDataSource.listBlocked(current.tokens.accessToken).map { it.toDomain() }
    }

    override suspend fun blockUser(userId: String) {
        val current = session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))
        remoteDataSource.blockUser(current.tokens.accessToken, userId.trim())
    }

    override suspend fun unblockUser(userId: String) {
        val current = session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))
        remoteDataSource.unblockUser(current.tokens.accessToken, userId.trim())
    }
}
