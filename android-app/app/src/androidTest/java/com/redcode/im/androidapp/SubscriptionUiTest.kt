package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.assertTextContains
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTextInput
import com.redcode.im.androidapp.data.entitlements.AccountEntitlements
import com.redcode.im.androidapp.data.entitlements.Entitlements
import com.redcode.im.androidapp.data.entitlements.RedeemCodeRemote
import com.redcode.im.androidapp.data.entitlements.RedeemResult
import com.redcode.im.androidapp.data.entitlements.SubscribedPlan
import com.redcode.im.androidapp.feature.settings.v4.V4SubscriptionController
import com.redcode.im.androidapp.feature.settings.v4.V4SubscriptionPage
import com.redcode.im.androidapp.network.NetworkFailure
import java.io.IOException
import java.time.Instant
import java.time.temporal.ChronoUnit
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test

/**
 * 023 T005：设置 → 我的订阅（入口、空态、有套餐、兑换成功、各类失败提示）。
 * 用内存假远端驱动，不连任何服务端；`-e captureUiEvidence true` 时保存模拟器截图（L2 模拟器证据）。
 */
class SubscriptionUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @After
    fun tearDown() {
        AccountEntitlements.update(Entitlements.None)
    }

    private val plan = SubscribedPlan("zh_customer", "中文客户套餐", expiresAt = Instant.now().plus(30, ChronoUnit.DAYS))

    private val success =
        RedeemResult(
            rewardType = "subscription_plan",
            planCode = "zh_customer",
            planName = "中文客户套餐",
            durationDays = 30,
            expiresAt = Instant.now().plus(60, ChronoUnit.DAYS),
            permanent = false,
            extended = true,
        )

    private class FakeRemote(var answer: (String) -> RedeemResult) : RedeemCodeRemote {
        val codes = mutableListOf<String>()

        override suspend fun redeem(code: String): RedeemResult {
            codes += code
            return answer(code)
        }
    }

    private fun setPage(plans: List<SubscribedPlan>, controller: V4SubscriptionController) {
        composeRule.setContent {
            TestAppTheme { V4SubscriptionPage(plans = plans, controller = controller, onBack = {}) }
        }
    }

    @Test
    fun settingsRootShowsEntryAndOpensEmptyPage() {
        composeRule.setContent { V4SettingsTestHost(V4SettingsTestDeps()) }
        composeRule.onNodeWithTag("settings-subscription").performScrollTo().assertIsDisplayed()
        captureUiAlignmentEvidence("023-subscription-settings-entry")
        composeRule.onNodeWithTag("settings-subscription").performClick()
        composeRule.onNodeWithTag("settings-subscription-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("subscription-empty").assertIsDisplayed()
        composeRule.onNodeWithTag("subscription-redeem-submit").assertIsNotEnabled()
        captureUiAlignmentEvidence("023-subscription-empty")
    }

    @Test
    fun plansAreListedWithExpiryOrLifetime() {
        setPage(listOf(plan, SubscribedPlan("vip", "长期测试套餐", expiresAt = null)), V4SubscriptionController(FakeRemote { success }) {})
        composeRule.onNodeWithTag("subscription-plan-zh_customer").assertIsDisplayed()
        composeRule.onNodeWithTag("subscription-plan-vip").assertIsDisplayed()
        composeRule.onNodeWithText("长期有效", substring = true).assertIsDisplayed()
        captureUiAlignmentEvidence("023-subscription-plans")
    }

    @Test
    fun redeemSuccessShowsResultAndRefreshes() {
        var refreshed = 0
        val remote = FakeRemote { success }
        val controller = V4SubscriptionController(remote) { refreshed++ }
        setPage(listOf(plan), controller)
        composeRule.onNodeWithTag("subscription-redeem-input").performTextInput("abcd-efgh jkmn")
        composeRule.waitForIdle()
        assertEquals("ABCDEFGHJKMN", controller.state.value.code)
        captureUiAlignmentEvidence("023-subscription-input-grouped")
        composeRule.onNodeWithTag("subscription-redeem-submit").performClick()
        composeRule.waitUntil(5_000) { controller.state.value.success != null }
        composeRule.onNodeWithTag("subscription-redeem-success").assertIsDisplayed()
        composeRule.onNodeWithText("到期时间已顺延至", substring = true).assertIsDisplayed()
        assertEquals(listOf("ABCDEFGHJKMN"), remote.codes)
        assertEquals(1, refreshed)
        captureUiAlignmentEvidence("023-subscription-redeem-success")
    }

    private fun failureCase(name: String, expected: String, failure: () -> Throwable) {
        val controller = V4SubscriptionController(FakeRemote { throw failure() }) {}
        setPage(emptyList(), controller)
        composeRule.onNodeWithTag("subscription-redeem-input").performTextInput("WXYZ-2345-6789-ABCD")
        composeRule.onNodeWithTag("subscription-redeem-submit").performClick()
        composeRule.waitUntil(5_000) { controller.state.value.error != null }
        composeRule.onNodeWithTag("subscription-redeem-error").assertIsDisplayed().assertTextContains(expected, substring = true)
        captureUiAlignmentEvidence("023-subscription-error-$name")
    }

    @Test
    fun failureNotFound() = failureCase("not-found", "兑换码不存在") { NetworkFailure(statusCode = 404, message = "x", code = 40430) }

    @Test
    fun failureAlreadyRedeemed() = failureCase("already-redeemed", "你已兑换过该兑换码") { NetworkFailure(statusCode = 409, message = "x", code = 40931) }

    @Test
    fun failureExhausted() = failureCase("exhausted", "兑换次数已用完") { NetworkFailure(statusCode = 410, message = "x", code = 41032) }

    @Test
    fun failureRateLimited() =
        failureCase("rate-limited", "2 分钟后再试") {
            NetworkFailure(statusCode = 429, message = "x", code = 42901, responseHeaders = mapOf("retry-after" to "120"))
        }

    @Test
    fun failureServiceMissing() = failureCase("service-missing", "兑换功能暂未开放") { NetworkFailure(statusCode = 404, message = "HTTP 404") }

    @Test
    fun failureNetwork() = failureCase("network", "网络连接失败") { IOException("connection refused") }
}
