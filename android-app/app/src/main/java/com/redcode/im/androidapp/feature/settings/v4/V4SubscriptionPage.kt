package com.redcode.im.androidapp.feature.settings.v4

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.TextRange
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.OffsetMapping
import androidx.compose.ui.text.input.TextFieldValue
import androidx.compose.ui.text.input.TransformedText
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.data.entitlements.RedeemCodeFormat
import com.redcode.im.androidapp.data.entitlements.SubscribedPlan
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Button
import com.redcode.im.androidapp.ui.v4.V4ButtonSize
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4IconBlock
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4Theme
import java.time.Instant

// 023 FR-009（T005 Android）：设置 → 我的订阅。原型 `ui-v4/` 暂无此页，按设置子页骨架（分组卡片 + 输入卡片 + 主按钮）实现。

/**
 * “我的订阅”页：当前有效套餐（名称 + 到期时间或长期）与兑换码输入。
 * [plans] 来自 `GET /users/me/entitlements` 的 `plans`（权益仓库），兑换成功后由 [controller] 刷新。
 */
@Composable
internal fun V4SubscriptionPage(
    plans: List<SubscribedPlan>,
    controller: V4SubscriptionController,
    onBack: () -> Unit,
    now: () -> Instant = Instant::now,
) {
    val colors = V4Theme.colors
    val state by controller.state.collectAsState()
    val active = remember(plans) { V4SubscriptionText.activePlans(plans, now()) }
    val submit: () -> Unit = { controller.submit() }
    DisposableEffect(controller) { onDispose { controller.reset() } }

    V4StScaffold(title = appString(R.string.v4_023r_title), onBack = onBack, modifier = Modifier.testTag("settings-subscription-screen")) {
        V4Section(title = appString(R.string.v4_023r_current)) {
            if (active.isEmpty()) {
                V4ListRow(
                    label = appString(R.string.v4_023r_empty),
                    leading = { V4IconBlock(R.drawable.v4_ic_crown, V4IconTint.Gray) },
                    modifier = Modifier.testTag("subscription-empty"),
                )
            } else {
                active.forEachIndexed { index, plan ->
                    V4ListRow(
                        label = plan.name,
                        subtitle = V4SubscriptionText.planStatus(plan).text(),
                        leading = { V4IconBlock(R.drawable.v4_ic_crown, V4IconTint.Indigo) },
                        divider = index > 0,
                        modifier = Modifier.testTag("subscription-plan-${plan.code}"),
                    )
                }
            }
        }

        state.success?.let { result ->
            V4Section {
                Row(
                    Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 12.dp).testTag("subscription-redeem-success"),
                    horizontalArrangement = Arrangement.spacedBy(12.dp),
                    verticalAlignment = Alignment.Top,
                ) {
                    V4Icon(R.drawable.v4_ic_check_circle, contentDescription = null, size = 22.dp, tint = colors.success)
                    Column(Modifier.weight(1f)) {
                        Text(
                            appString(R.string.v4_023r_success_title),
                            style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                            color = colors.text,
                        )
                        Text(V4SubscriptionText.success(result).text(), style = V4Theme.typography.sm, color = colors.textSecondary)
                    }
                }
            }
        }

        V4Section(title = appString(R.string.v4_023r_redeem_section)) {
            V4RedeemCodeField(
                code = state.code,
                enabled = !state.submitting,
                onCodeChange = controller::onCodeChange,
                onDone = submit,
            )
        }
        val error = state.error
        Text(
            error?.let { V4SubscriptionText.error(it).text() } ?: appString(R.string.v4_023r_hint),
            style = V4Theme.typography.xs,
            color = if (error != null) colors.danger else colors.textSecondary,
            modifier =
                Modifier
                    .padding(start = 32.dp, end = 32.dp, top = 6.dp)
                    .then(if (error != null) Modifier.testTag("subscription-redeem-error") else Modifier.testTag("subscription-redeem-hint")),
        )
        V4Button(
            text = appString(if (state.submitting) R.string.v4_023r_redeeming else R.string.v4_023r_redeem_button),
            onClick = submit,
            enabled = state.canSubmit,
            size = V4ButtonSize.Large,
            modifier = Modifier.padding(horizontal = 16.dp, vertical = 16.dp).fillMaxWidth().testTag("subscription-redeem-submit"),
        )
    }
}

/**
 * 兑换码输入：输入框原样保留用户输入（不改写文本，避免重建输入状态导致快速输入丢字），显示时只把 ASCII 小写显示为大写
 * （[RedeemCodeUppercaseTransformation]，逐字符等长、光标不映射）；规范化（去空白与分隔符、全角转半角）在控制器里做，提交规范化后的码。
 * 外部清空（兑换成功）时同步。
 */
@Composable
private fun V4RedeemCodeField(
    code: String,
    enabled: Boolean,
    onCodeChange: (String) -> Unit,
    onDone: () -> Unit,
) {
    val colors = V4Theme.colors
    var field by remember { mutableStateOf(TextFieldValue(code, TextRange(code.length))) }
    // 只跟随外部清空（兑换成功 / 离开页面）。不能按每个 code 值回写：state 经调度才更新、比本地 field 慢一拍，
    // 快速连续输入时会用旧值覆盖刚输入的字符（丢字、光标跳到末尾）。
    LaunchedEffect(code) {
        if (code.isEmpty() && field.text.isNotEmpty()) field = TextFieldValue("")
    }
    Row(Modifier.fillMaxWidth().heightIn(min = 46.dp).padding(horizontal = 14.dp), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.weight(1f).padding(vertical = 12.dp)) {
            if (field.text.isEmpty()) {
                Text(appString(R.string.v4_023r_placeholder), style = V4Theme.typography.md, color = colors.textTertiary, maxLines = 1)
            }
            BasicTextField(
                value = field,
                onValueChange = { next ->
                    // 原样采用（含输入法组合区与选区）；只在超出上限时拒绝这次改动（原文 128 字符、规范化后 32 位，与服务端一致）
                    if (next.text.length <= RedeemCodeFormat.MAX_RAW_LENGTH &&
                        RedeemCodeFormat.normalize(next.text).length <= RedeemCodeFormat.MAX_LENGTH
                    ) {
                        field = next
                        onCodeChange(next.text)
                    }
                },
                enabled = enabled,
                singleLine = true,
                textStyle = V4Theme.typography.md.copy(color = colors.text, fontFamily = FontFamily.Monospace, letterSpacing = 0.5.sp),
                cursorBrush = SolidColor(colors.accent),
                visualTransformation = RedeemCodeUppercaseTransformation,
                keyboardOptions =
                    KeyboardOptions(
                        capitalization = KeyboardCapitalization.Characters,
                        autoCorrectEnabled = false,
                        keyboardType = KeyboardType.Ascii,
                        imeAction = ImeAction.Done,
                    ),
                keyboardActions = KeyboardActions(onDone = { onDone() }),
                modifier = Modifier.fillMaxWidth().testTag("subscription-redeem-input"),
            )
        }
    }
}

/** 显示时把 ASCII 小写显示为大写；逐字符等长，偏移不变。 */
internal object RedeemCodeUppercaseTransformation : VisualTransformation {
    override fun filter(text: AnnotatedString): TransformedText {
        val upper = buildString(text.length) { text.text.forEach { append(if (it in 'a'..'z') it.uppercaseChar() else it) } }
        return TransformedText(AnnotatedString(upper), OffsetMapping.Identity)
    }
}
