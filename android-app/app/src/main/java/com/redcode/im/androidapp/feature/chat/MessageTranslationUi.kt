package com.redcode.im.androidapp.feature.chat

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.data.translation.TranslationFailureKind
import com.redcode.im.androidapp.data.translation.TranslationLanguage
import com.redcode.im.androidapp.data.translation.defaultTranslationTarget
import com.redcode.im.androidapp.data.translation.guessTranslationLanguage
import com.redcode.im.androidapp.feature.chat.v4.V4BubblePalette
import com.redcode.im.androidapp.feature.chat.v4.V4ChatConfirm
import com.redcode.im.androidapp.feature.chat.v4.v4BubblePalette
import com.redcode.im.androidapp.feature.chat.v4.v4TranslationLanguageLabel
import com.redcode.im.androidapp.feature.chat.v4.v4TranslationLanguageOptions
import com.redcode.im.androidapp.feature.chat.v4.v4TranslationPairValid
import com.redcode.im.androidapp.feature.chat.v4.v4TranslationTargetOptions
import com.redcode.im.androidapp.ui.i18n.LocalAppLanguage
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Button
import com.redcode.im.androidapp.ui.v4.V4ButtonKind
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4OverlayHost
import com.redcode.im.androidapp.ui.v4.V4Sheet
import com.redcode.im.androidapp.ui.v4.V4Theme

private fun translationLanguageLabelRes(language: TranslationLanguage): Int = v4TranslationLanguageLabel(language)

internal fun translationFailureRes(kind: TranslationFailureKind): Int =
    when (kind) {
        TranslationFailureKind.Disabled -> R.string.translation_error_disabled
        TranslationFailureKind.RateLimited -> R.string.translation_error_rate_limited
        TranslationFailureKind.InvalidRequest -> R.string.translation_error_invalid
        TranslationFailureKind.TextTooLong -> R.string.translation_error_too_long
        TranslationFailureKind.E2eeDisabled -> R.string.translation_error_e2ee
        TranslationFailureKind.Upstream -> R.string.translation_error_upstream
        TranslationFailureKind.Network -> R.string.translation_error_network
        TranslationFailureKind.Timeout -> R.string.translation_error_timeout
        TranslationFailureKind.SignedOut -> R.string.translation_error_signed_out
        TranslationFailureKind.Unknown -> R.string.translation_error_unknown
    }

/** 气泡内、原文下方的译文块（原型 `.tr`：虚线分隔 + 主色“译文”标签 + 次要色译文）：翻译中、译文、失败可重试，可收起。 */
@Composable
internal fun MessageTranslationBlock(
    message: ChatMessage,
    uiState: ChatDetailUiState,
    viewModel: ChatDetailViewModel,
    isSelf: Boolean,
    /** v4 气泡配色；为 null 时按 [isSelf] 取气泡配色。 */
    v4: V4BubblePalette? = null,
) {
    // 读 uiState 才会在译文状态变化时重组；原文被编辑后译文视为过期。
    val item = uiState.translation.items[message.id]?.takeIf { it.original == message.translatableText() } ?: return
    val palette = v4 ?: v4BubblePalette(V4Theme.colors, isSelf)
    val primary = palette.text
    val secondary = palette.secondaryText
    Column(modifier = Modifier.padding(top = 5.dp).testTag("translation-block-${message.id}")) {
        val dash = secondary.copy(alpha = 0.55f)
        androidx.compose.foundation.Canvas(Modifier.fillMaxWidth().height(1.dp)) {
            drawLine(
                color = dash,
                start = androidx.compose.ui.geometry.Offset(0f, size.height / 2f),
                end = androidx.compose.ui.geometry.Offset(size.width, size.height / 2f),
                strokeWidth = 1.dp.toPx(),
                pathEffect = androidx.compose.ui.graphics.PathEffect.dashPathEffect(floatArrayOf(4.dp.toPx(), 3.dp.toPx())),
            )
        }
        Spacer(Modifier.height(5.dp))
        Row(modifier = Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            V4Icon(
                R.drawable.v4_ic_translate,
                contentDescription = null,
                size = 13.dp,
                tint = palette.accent,
                modifier = Modifier.padding(end = 2.dp),
            )
            Text(
                text = appString(R.string.translation_result_label, appString(translationLanguageLabelRes(item.target))),
                fontSize = 11.sp,
                color = palette.accent,
                fontWeight = FontWeight.Medium,
                modifier = Modifier.weight(1f),
            )
            if (item.phase == TranslationPhase.Success) {
                Text(
                    text = appString(if (item.collapsed) R.string.translation_expand else R.string.translation_collapse),
                    fontSize = 12.sp,
                    color = secondary,
                    modifier =
                        Modifier
                            .clickable { viewModel.toggleTranslationCollapsed(message.id) }
                            .padding(start = 12.dp)
                            .testTag("translation-toggle-${message.id}"),
                )
            }
        }
        when (item.phase) {
            TranslationPhase.Loading ->
                Text(appString(R.string.translation_in_progress), fontSize = 13.sp, color = secondary)
            TranslationPhase.Success ->
                if (!item.collapsed) {
                    Text(
                        text = item.text.orEmpty(),
                        fontSize = 13.sp,
                        lineHeight = 18.sp,
                        color = secondary,
                        modifier = Modifier.padding(top = 2.dp).testTag("translation-text-${message.id}"),
                    )
                }
            TranslationPhase.Failed -> {
                val failure = item.failure ?: TranslationFailureKind.Unknown
                Text(appString(translationFailureRes(failure)), fontSize = 13.sp, color = secondary)
                // 服务端未启用或加密模式下重试没有意义，只在可能恢复的失败上给重试。
                if (failure != TranslationFailureKind.Disabled && failure != TranslationFailureKind.E2eeDisabled) {
                    Text(
                        text = appString(R.string.retry),
                        fontSize = 13.sp,
                        color = primary,
                        fontWeight = FontWeight.SemiBold,
                        modifier =
                            Modifier
                                .padding(top = 4.dp)
                                .clickable { viewModel.retryTranslation(message.id) }
                                .testTag("translation-retry-${message.id}"),
                    )
                }
            }
        }
    }
}

