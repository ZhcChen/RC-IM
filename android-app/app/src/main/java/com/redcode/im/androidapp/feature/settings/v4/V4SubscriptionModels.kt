package com.redcode.im.androidapp.feature.settings.v4

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.config.AppEdition
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.data.entitlements.RedeemCodeFormat
import com.redcode.im.androidapp.data.entitlements.RedeemCodeRemote
import com.redcode.im.androidapp.data.entitlements.RedeemError
import com.redcode.im.androidapp.data.entitlements.RedeemResult
import com.redcode.im.androidapp.data.entitlements.SubscribedPlan
import com.redcode.im.androidapp.ui.i18n.AppText
import java.time.Instant
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.launch
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update

// 023 FR-009 / FR-010（T005 Android）：设置 → 我的订阅（当前套餐 + 兑换码输入与兑换）。

/** “我的订阅”页状态。[code] 为规范化后的兑换码（显示时按 4 位分组）。 */
data class V4SubscriptionState(
    val code: String = "",
    val submitting: Boolean = false,
    val error: RedeemError? = null,
    val success: RedeemResult? = null,
) {
    val canSubmit: Boolean get() = code.isNotEmpty() && !submitting
}

/**
 * 兑换控制器（页面状态 + 兑换调用）。不依赖 Android ViewModel，便于 JVM 单测；
 * 成功后调用 [refreshEntitlements] 重新拉取 `GET /users/me/entitlements`（WS `entitlements_update` 也会到达）。
 */
class V4SubscriptionController(
    private val remote: RedeemCodeRemote?,
    scope: CoroutineScope? = null,
    /** 当前持久化的语言选择（读不到时返回 null，按需要切换处理）。 */
    private val currentLanguage: suspend () -> AppLanguage? = { null },
    /** 写入语言选择：走设置页同一条持久化路径（DataStore 变化即时刷新界面与 `X-App-Lang`）。null 表示不启用自动切换。 */
    private val applyLanguage: (suspend (AppLanguage) -> Unit)? = null,
    private val edition: () -> AppEdition = { AppEdition.current },
    private val refreshEntitlements: suspend () -> Unit,
) {
    private val mutable = MutableStateFlow(V4SubscriptionState())
    val state: StateFlow<V4SubscriptionState> = mutable.asStateFlow()

    /** 兑换在控制器自己的作用域里跑：离开页面不取消（服务端可能已提交，结果与权益刷新都要完成）。 */
    private val launcher: CoroutineScope by lazy { scope ?: CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate) }

    /** 页面点“兑换”。 */
    fun submit() {
        if (mutable.value.canSubmit) launcher.launch { redeem() }
    }

    /** 输入变化：自动规范化（去空格、去 `-`、转大写，截到上限）；修改输入时清除上一次的错误。 */
    fun onCodeChange(raw: String) {
        val normalized = RedeemCodeFormat.normalizeInput(raw)
        mutable.update { if (it.code == normalized) it else it.copy(code = normalized, error = null) }
    }

    suspend fun redeem() {
        val current = mutable.value
        if (current.submitting) return
        val code = RedeemCodeFormat.normalize(current.code)
        if (code.isEmpty()) {
            mutable.update { it.copy(error = RedeemError.InvalidFormat) }
            return
        }
        val remote =
            remote ?: run {
                mutable.update { it.copy(error = RedeemError.ServiceMissing) }
                return
            }
        mutable.update { it.copy(submitting = true, error = null, success = null) }
        try {
            val result = remote.redeem(code)
            mutable.update { it.copy(submitting = false, code = "", success = result) }
            runCatchingCancellable { switchToChineseIfZhCustomer(result) }.onFailure { if (it is CancellationException) throw it }
            // 权益刷新失败不影响兑换结果（服务端已提交；WS `entitlements_update` 会再推一次）。
            runCatchingCancellable { refreshEntitlements() }.onFailure { if (it is CancellationException) throw it }
        } catch (cancelled: CancellationException) {
            mutable.update { it.copy(submitting = false) }
            throw cancelled
        } catch (error: Throwable) {
            mutable.update { it.copy(submitting = false, error = RedeemError.from(error)) }
        }
    }

    /**
     * 兑换中文特供版套餐（[ZH_CUSTOMER_PLAN_CODE]）后自动把界面语言切到简体中文，覆盖之前手动选的语言。
     * 西语固定版（无语言入口）、其他套餐、已是简体中文时不动作。
     */
    private suspend fun switchToChineseIfZhCustomer(result: RedeemResult) {
        val apply = applyLanguage ?: return
        if (result.planCode != ZH_CUSTOMER_PLAN_CODE) return
        if (edition().fixedLanguage != null) return
        if (currentLanguage() == AppLanguage.SimplifiedChinese) return
        apply(AppLanguage.SimplifiedChinese)
    }

    fun dismissSuccess() {
        mutable.update { it.copy(success = null) }
    }

    /** 离开页面：清掉输入与上次结果（进行中的兑换不打断，结果仍会写回）。 */
    fun reset() {
        mutable.update { if (it.submitting) it else V4SubscriptionState() }
    }
}

