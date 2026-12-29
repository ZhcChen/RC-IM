package com.redcode.im.androidapp.ui.v4

import androidx.datastore.preferences.core.PreferenceDataStoreFactory
import com.redcode.im.androidapp.data.preferences.DataStoreUserPreferenceStore
import com.redcode.im.androidapp.ui.theme.V4Tokens
import java.io.File
import okio.Path.Companion.toPath
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class V4AppearanceTest {
    @get:Rule
    val temp = TemporaryFolder()

    @Test
    fun defaults_areSkyBlueStandardFontFollowSystemTheme() {
        val d = V4Appearance.Default
        assertEquals("telegram", d.accentId)
        assertEquals(V4Accents.DEFAULT_ID, V4Tokens.Accents.first().id)
        assertEquals(V4FontScale.Standard, d.fontScale)
        // 011 T031：全部页面有深色配色后默认跟随系统。
        assertEquals(V4ThemeMode.System, d.themeMode)
        assertEquals(V4ThemeMode.System, V4ThemeMode.Default)
        assertTrue(d.themeMode.isDark(systemDark = true))
        assertFalse(d.themeMode.isDark(systemDark = false))
    }

    @Test
    fun themeMode_unsetOrInvalidPreferenceFollowsSystem_explicitChoicesStillApply() {
        // 没写过偏好、偏好值非法：跟随系统。
        listOf(null, "", "sepia").forEach { raw ->
            val mode = V4ThemeMode.fromPersisted(raw)
            assertEquals("raw=$raw", V4ThemeMode.System, mode)
            assertTrue("raw=$raw", mode.isDark(systemDark = true))
        }
        // 手动选浅色：系统深色也保持浅色。
        assertFalse(V4ThemeMode.fromPersisted("light").isDark(systemDark = true))
        // 用户手动选的深色、跟随系统仍然生效。
        assertTrue(V4ThemeMode.fromPersisted("dark").isDark(systemDark = false))
        assertTrue(V4ThemeMode.fromPersisted("system").isDark(systemDark = true))
        assertFalse(V4ThemeMode.fromPersisted("system").isDark(systemDark = false))
    }

    @Test
    fun accentIds_matchPrototypeOrderAndNormalizeUnknown() {
        assertEquals(
            listOf("telegram", "chatly", "violet", "pink", "orange", "green", "indigo", "rose", "graphite"),
            V4Accents.ids,
        )
        assertEquals("violet", V4Accents.normalize("violet"))
        assertEquals("telegram", V4Accents.normalize("purple"))
        assertEquals("telegram", V4Accents.normalize(""))
        assertEquals("telegram", V4Accents.normalize(null))
        assertEquals("telegram", V4Appearance(accentId = "nope").normalized().accentId)
    }

    @Test
    fun accentNameResources_areDistinctPerAccent() {
        val res = V4Accents.ids.map(V4Accents::nameRes)
        assertEquals(9, res.toSet().size)
        assertEquals(V4Accents.nameRes("telegram"), V4Accents.nameRes("unknown"))
    }

    @Test
    fun fromPersisted_fallsBackPerField() {
        val a = V4Appearance.fromPersisted("dark", "rose", "extra_large")
        assertEquals(V4Appearance(V4ThemeMode.Dark, "rose", V4FontScale.ExtraLarge), a)
        val b = V4Appearance.fromPersisted("sepia", "rose", "huge")
        assertEquals(V4Appearance(V4ThemeMode.System, "rose", V4FontScale.Standard), b)
        assertEquals(V4Appearance.Default, V4Appearance.fromPersisted(null, null, null))
    }

    @Test
    fun themeMode_resolvesDarkness() {
        assertFalse(V4ThemeMode.Light.isDark(systemDark = true))
        assertTrue(V4ThemeMode.Dark.isDark(systemDark = false))
        assertTrue(V4ThemeMode.System.isDark(systemDark = true))
        assertFalse(V4ThemeMode.System.isDark(systemDark = false))
        V4ThemeMode.entries.forEach { assertEquals(it, V4ThemeMode.fromPersisted(it.persistedId)) }
    }

    @Test
    fun fontScale_fourTiersAroundPrototypeDefault15() {
        assertEquals(listOf(13, 15, 17, 19), V4FontScale.entries.map { it.messageSp })
        assertEquals(1f, V4FontScale.Standard.factor, 0f)
        assertEquals(13f / 15f, V4FontScale.Small.factor, 1e-6f)
        assertEquals(19f / 15f, V4FontScale.ExtraLarge.factor, 1e-6f)
        // 缩放计算保留一位小数
        assertEquals(15f, V4FontScale.Standard.scale(15f), 0f)
        assertEquals(19f, V4FontScale.ExtraLarge.scale(15f), 0f)
        assertEquals(15.2f, V4FontScale.Large.scale(13.4f), 0f)
        assertEquals(10.4f, V4FontScale.Small.scale(12f), 0f)
        V4FontScale.entries.forEach { assertEquals(it, V4FontScale.fromPersisted(it.persistedId)) }
    }

    @Test
    fun inMemoryStore_switchesAndNormalizes() = runBlocking {
        val store = InMemoryV4AppearanceStore()
        store.setV4Accent("green")
        store.setV4FontScale(V4FontScale.Large)
        store.setV4ThemeMode(V4ThemeMode.Dark)
        assertEquals(V4Appearance(V4ThemeMode.Dark, "green", V4FontScale.Large), store.v4Appearance.first())
        store.setV4Accent("bogus")
        assertEquals("telegram", store.current.accentId)
    }

    @Test
    fun dataStore_persistsAcrossInstancesAndRecoversFromBadValue() = runBlocking {
        // 用 OkioStorage（与正式环境同一序列化格式 PreferencesSerializer、同样落到真实文件）：JVM 单测里 android.jar
        // 桩的 `Build.VERSION.SDK_INT` 为 0，Android 版 FileStorage（`create` / `createWithPath` 都是它）会走 API < 26
        // 分支用 `File.renameTo` 覆盖目标文件，Windows 上目标已存在时 rename 必然失败（第二次写入就报
        // “Unable to rename … multiple instances”，与实例个数无关）；设备上 API 26+ 走 `Files.move`，
        // API 24/25 的 Linux rename 可覆盖，不受影响。OkioStorage 在 JVM 上用 `Files.move(ATOMIC_MOVE)`。
        val file = File(temp.root, "redcode_preferences.preferences_pb")
        val path = file.absolutePath.toPath()
        val scope1 = CoroutineScope(SupervisorJob() + Dispatchers.IO)
        val first = DataStoreUserPreferenceStore(PreferenceDataStoreFactory.create(storage = okioStorage(path), scope = scope1))
        assertEquals(V4Appearance.Default, first.v4Appearance.first())
        first.setV4Accent("indigo")
        first.setV4FontScale(V4FontScale.Small)
        first.setV4ThemeMode(V4ThemeMode.Light)
        scope1.coroutineContext[kotlinx.coroutines.Job]!!.cancelAndJoin()

        val scope2 = CoroutineScope(SupervisorJob() + Dispatchers.IO)
        assertTrue("第一个实例的数据已落盘", file.length() > 0)
        val second = DataStoreUserPreferenceStore(PreferenceDataStoreFactory.create(storage = okioStorage(path), scope = scope2))
        assertEquals(V4Appearance(V4ThemeMode.Light, "indigo", V4FontScale.Small), second.v4Appearance.first())
        second.setRawV4AccentForTesting("removed-accent")
        assertEquals("telegram", second.v4Appearance.first().accentId)
        second.setV4Accent("not-an-accent")
        assertEquals("telegram", second.v4Appearance.first().accentId)
        scope2.coroutineContext[kotlinx.coroutines.Job]!!.cancelAndJoin()
    }

    private fun okioStorage(path: okio.Path) =
        androidx.datastore.core.okio.OkioStorage(okio.FileSystem.SYSTEM, androidx.datastore.preferences.core.PreferencesSerializer) { path }
}
