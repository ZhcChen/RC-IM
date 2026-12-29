package com.redcode.im.androidapp

import android.content.Context
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsSelected
import androidx.compose.ui.test.assertIsOn
import androidx.compose.ui.test.assertTextContains
import androidx.compose.ui.test.click
import androidx.compose.ui.test.isDialog
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTextReplacement
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.swipeUp
import androidx.test.platform.app.InstrumentationRegistry
import androidx.test.espresso.Espresso
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.core.model.DocumentContent
import com.redcode.im.androidapp.core.model.SettingsDocumentKind
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.data.preferences.UserPreferenceStore
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.settings.InMemorySettingsRepository
import com.redcode.im.androidapp.di.AppContainer
import java.util.UUID
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.runBlocking
import org.junit.After
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

class LegalDocumentNavigationUiTest {
    @get:Rule val composeRule = createComposeRule()
    private val context = InstrumentationRegistry.getInstrumentation().targetContext
    private val preferencesName = "legal-navigation-${UUID.randomUUID()}"

    @After
    fun removeOwnPreferences() {
        context.deleteSharedPreferences(preferencesName)
    }

    @Test
    fun mineAgreement_longDocumentTouchBack_preservesMineTab() {
        showApp(signedIn = true)
        openMineDocument("mine-user-agreement")
        composeRule.onNode(isDialog()).assertExists()
        repeat(4) {
            composeRule.onNodeWithTag("legal-document-body").performTouchInput { swipeUp() }
        }
        val scroll = composeRule.onNodeWithTag("legal-document-body").fetchSemanticsNode()
            .config[SemanticsProperties.VerticalScrollAxisRange]
        assertTrue("协议长文必须实际滚动", scroll.maxValue() > 0f && scroll.value() > 0f)
        touchBack()
        assertMineRetained()
    }

    @Test
    fun minePrivacy_fallbackDocumentTouchBack_preservesMineTab() {
        showApp(signedIn = true)
        openMineDocument("mine-privacy-policy")
        composeRule.onNode(isDialog()).assertExists()
        composeRule.onNodeWithText(PRIVACY_FALLBACK).assertIsDisplayed()
        touchBack()
        assertMineRetained()
    }

    @Test
    fun minePrivacy_systemBack_preservesMineTab() {
        showApp(signedIn = true)
        openMineDocument("mine-privacy-policy")
        composeRule.onNode(isDialog()).assertExists()
        Espresso.pressBack()
        waitForDocumentDismissed()
        assertMineRetained()
    }

    @Test
    fun loginDocuments_returnPreservesCredentialsAndConsent() {
        val auth = InMemoryAuthRepository()
        runBlocking {
            auth.register(ACCOUNT, PASSWORD)
            auth.logout()
        }
        showApp(signedIn = false, auth = auth)
        fill("account-input", ACCOUNT)
        fill("password-input", PASSWORD)
        Espresso.closeSoftKeyboard()
        touch("agreement-toggle")
        listOf("user-agreement-link", "privacy-policy-link").forEach { link ->
            touch(link)
            waitFor("legal-document-screen")
            touchBack()
            waitFor("login-screen")
            composeRule.onNodeWithTag("account-input").assertTextContains(ACCOUNT)
            composeRule.onNodeWithTag("agreement-toggle").assertIsOn()
        }
        touch("auth-submit")
        waitFor("chat-list")
        composeRule.onNodeWithTag("chat-list").assertIsDisplayed()
    }

    @Test
    fun registerDocuments_returnPreservesModeAndAllFields() {
        showApp(signedIn = false)
        touch("toggle-auth-mode")
        waitFor("register-screen")
        fill("account-input", ACCOUNT)
        fill("nickname-input", "协议导航测试")
        fill("password-input", PASSWORD)
        fill("password-confirmation-input", PASSWORD)
        Espresso.closeSoftKeyboard()
        touch("agreement-toggle")
        listOf("user-agreement-link", "privacy-policy-link").forEach { link ->
            touch(link)
            waitFor("legal-document-screen")
            touchBack()
            waitFor("register-screen")
            composeRule.onNodeWithTag("account-input").assertTextContains(ACCOUNT)
            composeRule.onNodeWithTag("nickname-input").assertTextContains("协议导航测试")
            composeRule.onNodeWithTag("agreement-toggle").assertIsOn()
        }
        // 成功注册证明返回后密码与确认密码仍匹配，不能只检查遮罩文本。
        touch("auth-submit")
        waitFor("chat-list")
        composeRule.onNodeWithTag("chat-list").assertIsDisplayed()
    }

