package com.redcode.im.androidapp

import androidx.compose.runtime.getValue
import androidx.compose.runtime.collectAsState
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assert
import androidx.compose.ui.test.assertIsFocused
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.performImeAction
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.assertIsSelected
import androidx.compose.ui.test.assertTextContains
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTextInput
import androidx.test.espresso.Espresso.pressBack
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.feature.auth.AuthMode
import com.redcode.im.androidapp.feature.auth.AuthScreen
import com.redcode.im.androidapp.feature.auth.AuthViewModel
import com.redcode.im.androidapp.ui.i18n.AppLocalization
import com.redcode.im.androidapp.ui.theme.RedCodeTheme
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

class AuthLanguageUiTest {
    @get:Rule val composeRule = createComposeRule()

    @Test
    fun switchingLanguagePreservesLoginAndRegistrationAndDismissDoesNotChangeSelection() {
        val preferences = InMemoryUserPreferenceStore(initialAppLanguage = AppLanguage.SimplifiedChinese)
        val viewModel = AuthViewModel(InMemoryAuthRepository(), preferences)
        composeRule.setContent {
            val language by preferences.appLanguage.collectAsState(AppLanguage.SimplifiedChinese)
            RedCodeTheme {
                AppLocalization(language) {
                    AuthScreen(viewModel, {}, onSelectLanguage = {
                        runBlocking { preferences.setAppLanguage(it) }
                    })
                }
            }
        }
        composeRule.onNodeWithTag("account-input").performScrollTo().performTextInput("language-fixture")
        composeRule.onNodeWithTag("account-input").performImeAction()
        composeRule.onNodeWithTag("password-input").assertIsFocused()
        composeRule.onNodeWithTag("password-input").performScrollTo().performTextInput("FixturePassword7")
        val passwordSemantics = SemanticsMatcher.keyIsDefined(SemanticsProperties.Password)
        composeRule.onNodeWithTag("password-input").assert(passwordSemantics)
        composeRule.onNodeWithTag("password-input").performImeAction()
        composeRule.waitUntil { viewModel.uiState.value.errorMessage != null }
        composeRule.onNodeWithText("显示").performScrollTo().performClick()
        composeRule.onNodeWithText("隐藏").assertIsDisplayed()
        composeRule.onNodeWithTag("password-input").assertTextContains("FixturePassword7")
        composeRule.onNodeWithText("隐藏").performScrollTo().performClick()
        composeRule.onNodeWithTag("password-input").assert(passwordSemantics)
        composeRule.onNodeWithText("显示").performScrollTo().performClick()
        composeRule.onNodeWithTag("agreement-toggle").performScrollTo().performClick()
        openPicker()
        composeRule.onNodeWithTag("auth-language-SimplifiedChinese").assertIsSelected()
        AppLanguage.selectable.forEach { option ->
            composeRule.onNodeWithTag("auth-language-${option.name}").performScrollTo().assertTextContains(option.nativeName)
        }
        composeRule.onNodeWithTag("auth-language-English").performScrollTo().performClick()
        composeRule.onNodeWithTag("auth-language-sheet").assertDoesNotExist()
        composeRule.onNodeWithTag("auth-language-button").assertTextContains("English")
        captureUiAlignmentEvidence("auth-language-login")
        composeRule.onNodeWithTag("password-input").performScrollTo().assertTextContains("FixturePassword7")
        composeRule.onNodeWithText("Hide").assertIsDisplayed()
        composeRule.runOnIdle {
            assertEquals("language-fixture", viewModel.uiState.value.accountName)
            assertEquals("FixturePassword7", viewModel.uiState.value.password)
            assertTrue(viewModel.uiState.value.hasAcceptedTerms)
        }
        openPicker()
        pressBack()
        composeRule.onNodeWithTag("auth-language-sheet").assertDoesNotExist()
        composeRule.onNodeWithTag("auth-language-button").assertTextContains("English")
        composeRule.onNodeWithTag("toggle-auth-mode").performScrollTo().performClick()
        composeRule.onNodeWithTag("nickname-input").performScrollTo().performTextInput("Language Tester")
        composeRule.onNodeWithTag("password-confirmation-input").performScrollTo().performTextInput("Confirmation8")
        openPicker()
        captureUiAlignmentEvidence("auth-language-sheet")
        composeRule.onNodeWithTag("auth-language-Japanese").performScrollTo().performClick()
        composeRule.onNodeWithTag("auth-language-button").assertTextContains("日本語")
        composeRule.runOnIdle {
            assertEquals(AuthMode.Register, viewModel.uiState.value.mode)
            assertEquals("Language Tester", viewModel.uiState.value.nickname)
            assertEquals("Confirmation8", viewModel.uiState.value.passwordConfirmation)
        }
        captureUiAlignmentEvidence("auth-language-register")
    }

    private fun openPicker() {
        composeRule.onNodeWithTag("auth-language-button").performScrollTo().performClick()
        composeRule.onNodeWithTag("auth-language-sheet").assertIsDisplayed()
    }
}
