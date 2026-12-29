package com.redcode.im.androidapp.feature.settings.v4

import com.redcode.im.androidapp.core.config.AppEdition
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.data.entitlements.RedeemCodeRemote
import com.redcode.im.androidapp.data.entitlements.RedeemResult
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Test

// 兑换中文特供版套餐（zh_customer）后自动切简体中文。
class V4SubscriptionLanguageSwitchTest {
    private fun result(planCode: String?) =
        RedeemResult("subscription_plan", planCode, null, 30, null, true, false)

    private class Remote(val answer: () -> RedeemResult) : RedeemCodeRemote {
        override suspend fun redeem(code: String): RedeemResult = answer()
    }

    private class Env(
        var language: AppLanguage,
        val edition: AppEdition = AppEdition.Normal,
        answer: () -> RedeemResult,
    ) {
        val applied = mutableListOf<AppLanguage>()
        val controller =
            V4SubscriptionController(
                remote = Remote(answer),
                currentLanguage = { language },
                applyLanguage = { applied += it; language = it },
                edition = { edition },
            ) {}
    }

    private suspend fun redeem(env: Env) {
        env.controller.onCodeChange("ABCDEFGH")
        env.controller.redeem()
    }

    @Test
    fun zhCustomer_overridesManuallyChosenLanguage() =
        runTest {
            val env = Env(AppLanguage.Japanese) { result("zh_customer") }
            redeem(env)
            assertEquals(listOf(AppLanguage.SimplifiedChinese), env.applied)
        }

    @Test
    fun zhCustomer_switchesFromFollowSystem() =
        runTest {
            val env = Env(AppLanguage.FollowSystem) { result("zh_customer") }
            redeem(env)
            assertEquals(listOf(AppLanguage.SimplifiedChinese), env.applied)
        }

    @Test
    fun zhCustomer_alreadySimplifiedChinese_doesNothing() =
        runTest {
            val env = Env(AppLanguage.SimplifiedChinese) { result("zh_customer") }
            redeem(env)
            assertEquals(emptyList<AppLanguage>(), env.applied)
        }

    @Test
    fun otherPlanOrNoPlan_doesNotSwitch() =
        runTest {
            for (code in listOf("vip", "zh_customer_x", null)) {
                val env = Env(AppLanguage.English) { result(code) }
                redeem(env)
                assertEquals("plan=$code", emptyList<AppLanguage>(), env.applied)
            }
        }

    @Test
    fun failure_doesNotSwitch() =
        runTest {
            val env = Env(AppLanguage.English) { throw NetworkFailure(statusCode = 404, message = "x", code = 40430) }
            redeem(env)
            assertEquals(emptyList<AppLanguage>(), env.applied)
        }

    @Test
    fun spanishFixedEdition_doesNotSwitch() =
        runTest {
            val env = Env(AppLanguage.Spanish, AppEdition.SpanishFixed) { result("zh_customer") }
            redeem(env)
            assertEquals(emptyList<AppLanguage>(), env.applied)
        }

    @Test
    fun applyFailure_doesNotBreakRedeemResult() =
        runTest {
            val controller =
                V4SubscriptionController(
                    remote = Remote { result("zh_customer") },
                    currentLanguage = { AppLanguage.English },
                    applyLanguage = { error("disk full") },
                    edition = { AppEdition.Normal },
                ) {}
            controller.onCodeChange("ABCDEFGH")
            controller.redeem()
            assertEquals("zh_customer", controller.state.value.success?.planCode)
        }
}
