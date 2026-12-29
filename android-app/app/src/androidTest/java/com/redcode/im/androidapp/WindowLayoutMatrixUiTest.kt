package com.redcode.im.androidapp

import android.content.res.Configuration
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.width
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.click
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onAllNodesWithTag
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performSemanticsAction
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.text.TextLayoutResult
import androidx.compose.ui.test.swipeDown
import androidx.compose.ui.test.swipeUp
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.core.model.SettingsDocumentKind
import com.redcode.im.androidapp.ui.i18n.AppLocalization
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.data.settings.InMemorySettingsRepository
import com.redcode.im.androidapp.feature.auth.AuthScreen
import com.redcode.im.androidapp.feature.auth.AuthViewModel
import com.redcode.im.androidapp.feature.chat.ChatListScreen
import com.redcode.im.androidapp.feature.chat.ChatListViewModel
import com.redcode.im.androidapp.feature.settings.SettingsViewModel
import java.time.Instant
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.flowOf
import org.junit.Assert.assertTrue
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test

class WindowLayoutMatrixUiTest {
    @get:Rule val composeRule = createComposeRule()

    @Test
    fun allLanguagesAuthConsentFitsWindowMatrix() {
        val auth = AuthViewModel(InMemoryAuthRepository(), InMemoryUserPreferenceStore())
        var language by mutableStateOf(AppLanguage.English)
        var viewport by mutableStateOf(LayoutViewport(347, 1f))
        val documents = mutableListOf<SettingsDocumentKind>()
        composeRule.setContent {
            LayoutViewportFrame(viewport) {
                AppLocalization(language) { AuthScreen(auth, { documents += it }) }
            }
        }
        val viewports = listOf(347, 360, 411).flatMap { width ->
            listOf(LayoutViewport(width, 1f), LayoutViewport(width, 1.5f))
        }
        AppLanguage.selectable.forEach { currentLanguage ->
            viewports.forEach { current ->
                composeRule.runOnIdle { language = currentLanguage; viewport = current }
                repeat(2) { mode ->
                    val label = "$currentLanguage $current mode=$mode"
                    composeRule.onNodeWithTag("auth-heading").performScrollTo()
                    assertTextFits("标题 $label", textLayout("auth-heading"))
                    assertTextFits("说明 $label", textLayout("auth-description"))
                    composeRule.onNodeWithTag("auth-form-title").performScrollTo()
                    assertTextFits("表单标题 $label", textLayout("auth-form-title"))
                    val form = bounds("auth-form-surface")
                    val window = bounds("layout-window")
                    assertTrue("表单不超出窗口 $label", form.left >= window.left - 1f && form.right <= window.right + 1f)
                    composeRule.onNodeWithTag("privacy-policy-link").performScrollTo().assertIsDisplayed()
                    val agreement = bounds("user-agreement-link")
                    val privacy = bounds("privacy-policy-link")
                    listOf("user-agreement-link", "privacy-policy-link").forEach { tag ->
                        assertAtLeast48Dp("$tag $label", bounds(tag).height, systemDensity)
                        assertAtLeast48Dp("$tag $label", bounds(tag).width, systemDensity)
                        assertTextFits("$tag $label", textLayout("$tag-text"))
                    }
                    listOf("auth-consent-prefix", "auth-consent-suffix").forEach { tag ->
                        if (composeRule.onAllNodesWithTag(tag).fetchSemanticsNodes().isNotEmpty()) {
                            composeRule.onNodeWithTag(tag).performScrollTo()
                            assertTextFits("$tag $label", textLayout(tag))
                        }
                    }
                    val height = bounds("auth-consent-content").height / systemDensity
                    println("AUTH_CONSENT $label heightDp=$height")
                    if (current.fontScale == 1f && currentLanguage in setOf(AppLanguage.English, AppLanguage.SimplifiedChinese, AppLanguage.Japanese)) {
                        assertTrue("默认整句应单行 $label height=$height", height <= 48.6f)
                        assertEquals("两个协议链接同排 $label", agreement.top, privacy.top, 1f)
                    }
                    composeRule.onNodeWithTag("toggle-auth-mode").performScrollTo()
                    listOf("auth-mode-description", "auth-mode-action-text").forEach { tag ->
                        assertTextFits("$tag $label", textLayout(tag))
                        val item = composeRule.onNodeWithTag(tag, useUnmergedTree = true).fetchSemanticsNode().boundsInRoot
                        val window = bounds("layout-window")
                        assertTrue("底部入口不超出窗口 $tag $label", item.left >= window.left - 1f && item.right <= window.right + 1f)
                    }
                    assertAtLeast48Dp("切换入口 $label", bounds("toggle-auth-mode").height, systemDensity)
                    assertEquals("入口文字不竖排 $label", 1, textLayout("auth-mode-action-text").lineCount)
                    if (current.widthDp == 347 && (current.fontScale == 1f || mode == 0)) {
                        composeRule.onNodeWithTag("auth-heading").performScrollTo()
                        captureUiAlignmentEvidence("auth-all-${currentLanguage.name}-$mode-${current.fontScale}")
                    }
                    composeRule.onNodeWithTag("user-agreement-link").performScrollTo().performClick()
                    composeRule.onNodeWithTag("privacy-policy-link").performScrollTo().performClick()
                    composeRule.onNodeWithTag("toggle-auth-mode").performScrollTo().performClick()
                }
            }
        }
        composeRule.runOnIdle { assertEquals(AppLanguage.selectable.size * viewports.size * 4, documents.size) }
    }