/**
 * 选择原文语言与目标语言（v4 底部弹层，原型无对应设计）：标题、“原文语言” / “译为”两组胶囊、相同语言提示、
 * 取消 / 翻译两个按钮。默认原文按文字识别，目标跟随界面语言。放在全屏浮层里，盖住输入栏。
 */
@Composable
internal fun TranslationPairDialog(
    message: ChatMessage,
    onConfirm: (TranslationLanguage, TranslationLanguage) -> Unit,
    onDismiss: () -> Unit,
) {
    val uiLanguageTag = LocalAppLanguage.current.languageTag
    val entitlementsNow by com.redcode.im.androidapp.data.entitlements.AccountEntitlements.flow.collectAsStateWithLifecycle()
    val guessedSource = remember(message.id) { guessTranslationLanguage(message.translatableText()) }
    var source by remember(message.id) { mutableStateOf(guessedSource) }
    var target by remember(message.id) {
        mutableStateOf(defaultTranslationTarget(uiLanguageTag, guessedSource, entitlementsNow.translationZh))
    }
    // 弹层打开期间权益被撤销：已选的中文不再可选，回落为界面语言对应的默认目标。
    val effectiveTarget =
        if (target in TranslationLanguage.targetOptions(entitlementsNow)) {
            target
        } else {
            defaultTranslationTarget(uiLanguageTag, source, entitlementsNow.translationZh)
        }
    val valid = v4TranslationPairValid(source, effectiveTarget)
    val colors = V4Theme.colors
    V4OverlayHost(onDismissed = onDismiss) { visible, dismiss ->
        V4Sheet(visible = visible, onDismiss = dismiss, title = appString(R.string.translation_dialog_title), modifier = Modifier.testTag("translation-pair-dialog")) {
            Column(Modifier.fillMaxWidth().padding(horizontal = 16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text(appString(R.string.translation_source_label).uppercase(), style = V4Theme.typography.sectionTitle, color = colors.textSecondary)
                LanguageChips(options = v4TranslationLanguageOptions(source), tagPrefix = "translation-source", onSelect = { source = it })
                Spacer(Modifier.height(4.dp))
                Text(appString(R.string.translation_target_label).uppercase(), style = V4Theme.typography.sectionTitle, color = colors.textSecondary)
                LanguageChips(options = v4TranslationTargetOptions(effectiveTarget, entitlementsNow), tagPrefix = "translation-target", onSelect = { target = it })
                if (!valid) {
                    Text(
                        appString(R.string.translation_same_language),
                        style = V4Theme.typography.xs,
                        color = colors.danger,
                        modifier = Modifier.testTag("translation-same-language"),
                    )
                }
                Row(Modifier.fillMaxWidth().padding(top = 8.dp, bottom = 16.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    V4Button(
                        text = appString(R.string.cancel),
                        onClick = dismiss,
                        kind = V4ButtonKind.Secondary,
                        modifier = Modifier.weight(1f).testTag("translation-cancel"),
                    )
                    V4Button(
                        text = appString(R.string.translation_action),
                        onClick = { onConfirm(source, effectiveTarget) },
                        enabled = valid,
                        modifier = Modifier.weight(1f).testTag("translation-confirm"),
                    )
                }
            }
        }
    }
}

/** 语言胶囊（iOS 同款等宽一行）：选中主色实底白字，其余主色浅底。 */
@Composable
private fun LanguageChips(
    options: List<Pair<TranslationLanguage, Boolean>>,
    tagPrefix: String,
    onSelect: (TranslationLanguage) -> Unit,
) {
    val colors = V4Theme.colors
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        options.forEach { (language, on) ->
            Box(
                Modifier
                    .weight(1f)
                    .heightIn(min = 36.dp)
                    .clip(RoundedCornerShape(999.dp))
                    .background(if (on) colors.accent else colors.accentSoft)
                    .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.RadioButton) { onSelect(language) }
                    .padding(horizontal = 12.dp)
                    .testTag("$tagPrefix-${language.code}"),
                contentAlignment = Alignment.Center,
            ) {
                Text(
                    appString(translationLanguageLabelRes(language)),
                    style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
                    color = if (on) colors.accentText else colors.accent,
                    textAlign = TextAlign.Center,
                    maxLines = 1,
                )
            }
        }
    }
}

