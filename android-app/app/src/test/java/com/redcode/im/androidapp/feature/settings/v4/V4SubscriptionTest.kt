package com.redcode.im.androidapp.feature.settings.v4

import com.redcode.im.androidapp.data.entitlements.RedeemCodeRemote
import com.redcode.im.androidapp.data.entitlements.RedeemError
import com.redcode.im.androidapp.data.entitlements.RedeemResult
import com.redcode.im.androidapp.data.entitlements.SubscribedPlan
import com.redcode.im.androidapp.network.NetworkFailure
import java.io.IOException
import java.time.Instant
import java.time.ZoneOffset
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

// 023 T005：“我的订阅”控制器状态与文案（单测里 AppText 解析简体中文资源）。
@OptIn(ExperimentalCoroutinesApi::class)
class V4SubscriptionTest {
    private val result =
        RedeemResult(
            rewardType = "subscription_plan",
            planCode = "zh_customer",
            planName = "中文客户套餐",
            durationDays = 30,
            expiresAt = Instant.parse("2027-01-06T08:00:00Z"),
            permanent = false,
            extended = false,
        )

    private class FakeRemote(var answer: suspend (String) -> RedeemResult) : RedeemCodeRemote {
        val codes = mutableListOf<String>()

        override suspend fun redeem(code: String): RedeemResult {
            codes += code
            return answer(code)
        }
    }

    @Test
    fun input_isNormalizedAndClearsError() =
        runTest {
            val remote = FakeRemote { throw NetworkFailure(statusCode = 404, message = "x", code = 40430) }
            val controller = V4SubscriptionController(remote) {}
            controller.onCodeChange(" abcd-efgh ")
            assertEquals("ABCDEFGH", controller.state.value.code)
            assertTrue(controller.state.value.canSubmit)
            controller.redeem()
            assertEquals(RedeemError.NotFound, controller.state.value.error)
            assertEquals("ABCDEFGH", controller.state.value.code) // 失败保留输入，便于修改
            controller.onCodeChange("abcd-efgh-j")
            assertNull(controller.state.value.error)
        }

    @Test
    fun empty_isRejectedWithoutCallingServer() =
        runTest {
            val remote = FakeRemote { result }
            val controller = V4SubscriptionController(remote) {}
            assertFalse(controller.state.value.canSubmit)
            controller.redeem()
            assertEquals(RedeemError.InvalidFormat, controller.state.value.error)
            assertTrue(remote.codes.isEmpty())
        }

    @Test
    fun success_clearsInputStoresResultAndRefreshesEntitlements() =
        runTest {
            var refreshed = 0
            val remote = FakeRemote { result }
            val controller = V4SubscriptionController(remote) { refreshed++ }
            controller.onCodeChange("abcd efgh jkmn pqrs")
            controller.redeem()
            assertEquals(listOf("ABCDEFGHJKMNPQRS"), remote.codes)
            assertEquals(result, controller.state.value.success)
            assertEquals("", controller.state.value.code)
            assertFalse(controller.state.value.submitting)
            assertEquals(1, refreshed)
            controller.reset()
            assertNull(controller.state.value.success)
        }

    @Test
    fun success_survivesEntitlementRefreshFailure() =
        runTest {
            val controller = V4SubscriptionController(FakeRemote { result }) { throw IOException("offline") }
            controller.onCodeChange("ABCD")
            controller.redeem()
            assertEquals(result, controller.state.value.success)
            assertNull(controller.state.value.error)
        }

    @Test
    fun submitting_blocksDuplicateSubmit() =
        runTest(UnconfinedTestDispatcher()) {
            val gate = CompletableDeferred<RedeemResult>()
            val remote = FakeRemote { gate.await() }
            val controller = V4SubscriptionController(remote) {}
            controller.onCodeChange("ABCD")
            val job = launch { controller.redeem() }
            assertTrue(controller.state.value.submitting)
            assertFalse(controller.state.value.canSubmit)
            controller.redeem() // 进行中：忽略
            controller.reset() // 进行中：不清空
            assertTrue(controller.state.value.submitting)
            gate.complete(result)
            job.join()
            assertEquals(1, remote.codes.size)
            assertEquals(result, controller.state.value.success)
        }

    /** 页面点兑换后立刻离开（DisposableEffect → reset）：兑换在控制器作用域里继续，结果写回、输入清空、权益刷新。 */
    @Test
    fun submit_survivesLeavingPage() =
        runTest(UnconfinedTestDispatcher()) {
            val gate = CompletableDeferred<RedeemResult>()
            val remote = FakeRemote { gate.await() }
            var refreshed = 0
            val controller = V4SubscriptionController(remote, scope = backgroundScope) { refreshed++ }
            controller.onCodeChange("ABCD")
            controller.submit()
            assertTrue(controller.state.value.submitting)
            controller.reset() // 页面销毁
            gate.complete(result)
            testScheduler.advanceUntilIdle()
            assertEquals(listOf("ABCD"), remote.codes)
            assertEquals(result, controller.state.value.success)
            assertEquals("", controller.state.value.code)
            assertEquals(1, refreshed)
        }

