package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.model.BlockedUser
import com.redcode.im.androidapp.data.blocked.InMemoryBlockedRepository
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class BlockedRepositoryTest {
    @Test
    fun inMemoryListsBlocksAndUnblocks() =
        runTest {
            val repository = InMemoryBlockedRepository()

            assertTrue(repository.listBlocked().isEmpty())

            repository.blockUser("user-2")
            assertEquals("user-2", repository.listBlocked().single().userId)

            repository.unblockUser("user-2")
            assertTrue(repository.listBlocked().isEmpty())
        }

    @Test
    fun inMemoryKeepsSeedAndDoesNotDuplicateBlock() =
        runTest {
            val repository =
                InMemoryBlockedRepository(
                    listOf(BlockedUser(userId = "user-1", username = "pixel8", nickname = "Pixel 8 Pro")),
                )

            repository.blockUser("user-1")

            assertEquals(1, repository.listBlocked().size)
            assertEquals("Pixel 8 Pro", repository.listBlocked().single().displayName)
        }
}
