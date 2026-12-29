package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.data.auth.BackendAuthSession
import com.redcode.im.androidapp.data.auth.BackendAuthUser
import com.redcode.im.androidapp.data.auth.InMemoryAuthSessionStore
import com.redcode.im.androidapp.data.blocked.BackendBlockedUserInfo
import com.redcode.im.androidapp.data.blocked.BlockedRemoteDataSource
import com.redcode.im.androidapp.data.blocked.RemoteBlockedRepository
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Test

class RemoteBlockedRepositoryTest {
    @Test
    fun listBlocked_usesSessionToken() =
        runTest {
            val initial = BackendAuthSession("token", "refresh", BackendAuthUser("user-1", username = "tester")).toDomain()
            val remote = FakeBlockedRemoteDataSource()
            val repository = RemoteBlockedRepository(remote, InMemoryAuthSessionStore(initial))

            val users = repository.listBlocked()

            assertEquals("token", remote.listToken)
            assertEquals(1, users.size)
            assertEquals("Pixel 8 Pro", users.single().displayName)
        }

    @Test
    fun blockAndUnblock_useSessionTokenAndUserId() =
        runTest {
            val initial = BackendAuthSession("token", "refresh", BackendAuthUser("user-1", username = "tester")).toDomain()
            val remote = FakeBlockedRemoteDataSource()
            val repository = RemoteBlockedRepository(remote, InMemoryAuthSessionStore(initial))

            repository.blockUser("user-2")
            repository.unblockUser("user-2")

            assertEquals("token" to "user-2", remote.blockCall)
            assertEquals("token" to "user-2", remote.unblockCall)
        }

    @Test
    fun listBlocked_requiresLogin() =
        runTest {
            val repository = RemoteBlockedRepository(FakeBlockedRemoteDataSource(), InMemoryAuthSessionStore())

            val error =
                assertThrows(IllegalStateException::class.java) {
                    runBlocking { repository.listBlocked() }
                }

            assertEquals("登录状态已过期", error.message)
        }

    private class FakeBlockedRemoteDataSource : BlockedRemoteDataSource {
        var listToken: String? = null
        var blockCall: Pair<String, String>? = null
        var unblockCall: Pair<String, String>? = null

        override suspend fun listBlocked(token: String, limit: Int): List<BackendBlockedUserInfo> {
            listToken = token
            return listOf(
                BackendBlockedUserInfo(
                    userId = "user-2",
                    username = "pixel8",
                    nickname = "Pixel 8 Pro",
                    blockedAt = "2026-08-10T08:00:00Z",
                ),
            )
        }

        override suspend fun blockUser(token: String, userId: String) {
            blockCall = token to userId
        }

        override suspend fun unblockUser(token: String, userId: String) {
            unblockCall = token to userId
        }
    }
}
