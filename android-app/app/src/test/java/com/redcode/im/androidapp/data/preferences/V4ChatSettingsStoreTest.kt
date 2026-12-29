package com.redcode.im.androidapp.data.preferences

import androidx.datastore.preferences.core.PreferenceDataStoreFactory
import java.io.File
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import okio.Path.Companion.toPath
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

/** 011 T050 聊天设置：全局开关持久化，“回车键发送”作为会话默认值且不覆盖会话内单独设置。 */
class V4ChatSettingsStoreTest {
    @get:Rule
    val temp = TemporaryFolder()

    @Test
    fun override_readsOnlyExplicitRoomValue() {
        assertNull(ChatEnterToSendOverride.explicitValue(null))
        assertNull(ChatEnterToSendOverride.explicitValue("""{"fontScale":1.2}"""))
        assertNull(ChatEnterToSendOverride.explicitValue("not json"))
        assertEquals(false, ChatEnterToSendOverride.explicitValue("""{"enterToSend":false}"""))
        assertTrue(ChatEnterToSendOverride.effective("""{"fontScale":1.2}""", global = true))
        assertFalse(ChatEnterToSendOverride.effective("""{"enterToSend":false}""", global = true))
        assertEquals("""{"a":1,"enterToSend":false}""", ChatEnterToSendOverride.encode("""{"a":1}""", value = false, explicit = true))
        assertEquals("""{"a":1}""", ChatEnterToSendOverride.encode("""{"a":1,"enterToSend":true}""", value = true, explicit = false))
    }

    @Test
    fun globalEnterToSendIsDefaultUntilChatOverridesIt() = runBlocking {
        val path = File(temp.root, "redcode_preferences.preferences_pb").absolutePath.toPath()
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
        val store = DataStoreUserPreferenceStore(PreferenceDataStoreFactory.create(storage = storage(path), scope = scope))

        assertEquals(V4ChatSettings(), store.v4ChatSettings.first())
        assertFalse(store.chatPreferences("room-a").first().enterToSend)

        store.updateV4ChatSettings { it.copy(enterToSend = true, compressImages = false) }
        assertEquals(V4ChatSettings(enterToSend = true, compressImages = false), store.v4ChatSettings.first())
        // 没有单独设置的会话（含改过字号等其它项的会话）跟随全局。
        assertTrue(store.chatPreferences("room-a").first().enterToSend)
        store.updateChatPreferences("room-a") { it.copy(fontScale = 1.2f) }
        assertTrue(store.chatPreferences("room-a").first().enterToSend)
        store.updateV4ChatSettings { it.copy(enterToSend = false) }
        assertFalse(store.chatPreferences("room-a").first().enterToSend)

        // 会话内设置条单独打开后，全局再变也不影响该会话；关掉后同样保留会话值。
        store.updateChatPreferences("room-b") { it.copy(enterToSend = true) }
        store.updateV4ChatSettings { it.copy(enterToSend = true) }
        store.updateChatPreferences("room-b") { it.copy(enterToSend = false) }
        assertFalse(store.chatPreferences("room-b").first().enterToSend)
        assertTrue(store.chatPreferences("room-c").first().enterToSend)
        store.updateChatPreferences("room-b") { it.copy(fontScale = 0.9f) }
        assertFalse(store.chatPreferences("room-b").first().enterToSend)
        scope.coroutineContext[Job]!!.cancelAndJoin()
    }

    private fun storage(path: okio.Path) =
        androidx.datastore.core.okio.OkioStorage(okio.FileSystem.SYSTEM, androidx.datastore.preferences.core.PreferencesSerializer) { path }
}
