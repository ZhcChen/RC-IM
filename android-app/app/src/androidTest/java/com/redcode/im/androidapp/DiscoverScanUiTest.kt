package com.redcode.im.androidapp

import android.app.Activity
import android.app.Instrumentation.ActivityResult
import android.content.Intent
import androidx.test.espresso.intent.Intents
import androidx.test.espresso.intent.matcher.IntentMatchers.hasAction
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.ui.Modifier
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertTextEquals
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.data.qr.InMemoryQRRepository
import com.redcode.im.androidapp.data.qr.QRRepository
import com.redcode.im.androidapp.data.qr.QrSessionStatusInfo
import com.redcode.im.androidapp.feature.discover.QrLoginConfirmScreen
import com.redcode.im.androidapp.feature.discover.QrLoginConfirmViewModel
import com.redcode.im.androidapp.feature.discover.ScanScreen
import com.redcode.im.androidapp.feature.discover.ScanViewModel
import com.redcode.im.androidapp.feature.discover.ScanPhase
import com.redcode.im.androidapp.ui.i18n.AppLocalization
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.shell.V4PlusMenu
import com.redcode.im.androidapp.ui.v4.shell.V4PlusMenuAction
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

class DiscoverScanUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun cancelGalleryPreservesScanState() {
        val viewModel = ScanViewModel(InMemoryQRRepository())
        Intents.init()
        try {
            Intents.intending(hasAction(Intent.ACTION_GET_CONTENT))
                .respondWith(ActivityResult(Activity.RESULT_CANCELED, null))
            composeRule.setContent {
                RedCodeTheme { ScanScreen(viewModel, {}, {}) }
            }
            composeRule.waitForIdle()
            assertEquals(ScanPhase.Scanning, viewModel.uiState.value.phase)
            composeRule.onNodeWithTag("scan-gallery").performClick()
            composeRule.waitForIdle()
            Intents.intended(hasAction(Intent.ACTION_GET_CONTENT))
            assertEquals(ScanPhase.Scanning, viewModel.uiState.value.phase)
            composeRule.onNodeWithTag("scan-result").assertDoesNotExist()
        } finally {
            Intents.release()
        }
    }

    @Test
    fun plusMenuOpensScan() {
        // 原“发现”Tab 已取消（011 T026），扫一扫改由聊天页右上角“+”菜单进入。
        var action: V4PlusMenuAction? = null
        var dismissed = false
        composeRule.setContent {
            AppLocalization(AppLanguage.SimplifiedChinese) {
                V4Theme {
                    Box(Modifier.fillMaxSize()) {
                        V4PlusMenu(visible = true, onDismiss = { dismissed = true }, onAction = { action = it })
                    }
                }
            }
        }

        composeRule.onNodeWithTag("chat-list-menu-popup").assertIsDisplayed()
        composeRule.onNodeWithTag("chat-list-scan").performClick()
        composeRule.waitForIdle()

        assertEquals(V4PlusMenuAction.Scan, action)
        assertTrue(dismissed)
    }

    @Test
    fun plusMenuListsPrototypeEntriesInOrder() {
        // 文案按当前版本的生效语言解析（正常版没有中文，简体中文偏好落到西语），这里不写死某种语言。
        val expected = mutableMapOf<V4PlusMenuAction, String>()
        composeRule.setContent {
            AppLocalization(AppLanguage.SimplifiedChinese) {
                V4PlusMenuAction.entries.forEach { expected[it] = appString(it.labelRes) }
                V4Theme {
                    Box(Modifier.fillMaxSize()) {
                        V4PlusMenu(visible = true, onDismiss = {}, onAction = {})
                    }
                }
            }
        }

        // 原型 openPlus()：新建聊天 / 新建群组 / 添加好友 / 扫一扫
        assertEquals(
            listOf(V4PlusMenuAction.NewChat, V4PlusMenuAction.NewGroup, V4PlusMenuAction.AddFriend, V4PlusMenuAction.Scan),
            V4PlusMenuAction.entries.toList(),
        )
        val tops =
            V4PlusMenuAction.entries.map { action ->
                composeRule.onNodeWithTag(action.testTag)
                    .assertIsDisplayed()
                    .assertTextEquals(expected.getValue(action))
                    .fetchSemanticsNode().boundsInRoot.top
            }
        assertEquals(tops.sorted(), tops)
        assertEquals(4, tops.toSet().size)
        assertEquals(4, expected.values.toSet().size)
    }

    @Test
    fun scanRecognizedOpensQrConfirm() {
        val repository = InMemoryQRRepository()
        val session = runBlocking { repository.createSession() }
        val viewModel = ScanViewModel(repository)
        var openedQrId: String? = null

        composeRule.setContent {
            AppLocalization(AppLanguage.SimplifiedChinese) {
                RedCodeTheme {
                    ScanScreen(
                        viewModel = viewModel,
                        onBack = {},
                        onOpenQrConfirm = { openedQrId = it },
                    )
                }
            }
        }

        composeRule.onNodeWithTag("scan-screen").assertIsDisplayed()
        val viewport = composeRule.onNodeWithTag("scan-viewport").fetchSemanticsNode().boundsInRoot
        val frame = composeRule.onNodeWithTag("scan-frame", useUnmergedTree = true).fetchSemanticsNode().boundsInRoot
        assertEquals(viewport.width, viewport.height, 1f)
        assertEquals(frame.width, frame.height, 1f)
        assertEquals(viewport.width * 0.82f, frame.width, 1f)
        captureUiAlignmentEvidence("scan-square-fixture")
        viewModel.onDecodedText(session.qrId)
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("scan-open-confirm").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("scan-open-confirm").performClick()
        composeRule.waitForIdle()

        assertEquals(session.qrId, openedQrId)
    }

    @Test
    fun scanNotRecognizedAllowsRetry() {
        val viewModel = ScanViewModel(InMemoryQRRepository())
        composeRule.setContent {
            AppLocalization(AppLanguage.SimplifiedChinese) {
                RedCodeTheme {
                    ScanScreen(viewModel = viewModel, onBack = {}, onOpenQrConfirm = {})
                }
            }
        }

        viewModel.onDecodedText("https://example.com/not-a-qr")
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("scan-result").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("scan-result").assertIsDisplayed()
        composeRule.onNodeWithTag("scan-close-result").assertIsDisplayed()
        composeRule.onNodeWithText("重新扫描").assertIsDisplayed()
        composeRule.onNodeWithTag("scan-close-result").performClick()
        composeRule.waitForIdle()

        composeRule.onNodeWithTag("scan-result").assertDoesNotExist()
        composeRule.onNodeWithTag("scan-viewport").assertIsDisplayed()
    }

    @Test
    fun qrConfirmPendingConfirms() {
        val repository = InMemoryQRRepository()
        val session = runBlocking { repository.createSession() }
        val viewModel = QrLoginConfirmViewModel(repository, session.qrId)

        composeRule.setContent {
            AppLocalization(AppLanguage.SimplifiedChinese) {
                RedCodeTheme {
                    QrLoginConfirmScreen(viewModel = viewModel, onBack = {})
                }
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("qr-confirm-pending").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("qr-confirm-confirm").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("qr-confirm-success").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("已确认登录").assertIsDisplayed()
    }

    @Test
    fun qrConfirmPendingRejects() {
        val repository = InMemoryQRRepository()
        val session = runBlocking { repository.createSession() }
        val viewModel = QrLoginConfirmViewModel(repository, session.qrId)

        composeRule.setContent {
            AppLocalization(AppLanguage.SimplifiedChinese) {
                RedCodeTheme {
                    QrLoginConfirmScreen(viewModel = viewModel, onBack = {})
                }
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("qr-confirm-pending").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("qr-confirm-reject").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("qr-confirm-rejected").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("已拒绝登录").assertIsDisplayed()
    }

    @Test
    fun qrConfirmLoadErrorShowsRetry() {
        val viewModel =
            QrLoginConfirmViewModel(
                qrRepository = FailingStatusRepository("网络不可用"),
                qrId = "11111111-1111-4111-8111-111111111111",
            )

        composeRule.setContent {
            AppLocalization(AppLanguage.SimplifiedChinese) {
                RedCodeTheme {
                    QrLoginConfirmScreen(viewModel = viewModel, onBack = {})
                }
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("qr-confirm-error-state").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("qr-confirm-retry").assertIsDisplayed()
        composeRule.onNodeWithTag("qr-confirm-retry").performClick()
        composeRule.waitForIdle()
    }

    private class FailingStatusRepository(
        private val failureMessage: String,
    ) : QRRepository {
        override suspend fun createSession() = error("not used")

        override suspend fun sessionStatus(qrId: String): QrSessionStatusInfo =
            throw IllegalArgumentException(failureMessage)

        override suspend fun cancel(qrId: String) = Unit

        override suspend fun confirm(
            qrId: String,
            deviceName: String?,
            platform: String?,
        ) = Unit
    }
}
