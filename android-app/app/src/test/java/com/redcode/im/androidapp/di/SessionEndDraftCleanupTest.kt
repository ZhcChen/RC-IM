package com.redcode.im.androidapp.di

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.data.auth.SessionEndReason
import com.redcode.im.androidapp.data.chat.InMemoryChatDraftStore
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.Job
import kotlinx.coroutines.cancel
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** 会话变化经 `watchSessionEnd`（生产里 ProcessAppGraph 启动的那个观察者）清掉离开账号的草稿，手动与被动退出一致。 */
@OptIn(ExperimentalCoroutinesApi::class)
class SessionEndDraftCleanupTest {
    private class Rig(
        val auth: InMemoryAuthRepository,
        val drafts: InMemoryChatDraftStore,
        val aliceId: String,
        val scope: CoroutineScope,
    )

    private suspend fun TestScope.rig(): Rig {
        val auth = InMemoryAuthRepository()
        val drafts = InMemoryChatDraftStore()
        val container = AppContainer(RedCodeEnvironment.localEmulator(), authRepositoryOverride = auth, chatDraftStore = drafts)
        val session = auth.register("alice01", "Passw0rd!x", "Alice")
        drafts.setDraft(session.user.id, "room-1", "alice draft")
        drafts.setDraft("someone-else", "room-1", "other draft")
        val scope = CoroutineScope(UnconfinedTestDispatcher(testScheduler) + Job())
        scope.watchSessionEnd(container)
        return Rig(auth, drafts, session.user.id, scope)
    }

    @Test
    fun manualLogoutClearsOnlyTheLeavingAccountsDrafts() = runTest {
        val rig = rig()
        rig.auth.logout()
        assertTrue(rig.drafts.drafts(rig.aliceId).isEmpty())
        assertEquals("other draft", rig.drafts.draft("someone-else", "room-1"))
        rig.scope.cancel()
    }

    @Test
    fun passiveSessionEndsAlsoClearDrafts() = runTest {
        for (reason in SessionEndReason.values()) {
            val rig = rig()
            rig.auth.endSession(reason)
            assertTrue("$reason", rig.drafts.drafts(rig.aliceId).isEmpty())
            assertEquals("other draft", rig.drafts.draft("someone-else", "room-1"))
            rig.scope.cancel()
        }
    }

    @Test
    fun sessionUpdateForTheSameUserKeepsDrafts() = runTest {
        val rig = rig()
        rig.auth.updateProfile("Alice 2")
        assertEquals("alice draft", rig.drafts.draft(rig.aliceId, "room-1"))
        rig.scope.cancel()
    }
}
