package com.redcode.im.androidapp.data.preferences

import androidx.datastore.preferences.core.PreferenceDataStoreFactory
import com.redcode.im.androidapp.core.config.AppEdition
import com.redcode.im.androidapp.core.model.AppLanguage
import java.io.File
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import okio.Path.Companion.toPath
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

/** 011 FR-030：语言选择（含“跟随系统”）经 DataStore 持久化往返。OkioStorage 原因见 V4AppearanceTest。 */
class AppLanguagePreferenceStoreTest {
    @get:Rule
    val temp = TemporaryFolder()

    @After
    fun tearDown() {
        AppEdition.debugOverride(null)
    }

    @Test
    fun languageChoiceRoundTripsAcrossInstances() = runBlocking {
        AppEdition.debugOverride(AppEdition.Normal)
        val path = File(temp.root, "redcode_preferences.preferences_pb").absolutePath.toPath()

        val scope1 = CoroutineScope(SupervisorJob() + Dispatchers.IO)
        val first = DataStoreUserPreferenceStore(PreferenceDataStoreFactory.create(storage = storage(path), scope = scope1))
        // 从未选过：跟随系统。
        assertEquals(AppLanguage.FollowSystem, first.appLanguage.first())
        first.setAppLanguage(AppLanguage.TraditionalChinese)
        assertEquals(AppLanguage.TraditionalChinese, first.appLanguage.first())
        scope1.coroutineContext[Job]!!.cancelAndJoin()

        val scope2 = CoroutineScope(SupervisorJob() + Dispatchers.IO)
        val second = DataStoreUserPreferenceStore(PreferenceDataStoreFactory.create(storage = storage(path), scope = scope2))
        assertEquals(AppLanguage.TraditionalChinese, second.appLanguage.first())
        second.setAppLanguage(AppLanguage.FollowSystem)
        assertEquals(AppLanguage.FollowSystem, second.appLanguage.first())
        // 旧版本保存的简体中文恢复为简体中文；无法识别的值视为跟随系统。
        second.setRawAppLanguageForTesting("zh-CN")
        assertEquals(AppLanguage.SimplifiedChinese, second.appLanguage.first())
        second.setRawAppLanguageForTesting("pt-BR")
        assertEquals(AppLanguage.FollowSystem, second.appLanguage.first())
        scope2.coroutineContext[Job]!!.cancelAndJoin()
    }

    private fun storage(path: okio.Path) =
        androidx.datastore.core.okio.OkioStorage(okio.FileSystem.SYSTEM, androidx.datastore.preferences.core.PreferencesSerializer) { path }
}
