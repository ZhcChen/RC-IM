package com.redcode.im.androidapp.data.chat

import androidx.datastore.preferences.core.PreferenceDataStoreFactory
import java.io.File
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.async
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.runBlocking
import okio.Path.Companion.toPath
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

/** 草稿存储：落盘与重开恢复（DataStore）、账号隔离、空白即清除、按账号 / 全部清空。内存实现走同一组断言。 */
class ChatDraftStoreTest {
    @get:Rule
    val temp = TemporaryFolder()

    private fun storage(path: okio.Path) =
        androidx.datastore.core.okio.OkioStorage(okio.FileSystem.SYSTEM, androidx.datastore.preferences.core.PreferencesSerializer) { path }

    private fun dataStoreStore(file: File, scope: CoroutineScope) =
        DataStoreChatDraftStore(PreferenceDataStoreFactory.create(storage = storage(file.absolutePath.toPath()), scope = scope))

    private fun contract(store: ChatDraftStore) = runBlocking {
        assertNull(store.draft("u1", "r1"))
        store.setDraft("u1", "r1", "hola")
        store.setDraft("u1", "r2", "adiós\n多行")
        store.setDraft("u2", "r1", "other account")
        assertEquals("hola", store.draft("u1", "r1"))
        assertEquals("other account", store.draft("u2", "r1"))
        assertEquals(mapOf("r1" to "hola", "r2" to "adiós\n多行"), store.drafts("u1"))

        // 空白等同清除。
        store.setDraft("u1", "r1", "  \n ")
        assertNull(store.draft("u1", "r1"))
        store.setDraft("u1", "r1", "again")
        store.clear("u1", "r1")
        assertNull(store.draft("u1", "r1"))
        assertEquals("adiós\n多行", store.draft("u1", "r2"))

        // 清账号只影响该账号。
        store.clearAccount("u1")
        assertTrue(store.drafts("u1").isEmpty())
        assertEquals("other account", store.draft("u2", "r1"))
        store.clearAll()
        assertTrue(store.drafts("u2").isEmpty())

        // 清理会封锁账号写入，重新在线（聊天页打开）后恢复。
        store.activate("u1")
        store.activate("u2")
        // 空的 userId / roomId 不写。
        store.setDraft("", "r1", "x")
        store.setDraft("u1", "", "x")
        assertTrue(store.drafts("u1").isEmpty())
        // 过长草稿按码点截断：边界处的 emoji（代理对）不会被从中间切开。
        store.setDraft("u1", "r1", "a".repeat(ChatDraftStore.MAX_DRAFT_CHARS - 1) + "😀tail")
        val truncated = store.draft("u1", "r1")!!
        assertEquals(ChatDraftStore.MAX_DRAFT_CHARS, truncated.codePointCount(0, truncated.length))
        assertTrue(truncated.endsWith("😀"))

        // 清理后迟到的写入被丢弃，重新 activate 后恢复；clearAll 封锁所有账号直到各自 activate。
        store.clearAccount("u1")
        store.setDraft("u1", "r1", "late")
        assertNull(store.draft("u1", "r1"))
        store.setDraft("u2", "r1", "other fine")
        assertEquals("other fine", store.draft("u2", "r1"))
        store.clearAll()
        store.setDraft("u2", "r1", "late all")
        assertNull(store.draft("u2", "r1"))
        store.activate("u2")
        store.setDraft("u2", "r1", "back")
        assertEquals("back", store.draft("u2", "r1"))
        store.setDraft("u1", "r1", "u1 still blocked")
        assertNull(store.draft("u1", "r1"))
    }

    @Test
    fun truncationKeepsShortTextAndSurrogatePairsIntact() {
        assertEquals("hola", ChatDraftStore.truncateByCodePoints("hola", 10))
        assertEquals("😀😀", ChatDraftStore.truncateByCodePoints("😀😀😀", 2))
        assertEquals("a😀", ChatDraftStore.truncateByCodePoints("a😀b", 2))
    }

    /** 并发：清理与迟到补写交错执行，清理返回后不可能残留该账号的草稿。 */
    private fun concurrentClear(store: ChatDraftStore) = runBlocking {
        repeat(20) { round ->
            val writers = (1..40).map { i ->
                this.async(Dispatchers.Default) { store.setDraft("u", "r$i", "text $round/$i") }
            }
            kotlinx.coroutines.yield()
            store.clearAccount("u")
            writers.forEach { it.await() }
            assertTrue("第 $round 轮清理后不应残留", store.drafts("u").isEmpty())
            store.activate("u")
        }
    }

    @Test
    fun inMemoryClearRacingWithLateWritesLeavesNothing() = concurrentClear(InMemoryChatDraftStore())

    @Test
    fun dataStoreClearRacingWithLateWritesLeavesNothing() {
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
        concurrentClear(dataStoreStore(File(temp.root, "race.preferences_pb"), scope))
        runBlocking { scope.coroutineContext[Job]!!.cancelAndJoin() }
    }

    @Test
    fun inMemoryStoreHonorsContract() = contract(InMemoryChatDraftStore())

    @Test
    fun dataStoreHonorsContract() {
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
        contract(dataStoreStore(File(temp.root, "contract.preferences_pb"), scope))
        runBlocking { scope.coroutineContext[Job]!!.cancelAndJoin() }
    }

    @Test
    fun dataStoreDraftsSurviveProcessRestart() = runBlocking {
        // 同一文件开两个独立实例，模拟进程被杀后重开：第一实例写入，第二实例读回。
        val file = File(temp.root, "restart.preferences_pb")
        val scope1 = CoroutineScope(SupervisorJob() + Dispatchers.IO)
        val first = dataStoreStore(file, scope1)
        first.setDraft("user-a", "room-1", "未发送的消息")
        first.setDraft("user-b", "room-1", "b 的草稿")
        scope1.coroutineContext[Job]!!.cancelAndJoin()
        assertTrue("草稿已落盘", file.length() > 0)

        val scope2 = CoroutineScope(SupervisorJob() + Dispatchers.IO)
        val second = dataStoreStore(file, scope2)
        assertEquals("未发送的消息", second.draft("user-a", "room-1"))
        assertEquals("b 的草稿", second.draft("user-b", "room-1"))
        second.clearAccount("user-a")
        scope2.coroutineContext[Job]!!.cancelAndJoin()

        val scope3 = CoroutineScope(SupervisorJob() + Dispatchers.IO)
        val third = dataStoreStore(file, scope3)
        assertNull(third.draft("user-a", "room-1"))
        assertEquals("b 的草稿", third.draft("user-b", "room-1"))
        scope3.coroutineContext[Job]!!.cancelAndJoin()
    }
}
