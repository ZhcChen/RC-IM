package com.redcode.im.androidapp

import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertTextEquals
import androidx.compose.ui.test.click
import androidx.compose.ui.test.junit4.createAndroidComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.performTouchInput
import com.redcode.im.androidapp.data.auth.AuthRepository
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.feature.settings.v4.V4PasswordPage
import com.redcode.im.androidapp.feature.settings.PasswordViewModel
import com.redcode.im.androidapp.ui.theme.RedCodeTheme
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

class PasswordLayoutUiTest {
    @get:Rule val composeRule = createAndroidComposeRule<ComponentActivity>()

    @Test
    fun submitRemainsTouchableWithRealKeyboardAndFailurePreservesInputs() {
        composeRule.activityRule.scenario.onActivity { activity ->
            activity.window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
        }
        val requests = mutableListOf<Pair<String, String>>()
        val failure = "Password update temporarily unavailable"
        val repository = object : AuthRepository by InMemoryAuthRepository() {
            override suspend fun changePassword(currentPassword: String, newPassword: String) {
                requests += currentPassword to newPassword
                throw IllegalStateException(failure)
            }
        }
        val viewModel = PasswordViewModel(repository)
        composeRule.setContent {
            RedCodeTheme {
                V4PasswordPage(viewModel = viewModel, onBack = {})
            }
        }

        val current = "CurrentPassword7"
        val replacement = "ReplacementPassword8"
        fillField("password-current", current)
        fillField("password-new", replacement)
        fillField("password-confirmation", replacement)

        val submit = composeRule.onNodeWithTag("password-submit")
        submit.performScrollTo().assertIsDisplayed()
        val submitBottomInWindow = submit.fetchSemanticsNode().boundsInWindow.bottom
        composeRule.runOnIdle {
            assertTrue("A real IME must remain visible before submitting", nativeImeVisible())
            val decor = composeRule.activity.window.decorView
            val frame = android.graphics.Rect().also(decor::getWindowVisibleDisplayFrame)
            val location = IntArray(2).also(decor::getLocationOnScreen)
            assertTrue("Submit must be above the real keyboard", submitBottomInWindow + location[1] <= frame.bottom)
            assertTrue(viewModel.uiState.value.canSubmit)
        }
        captureUiAlignmentEvidence("password-keyboard-fixture")
        submit.performTouchInput { click() }
        composeRule.waitUntil(timeoutMillis = 5_000) { viewModel.uiState.value.errorMessage == failure }

        composeRule.onNodeWithTag("password-error").performScrollTo().assertIsDisplayed().assertTextEquals(failure)
        composeRule.runOnIdle {
            assertTrue("The test must not dismiss the keyboard to expose the result", nativeImeVisible())
            assertEquals(listOf(current to replacement), requests)
            val state = viewModel.uiState.value
            assertEquals(current, state.currentPassword)
            assertEquals(replacement, state.newPassword)
            assertEquals(replacement, state.confirmation)
            assertFalse(state.isSubmitting)
            assertFalse(state.isSuccess)
        }
    }

    private fun fillField(tag: String, value: String) {
        val field = composeRule.onNodeWithTag(tag)
        field.performScrollTo().assertIsDisplayed().performTouchInput { click() }
        // The non-edge-to-edge host can consume IME insets before Compose receives them.
        composeRule.waitUntil(timeoutMillis = 10_000) { nativeImeVisible() }
        field.performTextInput(value)
    }

    private fun nativeImeVisible(): Boolean {
        val insets = ViewCompat.getRootWindowInsets(composeRule.activity.window.decorView) ?: return false
        val type = WindowInsetsCompat.Type.ime()
        return insets.isVisible(type) && insets.getInsets(type).bottom > 0
    }
}