    @Test
    fun englishAuthTypographyAndConsentFitWindowMatrix() {
        val auth = AuthViewModel(InMemoryAuthRepository(), InMemoryUserPreferenceStore())
        auth.onAccountNameChange("layout-fixture")
        auth.onPasswordChange("FixturePassword7")
        var viewport by mutableStateOf(LayoutViewport(347, 1f))
        val documents = mutableListOf<SettingsDocumentKind>()
        composeRule.setContent {
            LayoutViewportFrame(viewport) {
                AppLocalization(AppLanguage.English) {
                    AuthScreen(auth, { documents += it })
                }
            }
        }
        layoutViewports.forEach { current ->
            composeRule.runOnIdle { viewport = current }
            repeat(2) { mode ->
                composeRule.onNodeWithTag("auth-heading").performScrollTo()
                val title = textLayout("auth-heading")
                val description = textLayout("auth-description")
                assertTextFits("英文标题 $current", title)
                assertTextFits("英文说明 $current", description)
                if (current.fontScale == 1f) {
                    assertEquals("默认字体英文标题应单行 $current", 1, title.lineCount)
                    assertTrue("默认字体英文说明至多两行 $current", description.lineCount <= 2)
                }
                assertTrue("说明应在标题之后", bounds("auth-description").top >= bounds("auth-heading").bottom)
                assertTrue("Hero应完整容纳说明", bounds("auth-description").bottom <= bounds("auth-hero").bottom)
                listOf("account-input", "password-input").forEach { tag ->
                    composeRule.onNodeWithTag(tag).performScrollTo().assertIsDisplayed()
                    val height = bounds(tag).height / systemDensity
                    val inputLayout = textLayout(tag)
                    assertTextFits("输入正文 $tag $current", inputLayout)
                    assertTrue("输入正文应容纳于背景 $tag $current", inputLayout.size.height <= bounds(tag).height)
                    assertAtLeast48Dp("输入框 $tag $current", bounds(tag).height, systemDensity)
                    if (current.fontScale == 1f) {
                        assertEquals("表单应实际采用离散高度 $tag $current", if (current.widthDp < 360) 48f else 56f, height, 0.6f)
                    }
                }
                if (mode == 0 && current.widthDp == 347 && current.fontScale == 1.5f) {
                    captureUiAlignmentEvidence("auth-form-english-347-large-font")
                }
                if (mode == 0 && current.widthDp == 347 && current.fontScale == 1f) {
                    assertEquals("窄屏Hero采用紧凑档", 248f, bounds("auth-hero").height / systemDensity, 0.6f)
                    composeRule.onNodeWithTag("auth-heading").performScrollTo()
                    captureUiAlignmentEvidence("auth-compact-english-347")
                }
                composeRule.onNodeWithTag("privacy-policy-link").performScrollTo().assertIsDisplayed()
                val agreement = bounds("user-agreement-link")
                val privacy = bounds("privacy-policy-link")
                assertAtLeast48Dp("用户协议链接", agreement.height, systemDensity)
                assertAtLeast48Dp("隐私协议链接", privacy.height, systemDensity)
                if (current.fontScale == 1f) {
                    assertEquals("两链接应在同一行 $current content=${bounds("auth-consent-content")} prefix=${bounds("auth-consent-prefix")} agreement=$agreement privacy=$privacy", agreement.top, privacy.top, 1f)
                    assertTrue("默认字号整句协议应单行 $current", bounds("auth-consent-content").height / systemDensity <= 48.6f)
                    val prefix = bounds("auth-consent-prefix")
                    assertTrue("协议说明应与链接同排 $current", prefix.top >= agreement.top && prefix.bottom <= agreement.bottom)
                }
                composeRule.onNodeWithTag("user-agreement-link").performClick()
                composeRule.onNodeWithTag("privacy-policy-link").performClick()
                composeRule.onNodeWithTag("toggle-auth-mode").performScrollTo().performClick()
            }
        }
        composeRule.runOnIdle {
            assertEquals(layoutViewports.size * 4, documents.size)
            assertEquals(setOf(SettingsDocumentKind.UserAgreement, SettingsDocumentKind.PrivacyPolicy), documents.toSet())
        }
    }

