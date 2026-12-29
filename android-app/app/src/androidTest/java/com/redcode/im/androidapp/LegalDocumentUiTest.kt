package com.redcode.im.androidapp

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.size
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.click
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.swipeUp
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.core.model.DocumentContent
import com.redcode.im.androidapp.core.model.SettingsDocumentKind
import com.redcode.im.androidapp.feature.auth.LegalDocumentScreen
import com.redcode.im.androidapp.feature.auth.legalDocumentText
import com.redcode.im.androidapp.feature.settings.SettingsDocumentUiState
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

class LegalDocumentUiTest {
    @get:Rule val composeRule = createComposeRule()

    @Test
    fun longDocumentRespectsInsetsScrollsAndReturns() {
        var returned = false
        val content = (1..80).joinToString("") { "<p>第${it}条：测试协议正文。</p>" }
        composeRule.setContent {
            TestAppTheme {
                Box(Modifier.size(360.dp, 600.dp).testTag("legal-test-host")) {
                    LegalDocumentScreen(
                        state = SettingsDocumentUiState(
                            kind = SettingsDocumentKind.UserAgreement,
                            document = DocumentContent("用户协议", content),
                        ),
                        onBack = { returned = true },
                        windowInsets = WindowInsets(top = 96, bottom = 48),
                    )
                }
            }
        }
        val bar = composeRule.onNodeWithTag("legal-document-app-bar").assertIsDisplayed().fetchSemanticsNode().boundsInRoot
        assertTrue("标题栏必须避开顶部安全区", bar.top >= 96f)
        repeat(20) {
            composeRule.onNodeWithTag("legal-document-body").performTouchInput { swipeUp() }
        }
        val body = composeRule.onNodeWithTag("legal-document-body").fetchSemanticsNode().boundsInRoot
        val host = composeRule.onNodeWithTag("legal-test-host").fetchSemanticsNode().boundsInRoot
        assertTrue("正文必须避开底部安全区", body.bottom <= host.bottom - 48f)
        val scroll = composeRule.onNodeWithTag("legal-document-body").fetchSemanticsNode().config[SemanticsProperties.VerticalScrollAxisRange]
        assertTrue("长文必须实际滚动到末尾", scroll.maxValue() > 0f && scroll.value() == scroll.maxValue())
        composeRule.onNodeWithTag("legal-document-back").assertIsDisplayed().performTouchInput { click() }
        composeRule.runOnIdle { assertTrue(returned) }
    }

    @Test
    fun errorDocumentKeepsBackButtonInsideSafeArea() {
        var retried = false
        composeRule.setContent {
            TestAppTheme {
                LegalDocumentScreen(
                    state = SettingsDocumentUiState(kind = SettingsDocumentKind.PrivacyPolicy, errorMessage = "加载失败"),
                    onBack = {},
                    onRetry = { retried = true },
                    windowInsets = WindowInsets(top = 96, bottom = 48),
                )
            }
        }
        composeRule.onNodeWithText("加载失败").assertIsDisplayed()
        val back = composeRule.onNodeWithTag("legal-document-back").assertIsDisplayed().fetchSemanticsNode().boundsInRoot
        assertTrue(back.top >= 96f)
        composeRule.onNodeWithTag("legal-document-retry").assertIsDisplayed().performTouchInput { click() }
        composeRule.runOnIdle { assertTrue(retried) }
    }

    @Test
    fun htmlHeadingsAndEmphasisRetainHierarchy() {
        val text = legalDocumentText("<h1>Terms</h1><p>Read <b>carefully</b> and <i>fully</i>.</p>")
        assertTrue(text.text.contains("Terms"))
        assertTrue(text.spanStyles.any { it.item.fontSize.value > 1f })
        assertTrue(text.spanStyles.any { it.item.fontWeight == androidx.compose.ui.text.font.FontWeight.Bold })
        assertTrue(text.spanStyles.any { it.item.fontStyle == androidx.compose.ui.text.font.FontStyle.Italic })
    }
}