/** 首次使用说明（v4 确认框）：确认前不会向服务器发送任何文字。取消（含点遮罩 / 返回键）时回调 [onDismiss]。 */
@Composable
internal fun TranslationDisclosureDialog(
    onConfirm: () -> Unit,
    onDismiss: () -> Unit,
) {
    var confirmed by remember { mutableStateOf(false) }
    V4ChatConfirm(
        title = appString(R.string.translation_disclosure_title),
        text = appString(R.string.translation_disclosure_body),
        confirmLabel = appString(R.string.translation_disclosure_confirm),
        danger = false,
        confirmTestTag = "translation-disclosure-confirm",
        onConfirm = {
            confirmed = true
            onConfirm()
        },
        onDismissed = { if (!confirmed) onDismiss() },
    )
}

/**
 * 输入栏上方的“翻译后发送”条（014 `msg.send_translation`）：可选档可点开关；锁定档显示锁，翻译失败不发原文。
 * 译文回来之前输入框保持原样；失败时正文与引用留着，条里给出原因。
 */
@Composable
internal fun SendTranslationBar(
    state: SendTranslationUiState,
    onToggle: (Boolean) -> Unit,
    modifier: Modifier = Modifier,
    /** “译到输入框”：把译文填回输入框，发送人改完再发；null 时不显示。 */
    onTranslateToInput: (() -> Unit)? = null,
    canTranslateToInput: Boolean = false,
) {
    val colors = V4Theme.colors
    val language = appString(translationLanguageLabelRes(state.target))
    val failure = state.failure
    com.redcode.im.androidapp.feature.chat.v4.V4ComposerContextBar(
        icon = R.drawable.v4_ic_translate,
        title =
            if (state.busy) {
                appString(R.string.translation_in_progress)
            } else {
                appString(R.string.send_translation_bar) + " · " + language
            },
        modifier = modifier.testTag("send-translation-bar"),
        body = failure?.let { appString(R.string.send_translation_failed) + "\n" + appString(translationFailureRes(it)) },
        titleColor = if (state.active || state.locked) null else colors.textSecondary,
        trailing = {
            if (onTranslateToInput != null) {
                Text(
                    text = appString(R.string.send_translation_to_input),
                    fontSize = 13.sp,
                    fontWeight = FontWeight.Medium,
                    color = if (canTranslateToInput && !state.busy) colors.accent else colors.textSecondary.copy(alpha = 0.5f),
                    modifier =
                        Modifier
                            .padding(end = 10.dp)
                            .clickable(enabled = canTranslateToInput && !state.busy, onClick = onTranslateToInput)
                            .testTag("send-translation-to-input"),
                )
            }
            if (state.locked) {
                V4Icon(R.drawable.v4_ic_lock, contentDescription = null, tint = colors.textSecondary, modifier = Modifier.padding(end = 6.dp).testTag("send-translation-lock"))
            } else {
                com.redcode.im.androidapp.ui.v4.V4Switch(
                    checked = state.optionalOn,
                    onCheckedChange = onToggle,
                    enabled = !state.busy,
                    modifier = Modifier.padding(end = 6.dp).testTag("send-translation-switch"),
                )
            }
        },
    )
}

/**
 * 自己发出的消息气泡里、译文（正文）下方的发送人原文（发送前翻译，`original_text`）：
 * 虚线分隔 + 次要色“原文”标签 + 小号次要色原文；只在自己的消息上调用，对方的消息没有这块。
 */
@Composable
internal fun SentOriginalBlock(messageId: String, text: String, palette: V4BubblePalette) {
    val secondary = palette.secondaryText
    Column(modifier = Modifier.padding(top = 5.dp).testTag("sent-original-$messageId")) {
        val dash = secondary.copy(alpha = 0.55f)
        androidx.compose.foundation.Canvas(Modifier.fillMaxWidth().height(1.dp)) {
            drawLine(
                color = dash,
                start = androidx.compose.ui.geometry.Offset(0f, size.height / 2f),
                end = androidx.compose.ui.geometry.Offset(size.width, size.height / 2f),
                strokeWidth = 1.dp.toPx(),
                pathEffect = androidx.compose.ui.graphics.PathEffect.dashPathEffect(floatArrayOf(4.dp.toPx(), 3.dp.toPx())),
            )
        }
        Text(
            text = appString(R.string.sent_original_label),
            fontSize = 11.sp,
            color = secondary,
            fontWeight = FontWeight.Medium,
            modifier = Modifier.padding(top = 4.dp),
        )
        Text(
            text = text,
            fontSize = 13.sp,
            lineHeight = 18.sp,
            color = secondary,
            modifier = Modifier.padding(top = 1.dp).testTag("sent-original-text-$messageId"),
        )
    }
}