    private fun textLayout(tag: String): TextLayoutResult {
        val results = mutableListOf<TextLayoutResult>()
        composeRule.onNodeWithTag(tag, useUnmergedTree = true).performSemanticsAction(SemanticsActions.GetTextLayoutResult) { it(results) }
        return results.single()
    }

    private fun assertTextFits(label: String, result: TextLayoutResult) {
        assertTrue("$label 高度不能裁切", !result.didOverflowHeight)
        // Text layout rounds its pixel size; fractional glyph bounds can exceed it by less than 1px.
        (0 until result.lineCount).forEach { line ->
            assertTrue("$label 行宽不能溢出", result.getLineRight(line) <= result.size.width + 1f)
            assertTrue("$label 不能省略", !result.isLineEllipsized(line))
        }
        assertEquals("$label 全文应参与排版", result.layoutInput.text.length, result.getLineEnd(result.lineCount - 1))
    }

    @Test
    fun loginAndRegistrationFitWindowMatrix() {
        val preferences = InMemoryUserPreferenceStore()
        val authViewModel = AuthViewModel(InMemoryAuthRepository(), preferences)
        var viewport by mutableStateOf(LayoutViewport(448, 1f))
        val metrics = mutableListOf<String>()

        composeRule.setContent {
            LayoutViewportFrame(viewport) {
                AuthScreen(viewModel = authViewModel, onOpenDocument = {})
            }
        }

        layoutViewports.forEach { current ->
            composeRule.runOnIdle { viewport = current }
            composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
            composeRule.onNodeWithTag("auth-language-button").performScrollTo().assertIsDisplayed()
            val languageButton = bounds("auth-language-button")
            assertWithinWindow("登录语言入口", bounds("layout-window"), languageButton)
            assertTrue("语言入口至少48dp高", languageButton.height / systemDensity >= 47.5f)
            composeRule.onNodeWithTag("account-input").performScrollTo().assertIsDisplayed()

            val window = bounds("layout-window")
            assertEquals(current.widthDp.toFloat(), window.width / systemDensity, 0.6f)
            val hero = bounds("auth-hero")
            val account = bounds("account-input")
            val density = systemDensity
            val heroRatio = hero.height / window.width
            val accountWidthRatio = account.width / window.width
            assertTrue("登录账号字段须保留可用输入宽度", account.width / density >= 240f)
            assertWithinWindow("登录 Hero", window, hero)
            assertWithinWindow("登录账号字段", window, account)

            composeRule.onNodeWithTag("agreement-toggle").performScrollTo().assertIsDisplayed()
            if (current.fontScale == 1f) {
                assertTrue("中文默认字号整句协议应单行 $current", bounds("auth-consent-content").height / systemDensity <= 48.6f)
            }
            val checkbox = bounds("agreement-toggle")
            assertAtLeast48Dp("协议 checkbox", checkbox.width, density)
            assertAtLeast48Dp("协议 checkbox", checkbox.height, density)
            val acceptedBefore = authViewModel.uiState.value.hasAcceptedTerms
            composeRule.onNodeWithTag("agreement-toggle").performTouchInput {
                click(Offset(1f, checkbox.height - 1f))
            }
            composeRule.waitUntil(5_000) { authViewModel.uiState.value.hasAcceptedTerms != acceptedBefore }

            composeRule.onNodeWithTag("auth-submit").performScrollTo().assertIsDisplayed()
            val loginSubmit = bounds("auth-submit")
            assertAtLeast48Dp("登录提交按钮", loginSubmit.height, density)
            assertWithinWindow("登录提交按钮", window, loginSubmit)
            composeRule.onNodeWithTag("toggle-auth-mode").performScrollTo().assertIsDisplayed()
            val loginModeToggle = bounds("toggle-auth-mode")
            assertAtLeast48Dp("登录模式切换", loginModeToggle.height, density)
            assertWithinWindow("登录模式切换", window, loginModeToggle)
            composeRule.onNodeWithTag("toggle-auth-mode").performTouchInput {
                click(Offset(loginModeToggle.width / 2f, 1f))
            }
            composeRule.onNodeWithTag("register-screen").assertIsDisplayed()

            composeRule.onNodeWithTag("nickname-input").performScrollTo().assertIsDisplayed()
            composeRule.onNodeWithTag("password-confirmation-input").performScrollTo().assertIsDisplayed()
            composeRule.onNodeWithTag("auth-submit").performScrollTo().assertIsDisplayed()
            val registerSubmit = bounds("auth-submit")
            assertAtLeast48Dp("注册提交按钮", registerSubmit.height, density)
            assertWithinWindow("注册提交按钮", window, registerSubmit)
            composeRule.onNodeWithTag("toggle-auth-mode").performScrollTo().assertIsDisplayed()
            val registerModeToggle = bounds("toggle-auth-mode")
            assertAtLeast48Dp("注册模式切换", registerModeToggle.height, density)
            assertWithinWindow("注册模式切换", window, registerModeToggle)
            composeRule.onNodeWithTag("toggle-auth-mode").performTouchInput {
                click(Offset(registerModeToggle.width / 2f, 1f))
            }
            composeRule.onNodeWithTag("login-screen").assertIsDisplayed()

            metrics +=
                "WINDOW_LAYOUT|page=auth|window=${current.widthDp}x${window.height / density}dp|density=$density|fontScale=${current.fontScale}|" +
                    "hero=${hero.height / density}dp,ratio=$heroRatio|account=${account.width / density}dp,ratio=$accountWidthRatio"
        }
        metrics.forEach(::println)
    }

