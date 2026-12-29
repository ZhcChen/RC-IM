package com.redcode.im.androidapp.core.model

import com.redcode.im.androidapp.core.config.AppEdition
import com.redcode.im.androidapp.core.config.AppFeatureFlags
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class AppFeatureFlagsTest {
    @After
    fun tearDown() {
        AppEdition.debugOverride(null)
    }

    @Test
    fun normalEditionShowsLanguageSwitcherAndDefaultsToFollowSystem() {
        AppEdition.debugOverride(AppEdition.Normal)
        // v4 起正常版恢复语言入口；未保存偏好默认跟随系统（回落语言仍是西语），旧的中文偏好恢复为中文。
        assertTrue(AppFeatureFlags.languageSwitcherVisible)
        assertEquals(AppLanguage.Spanish, AppLanguage.Default)
        assertEquals(AppLanguage.FollowSystem, AppLanguage.fromPersisted(null))
        assertEquals(AppLanguage.SimplifiedChinese, AppLanguage.fromPersisted("zh-CN"))
        assertEquals(AppLanguage.TraditionalChinese, AppLanguage.fromPersisted("zh-TW"))
        assertEquals(AppLanguage.Japanese, AppLanguage.fromPersisted("ja"))
    }

    @Test
    fun spanishFixedEditionHidesLanguageSwitcher() {
        AppEdition.debugOverride(AppEdition.SpanishFixed)
        assertFalse(AppFeatureFlags.languageSwitcherVisible)
        assertEquals(AppLanguage.Spanish, AppLanguage.fromPersisted("ja"))
        assertEquals(AppLanguage.Spanish, AppLanguage.fromPersisted("zh-TW"))
        assertEquals(AppLanguage.Spanish, AppLanguage.fromPersisted(null))
    }
}
