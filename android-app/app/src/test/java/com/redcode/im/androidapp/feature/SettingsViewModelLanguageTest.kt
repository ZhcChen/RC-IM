package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.data.settings.InMemorySettingsRepository
import com.redcode.im.androidapp.feature.settings.SettingsViewModel
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class SettingsViewModelLanguageTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun selectingLanguageUpdatesTheSharedPreference() =
        runTest {
            val preferences = InMemoryUserPreferenceStore()
            val viewModel = SettingsViewModel(InMemorySettingsRepository(), preferences)

            assertEquals(AppLanguage.Spanish, viewModel.appLanguage.first())

            viewModel.setAppLanguage(AppLanguage.Japanese)
            advanceUntilIdle()

            assertEquals(AppLanguage.Japanese, preferences.appLanguage.first())
        }
}