    @Test
    fun chatListRowsScrollAndStayWithinWindowMatrix() {
        val summaries =
            (1..12).map { index ->
                ChatSummary(
                    roomId = "layout-$index",
                    title = if (index == 1) "跨窗口尺寸回归用长会话标题用于检查单行裁切" else "布局会话 $index",
                    roomType = ChatRoomType.Direct,
                    lastMessagePreview = "用于检查窄屏会话摘要是否保持单行显示和边界",
                    friendUserId = "friend-$index",
                    unreadCount = if (index == 1) 23 else 0,
                    updatedAt = Instant.parse("2026-10-01T00:00:00Z").plusSeconds(index.toLong()),
                )
            }
        val repository =
            object : ChatRepository by InMemoryChatRepository() {
                override val chats: Flow<List<ChatSummary>> = flowOf(summaries)
            }
        val viewModel = ChatListViewModel(repository)
        var viewport by mutableStateOf(LayoutViewport(448, 1f))
        var openedRoom: String? = null
        var scanClicks = 0
        val metrics = mutableListOf<String>()

        composeRule.setContent {
            LayoutViewportFrame(viewport) {
                ChatListScreen(
                    viewModel = viewModel,
                    currentUserId = "layout-user",
                    accessToken = "layout-token",
                    avatarCacheRepository = null,
                    onOpenChat = { openedRoom = it.roomId },
                    onOpenScan = { scanClicks += 1 },
                    active = false,
                )
            }
        }
        composeRule.waitUntil(15_000) {
            runCatching { composeRule.onNodeWithTag("chat-row-layout-1").assertExists() }.isSuccess
        }

        layoutViewports.forEach { current ->
            composeRule.runOnIdle { viewport = current }
            composeRule.onNodeWithTag("chat-list-viewport").assertIsDisplayed()
            val listNode = composeRule.onNodeWithTag("chat-list-viewport")
            repeat(8) {
                listNode.performTouchInput { swipeDown() }
            }
            composeRule.waitForIdle()

            val window = bounds("layout-window")
            assertEquals(current.widthDp.toFloat(), window.width / systemDensity, 0.6f)
            val list = bounds("chat-list-viewport")
            val row = bounds("chat-row-layout-1")
            val density = systemDensity
            val rowWidthRatio = row.width / window.width
            val rowHeightRatio = row.height / window.width
            assertTrue("聊天行须保留布局档位的基础dp高度", row.height / density >= if (current.widthDp < 360) 64f else 76f)
            assertWithinWindow("聊天列表滚动区", window, list)
            assertWithinWindow("聊天首行", list, row)
            assertAtLeast48Dp("聊天列表行触控区", row.height, density)
            val unread = bounds("unread-badge-layout-1")
            assertWithinWindow("未读徽标", row, unread)

            // ui-v3 24-2301：左侧菜单按钮 + 胶囊搜索；扫码/建群/添加好友收进菜单（24-2675）。
            val menu = bounds("chat-list-menu")
            assertAtLeast48Dp("菜单 IconButton", menu.width, density)
            assertAtLeast48Dp("菜单 IconButton", menu.height, density)
            val search = bounds("chat-search")
            assertWithinWindow("菜单入口", window, menu)
            assertWithinWindow("搜索入口", window, search)
            assertAtLeast48Dp("搜索入口", search.height, density)
            assertTrue("搜索与菜单按钮不得重叠", menu.right <= search.left)
            composeRule.onNodeWithTag("chat-list-menu").performClick()
            composeRule.waitForIdle()
            val scan = bounds("chat-list-scan")
            assertAtLeast48Dp("扫描菜单项", scan.height, density)
            assertWithinWindow("扫描菜单项", window, scan)
            composeRule.onNodeWithTag("chat-list-scan").performTouchInput {
                click(Offset(scan.width / 2f, scan.height / 2f))
            }
            composeRule.runOnIdle { assertTrue("扫描按钮边缘应可点击", scanClicks > 0) }

            var lastRow = bounds("chat-row-layout-12")
            var scrolls = 0
            while (lastRow.height <= 0f && scrolls < 8) {
                listNode.performTouchInput { swipeUp() }
                composeRule.waitForIdle()
                lastRow = bounds("chat-row-layout-12")
                scrolls += 1
            }
            assertTrue("聊天列表滑动后应显示末行", lastRow.height > 0f)
            assertWithinWindow("聊天末行滚动后", list, lastRow)
            composeRule.onNodeWithTag("chat-row-layout-12").performTouchInput {
                click(Offset(lastRow.width - 1f, lastRow.height / 2f))
            }
            composeRule.runOnIdle { assertTrue("聊天行边缘应可点击", openedRoom == "layout-12") }

            metrics +=
                "WINDOW_LAYOUT|page=chat-list|window=${current.widthDp}x${window.height / density}dp|density=$density|fontScale=${current.fontScale}|" +
                    "row=${row.width / density}x${row.height / density}dp,ratio=${rowWidthRatio}x$rowHeightRatio|" +
                    "list=${list.width / density}x${list.height / density}dp"
        }
        metrics.forEach(::println)
    }