/** 中文特供版套餐编码：兑换后自动切到简体中文。 */
const val ZH_CUSTOMER_PLAN_CODE = "zh_customer"

/** 页面文案：资源 ID + 参数（纯函数，便于单测）；界面里用 [text] 按当前界面语言解析，非 Composable 处用 [resolve]。 */
sealed interface V4SubText {
    data class Res(@param:androidx.annotation.StringRes val id: Int, val args: List<Any> = emptyList()) : V4SubText

    data class Plural(@param:androidx.annotation.PluralsRes val id: Int, val count: Int) : V4SubText

    fun resolve(): String =
        when (this) {
            is Res -> AppText.string(id, *args.toTypedArray())
            is Plural -> AppText.plural(id, count, count)
        }

    @androidx.compose.runtime.Composable
    fun text(): String =
        when (this) {
            is Res -> com.redcode.im.androidapp.ui.i18n.appString(id, *args.toTypedArray())
            is Plural -> com.redcode.im.androidapp.ui.i18n.appPlural(id, count, count)
        }
}

object V4SubscriptionText {
    private val dateTime = DateTimeFormatter.ofPattern("yyyy-MM-dd HH:mm")

    fun formatTime(at: Instant, zone: ZoneId = ZoneId.systemDefault()): String = at.atZone(zone).format(dateTime)

    /** 仍有效的套餐（缓存可能晚于到期时间，按 [now] 过滤）；长期在前，其余按到期时间升序。 */
    fun activePlans(plans: List<SubscribedPlan>, now: Instant): List<SubscribedPlan> =
        plans
            .filter { plan -> plan.expiresAt?.isAfter(now) ?: true }
            .sortedWith(compareBy<SubscribedPlan> { it.expiresAt != null }.thenBy { it.expiresAt })

    private fun res(id: Int, vararg args: Any): V4SubText = V4SubText.Res(id, args.toList())

    fun planStatus(plan: SubscribedPlan, zone: ZoneId = ZoneId.systemDefault()): V4SubText =
        plan.expiresAt?.let { res(R.string.v4_023r_expires, formatTime(it, zone)) } ?: res(R.string.v4_023r_permanent)

    fun success(result: RedeemResult, zone: ZoneId = ZoneId.systemDefault()): V4SubText {
        val name = result.planName ?: result.planCode.orEmpty()
        val expires = result.expiresAt
        return when {
            result.permanent || expires == null -> res(R.string.v4_023r_success_permanent, name)
            result.extended -> res(R.string.v4_023r_success_extended, name, formatTime(expires, zone))
            else -> res(R.string.v4_023r_success_until, name, formatTime(expires, zone))
        }
    }

    fun error(error: RedeemError, zone: ZoneId = ZoneId.systemDefault()): V4SubText =
        when (error) {
            RedeemError.NotFound -> res(R.string.v4_023r_err_not_found)
            is RedeemError.NotStarted ->
                error.startsAt?.let { res(R.string.v4_023r_err_not_started_at, formatTime(it, zone)) }
                    ?: res(R.string.v4_023r_err_not_started)
            RedeemError.AlreadyRedeemed -> res(R.string.v4_023r_err_already_redeemed)
            RedeemError.AlreadyPermanent -> res(R.string.v4_023r_err_already_permanent)
            RedeemError.PlanUnavailable -> res(R.string.v4_023r_err_plan_unavailable)
            RedeemError.Expired -> res(R.string.v4_023r_err_expired)
            RedeemError.Exhausted -> res(R.string.v4_023r_err_exhausted)
            RedeemError.Voided -> res(R.string.v4_023r_err_voided)
            is RedeemError.RateLimited -> rateLimited(error.retryAfterSeconds)
            RedeemError.InvalidFormat -> res(R.string.v4_023r_err_invalid)
            RedeemError.ServiceMissing -> res(R.string.v4_023r_err_service_missing)
            RedeemError.Network -> res(R.string.v4_023r_err_network)
            RedeemError.Server -> res(R.string.v4_023r_err_server)
            is RedeemError.Unknown -> res(R.string.v4_023r_err_unknown)
        }

    /** `Retry-After` 不足 1 分钟按秒显示，否则向上取整到分钟；缺失时只提示稍后再试。 */
    private fun rateLimited(seconds: Long?): V4SubText =
        when {
            seconds == null || seconds <= 0 -> res(R.string.v4_023r_err_rate_limited)
            seconds < 60 -> V4SubText.Plural(R.plurals.v4_023r_pl_retry_seconds, seconds.toInt())
            else -> V4SubText.Plural(R.plurals.v4_023r_pl_retry_minutes, ((seconds + 59) / 60).toInt())
        }
}