    private fun showApp(signedIn: Boolean, auth: InMemoryAuthRepository = InMemoryAuthRepository()) {
        if (signedIn) runBlocking { auth.register(ACCOUNT, PASSWORD) }
        val container = AppContainer(
            environment = RedCodeEnvironment.localEmulator(),
            useRemoteAuth = false,
            authRepositoryOverride = auth,
            chatRepositoryOverride = InMemoryChatRepository(),
            contactsRepositoryOverride = InMemoryContactsRepository(),
            roomRepositoryOverride = InMemoryRoomRepository(),
            userPreferenceStore = FixturePreferenceStore(context, preferencesName),
            settingsRepository = InMemorySettingsRepository(
                documents = mapOf(
                    SettingsDocumentKind.UserAgreement to DocumentContent(
                        "用户协议", (1..80).joinToString("") { "<p>第${it}条：协议导航长文测试。</p>" },
                    ),
                    SettingsDocumentKind.PrivacyPolicy to DocumentContent("隐私政策", PRIVACY_FALLBACK),
                ),
            ),
        )
        composeRule.setContent { TestAppTheme { RedCodeApp(container) } }
        waitFor(if (signedIn) "chat-list" else "login-screen")
    }

    private fun openMineDocument(tag: String) {
        composeRule.onNodeWithText("我的").performTouchInput { click() }
        waitFor("mine-screen")
        touch(tag)
        waitFor("legal-document-screen")
    }

    private fun touchBack() {
        composeRule.onNodeWithTag("legal-document-back").assertIsDisplayed().performTouchInput { click() }
        waitForDocumentDismissed()
    }

    private fun waitForDocumentDismissed() {
        composeRule.waitUntil(5_000) {
            composeRule.onAllNodes(androidx.compose.ui.test.hasTestTag("legal-document-screen"))
                .fetchSemanticsNodes().isEmpty()
        }
    }

    private fun assertMineRetained() {
        composeRule.onNodeWithTag("mine-screen").assertIsDisplayed()
        composeRule.onNodeWithText("我的").assertIsSelected()
        composeRule.onNodeWithTag("mine-user-agreement").performScrollTo().assertIsDisplayed()
        composeRule.onNodeWithTag("mine-privacy-policy").performScrollTo().assertIsDisplayed()
    }

    private fun touch(tag: String) {
        composeRule.onNodeWithTag(tag).performScrollTo().performTouchInput { click() }
    }

    private fun fill(tag: String, value: String) {
        composeRule.onNodeWithTag(tag).performScrollTo().performTextReplacement(value)
    }

    private fun waitFor(tag: String) {
        composeRule.waitUntil(5_000) {
            runCatching { composeRule.onNodeWithTag(tag).assertIsDisplayed() }.isSuccess
        }
    }

    private class FixturePreferenceStore(context: Context, name: String) : UserPreferenceStore by InMemoryUserPreferenceStore() {
        private val preferences = context.getSharedPreferences(name, Context.MODE_PRIVATE)
        override val appLanguage = MutableStateFlow(AppLanguage.SimplifiedChinese)
        override val acceptedTerms = MutableStateFlow(false)

        override suspend fun setAppLanguage(language: AppLanguage) {
            preferences.edit().putString("language", language.languageTag).commit()
            appLanguage.value = language
        }

        override suspend fun setAcceptedTerms(accepted: Boolean) {
            preferences.edit().putBoolean("accepted_terms", accepted).commit()
            acceptedTerms.value = accepted
        }
    }

    companion object {
        private const val ACCOUNT = "legalfixture"
        private const val PASSWORD = "password1"
        private const val PRIVACY_FALLBACK = "隐私协议内容尚未配置。"
    }
}