    // 011 T031：v3 `SettingsScreen` 已删除，改测 v4 设置栈；通知开关在“通知与声音”子页，“聊天设置”入口改为“数据与存储”。
    @Test
    fun settingsRowsAndActionsRemainReachableInWindowMatrix() {
        val preferences = InMemoryUserPreferenceStore()
        val settings = createSettingsDeps(preferences)
        var viewport by mutableStateOf(LayoutViewport(448, 1f))
        val metrics = mutableListOf<String>()

        composeRule.setContent {
            LayoutViewportFrame(viewport) {
                V4SettingsTestHost(settings, withTheme = false)
            }
        }

        layoutViewports.forEachIndexed { index, current ->
            composeRule.runOnIdle { viewport = current }
            composeRule.onNodeWithTag("settings-screen").assertIsDisplayed()
            composeRule.onNodeWithTag("settings-account").performScrollTo()

            val window = bounds("layout-window")
            assertEquals(current.widthDp.toFloat(), window.width / systemDensity, 0.6f)
            val list = bounds("settings-list")
            val account = bounds("settings-account")
            val density = systemDensity
            val accountWidthRatio = account.width / window.width
            assertTrue("设置账号行须保留可用宽度", account.width / density >= 240f)
            assertWithinWindow("设置滚动区", window, list)
            assertWithinWindow("设置账号行", list, account)
            assertAtLeast48Dp("设置账号普通 clickable", account.height, density)

            composeRule.onNodeWithTag("logout").performScrollTo()
            val logout = bounds("logout")
            assertWithinWindow("设置退出操作", list, logout)
            assertAtLeast48Dp("设置退出操作", logout.height, density)

            composeRule.onNodeWithTag("settings-notifications").performScrollTo().performClick()
            composeRule.waitForIdle()
            composeRule.onNodeWithTag("toggle-notification-mentions").performScrollTo()
            val notifications = bounds("settings-notifications-screen")
            val switch = bounds("toggle-notification-mentions")
            assertWithinWindow("设置通知开关", notifications, switch)
            assertAtLeast48Dp("设置通知开关行", switch.height, density)
            // v4 整行可点切换（不再有 v3 开关外扩热区），点行边缘切换后再点恢复。
            val previous = preferences.notifications.value.mentions
            composeRule.onNodeWithTag("toggle-notification-mentions").performTouchInput {
                click(Offset(width - 1f, height / 2f))
            }
            composeRule.waitUntil(5_000) { preferences.notifications.value.mentions != previous }
            composeRule.onNodeWithTag("toggle-notification-mentions").performClick()
            composeRule.waitUntil(5_000) { preferences.notifications.value.mentions == previous }
            composeRule.onNodeWithTag("settings-v4-back").performClick()
            composeRule.waitForIdle()

            if (index == layoutViewports.lastIndex) {
                composeRule.onNodeWithTag("settings-data").performScrollTo()
                val data = bounds("settings-data")
                assertAtLeast48Dp("设置数据与存储普通 clickable", data.height, density)
                composeRule.onNodeWithTag("settings-data").performTouchInput {
                    click(Offset(width - 1f, height - 1f))
                }
                composeRule.onNodeWithTag("settings-data-screen").assertIsDisplayed()
            }

            metrics +=
                "WINDOW_LAYOUT|page=settings|window=${current.widthDp}x${window.height / density}dp|density=$density|fontScale=${current.fontScale}|" +
                    "account=${account.width / density}x${account.height / density}dp,ratio=$accountWidthRatio|" +
                    "list=${list.width / density}x${list.height / density}dp|logout=${logout.width / density}x${logout.height / density}dp"
        }
        metrics.forEach(::println)
    }