    @Test
    fun noRemote_reportsServiceMissing() =
        runTest {
            val controller = V4SubscriptionController(remote = null) {}
            controller.onCodeChange("ABCD")
            controller.redeem()
            assertEquals(RedeemError.ServiceMissing, controller.state.value.error)
        }

    @Test
    fun network_and_rateLimit_errorsAreMapped() =
        runTest {
            val remote = FakeRemote { throw IOException("reset") }
            val controller = V4SubscriptionController(remote) {}
            controller.onCodeChange("ABCD")
            controller.redeem()
            assertEquals(RedeemError.Network, controller.state.value.error)
            remote.answer = { throw NetworkFailure(statusCode = 429, message = "x", code = 42901, responseHeaders = mapOf("retry-after" to "90")) }
            controller.redeem()
            assertEquals(RedeemError.RateLimited(90), controller.state.value.error)
        }

    // region 文案

    private val utc = ZoneOffset.UTC

    @Test
    fun text_errorMessagesAreDistinctAndLocalized() {
        val errors =
            listOf(
                RedeemError.NotFound,
                RedeemError.NotStarted(null),
                RedeemError.AlreadyRedeemed,
                RedeemError.AlreadyPermanent,
                RedeemError.PlanUnavailable,
                RedeemError.Expired,
                RedeemError.Exhausted,
                RedeemError.Voided,
                RedeemError.RateLimited(null),
                RedeemError.InvalidFormat,
                RedeemError.ServiceMissing,
                RedeemError.Network,
                RedeemError.Server,
                RedeemError.Unknown(500, null),
            )
        val texts = errors.map { V4SubscriptionText.error(it, utc).resolve() }
        assertEquals(texts.size, texts.toSet().size)
        assertEquals("兑换码不存在，请检查后重试。", texts[0])
        assertEquals("兑换功能暂未开放，请稍后再试。", V4SubscriptionText.error(RedeemError.ServiceMissing, utc).resolve())
        assertEquals(
            "该兑换码将于 2027-02-01 08:00 开始可兑换。",
            V4SubscriptionText.error(RedeemError.NotStarted(Instant.parse("2027-02-01T08:00:00Z")), utc).resolve(),
        )
    }

    @Test
    fun text_rateLimitUsesRetryAfter() {
        assertEquals("尝试次数过多，请 30 秒后再试。", V4SubscriptionText.error(RedeemError.RateLimited(30), utc).resolve())
        assertEquals("尝试次数过多，请 2 分钟后再试。", V4SubscriptionText.error(RedeemError.RateLimited(61), utc).resolve())
        assertEquals("尝试次数过多，请稍后再试。", V4SubscriptionText.error(RedeemError.RateLimited(null), utc).resolve())
    }

    @Test
    fun text_successVariants() {
        assertEquals("已获得“中文客户套餐”，有效期至 2027-01-06 08:00。", V4SubscriptionText.success(result, utc).resolve())
        assertEquals("已获得“中文客户套餐”，到期时间已顺延至 2027-01-06 08:00。", V4SubscriptionText.success(result.copy(extended = true), utc).resolve())
        assertEquals("已获得“中文客户套餐”，长期有效。", V4SubscriptionText.success(result.copy(permanent = true, expiresAt = null, durationDays = null), utc).resolve())
    }

    @Test
    fun plans_filterExpiredAndSortPermanentFirst() {
        val now = Instant.parse("2026-12-07T00:00:00Z")
        val plans =
            listOf(
                SubscribedPlan("b", "B", expiresAt = Instant.parse("2027-03-01T00:00:00Z")),
                SubscribedPlan("old", "Old", expiresAt = Instant.parse("2026-12-01T00:00:00Z")),
                SubscribedPlan("a", "A", expiresAt = Instant.parse("2027-01-01T00:00:00Z")),
                SubscribedPlan("p", "P", expiresAt = null),
            )
        assertEquals(listOf("p", "a", "b"), V4SubscriptionText.activePlans(plans, now).map { it.code })
        assertEquals("到期时间：2027-01-01 00:00", V4SubscriptionText.planStatus(plans[2], utc).resolve())
        assertEquals("长期有效", V4SubscriptionText.planStatus(plans[3], utc).resolve())
    }

    @Test
    fun settingsEntry_subscriptionSitsInFirstGroupLikeIos() {
        val sections = V4SettingsEntry.visibleSections(com.redcode.im.androidapp.core.config.AppEdition.Normal, foldersSupported = true)
        assertEquals(listOf(V4SettingsEntry.Favorites, V4SettingsEntry.Devices, V4SettingsEntry.Subscription), sections.first())
        assertEquals(listOf(V4SettingsEntry.AccountSecurity), sections.first { V4SettingsEntry.AccountSecurity in it })
        assertEquals("settings-subscription", V4SettingsEntry.Subscription.testTag)
    }

    // endregion
}