    private fun assertAtLeast48Dp(label: String, pixels: Float, density: Float) {
        assertTrue("$label 小于48dp：${pixels / density}dp", pixels / density >= 48f)
    }

    private fun assertWithinWindow(label: String, viewport: Rect, child: Rect) {
        assertTrue("$label 超出左/右边界：$child not in $viewport", child.left >= viewport.left - 1f && child.right <= viewport.right + 1f)
        assertTrue("$label 超出上/下边界：$child not in $viewport", child.top >= viewport.top - 1f && child.bottom <= viewport.bottom + 1f)
    }

    private fun bounds(tag: String): Rect =
        composeRule.onNodeWithTag(tag, useUnmergedTree = true).fetchSemanticsNode().boundsInRoot

    private fun createSettingsDeps(preferences: InMemoryUserPreferenceStore) =
        V4SettingsTestDeps(
            settings = SettingsViewModel(InMemorySettingsRepository(), preferences),
            chat = com.redcode.im.androidapp.feature.settings.ChatSettingsViewModel(preferences, { 0L }, {}),
        )
}

private data class LayoutViewport(val widthDp: Int, val fontScale: Float) {
    val heightDp: Int get() = widthDp * 2
}

private val layoutViewports =
    listOf(
        LayoutViewport(448, 1f),
        LayoutViewport(347, 1f),
        LayoutViewport(411, 1f),
        LayoutViewport(360, 1f),
        LayoutViewport(393, 1f),
        LayoutViewport(448, 1.5f),
        LayoutViewport(347, 1.5f),
        LayoutViewport(411, 1.5f),
        LayoutViewport(360, 1.5f),
        LayoutViewport(393, 1.5f),
    )

@Composable
private fun LayoutViewportFrame(viewport: LayoutViewport, content: @Composable () -> Unit) {
    val currentConfiguration = LocalConfiguration.current
    val configuration = remember(currentConfiguration, viewport) {
        Configuration(currentConfiguration).apply {
            screenWidthDp = viewport.widthDp
            fontScale = viewport.fontScale
        }
    }
    val density = remember(viewport.fontScale) {
        Density(2f, viewport.fontScale)
    }
    CompositionLocalProvider(
        LocalDensity provides density,
        LocalConfiguration provides configuration,
    ) {
        TestAppTheme {
            Box(Modifier.width(viewport.widthDp.dp).height(viewport.heightDp.dp).testTag("layout-window")) {
                content()
            }
        }
    }
}

private val systemDensity: Float
    get() = 2f
