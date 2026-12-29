package com.redcode.im.androidapp.feature.chat

import androidx.compose.foundation.layout.statusBarsPadding

import androidx.annotation.StringRes
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.data.polls.PollRepository
import com.redcode.im.androidapp.data.polls.PollSnapshot
import com.redcode.im.androidapp.data.polls.validPollDraft
import com.redcode.im.androidapp.feature.chat.v4.V4BubblePalette
import com.redcode.im.androidapp.feature.chat.v4.V4ChatConfirm
import com.redcode.im.androidapp.feature.chat.v4.V4ChatLinearProgress
import com.redcode.im.androidapp.feature.chat.v4.V4ChatPageScaffold
import com.redcode.im.androidapp.feature.chat.v4.V4ChatTextField
import com.redcode.im.androidapp.feature.chat.v4.V4CircleIconButton
import com.redcode.im.androidapp.feature.chat.v4.V4PollCreateError
import com.redcode.im.androidapp.feature.chat.v4.v4BubblePalette
import com.redcode.im.androidapp.feature.chat.v4.v4PollCanAddOption
import com.redcode.im.androidapp.feature.chat.v4.v4PollCanRemoveOption
import com.redcode.im.androidapp.feature.chat.v4.v4PollCreateError
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.i18n.serverMessageRes
import com.redcode.im.androidapp.ui.v4.V4Button
import com.redcode.im.androidapp.ui.v4.V4ButtonKind
import com.redcode.im.androidapp.ui.v4.V4ButtonSize
import com.redcode.im.androidapp.ui.v4.V4Check
import com.redcode.im.androidapp.ui.v4.V4EmptyState
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Theme
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.launch
import kotlinx.serialization.SerializationException

/** 选项占比（0..100，四舍五入）；总票数为 0 时返回 0。 */
internal fun pollPercent(votes: Long, total: Long): Int =
    if (total <= 0L) 0 else ((votes * 100.0) / total).let { Math.round(it).toInt() }.coerceIn(0, 100)

/** 当前快照的总票数（多选下为各选项票数之和，用作占比分母的近似）。 */
internal fun pollTotalVotes(snapshot: PollSnapshot): Long = snapshot.options.sumOf { it.voteCount }

/** 创建失败是否属于“结果不确定”（请求可能已落库）：序列化异常、无状态码/超时/5xx、IO 异常。 */
internal fun isPollCreationUncertain(error: Throwable): Boolean =
    error is SerializationException ||
        error is NetworkFailure && (error.statusCode == null || error.statusCode == 408 || error.statusCode >= 500) ||
        error is java.io.IOException

/**
 * 创建投票的作答方式：明确二选一，默认单选；映射到创建请求的 `multiple` 字段（字段名不变）。
 */
internal enum class PollChoiceMode(
    val multiple: Boolean,
    @StringRes val labelRes: Int,
    @StringRes val hintRes: Int,
    val tag: String,
) {
    Single(false, R.string.poll_mode_single, R.string.poll_mode_single_hint, "poll-mode-single"),
    Multiple(true, R.string.poll_mode_multiple, R.string.poll_mode_multiple_hint, "poll-mode-multiple"),
    ;

    companion object {
        val Default: PollChoiceMode = Single
    }
}

/**
 * 聊天气泡里的投票卡片（v4，原型 `.poll`）：类型行、问题、提示、选项（单选圈 / 复选圈 + 占比条）、我的选择、
 * “投票”主按钮与“清除 / 结束”文字按钮；不再有自己的底和内边距，强调色跟随气泡配色（[v4] 为 null 时用对方气泡配色）。
 * 投票交互（选中后点“投票”、清除、结束需确认）沿用 v3。
 */
@Composable
fun PollMessageCard(
    id: String,
    roomId: String,
    userId: String,
    repository: PollRepository,
    enabled: Boolean = true,
    v4: V4BubblePalette? = null,
) {
    val scope = rememberCoroutineScope()
    val controller = remember(id, roomId, userId, repository) { PollController(scope, repository, id, roomId) }
    DisposableEffect(controller) { onDispose(controller::close) }
    val state by controller.state.collectAsState()
    var confirmClose by remember(id) { mutableStateOf(false) }
    val palette = v4 ?: v4BubblePalette(V4Theme.colors, isSelf = false)
    val typography = V4Theme.typography
    Column(Modifier.fillMaxWidth().testTag("poll-$id"), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        val snapshot = state.snapshot
        if (snapshot == null) {
            if (state.loading) {
                Box(Modifier.fillMaxWidth().padding(vertical = 8.dp), contentAlignment = Alignment.Center) { V4Spinner(size = 24.dp) }
            }
            if (state.failed) {
                // v3-poll-error：暂时无法读取投票 + 重试
                Column(Modifier.fillMaxWidth(), horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(4.dp)) {
                    V4Icon(R.drawable.v4_ic_alert, contentDescription = null, size = 28.dp, tint = palette.accent)
                    Text(appString(R.string.poll_error_title), style = typography.md.copy(fontWeight = FontWeight.SemiBold), color = palette.text)
                    Text(appString(R.string.poll_error_body), style = typography.sm, color = palette.secondaryText)
                    V4Button(
                        text = appString(R.string.poll_retry),
                        onClick = { scope.launch { controller.refresh() } },
                        kind = V4ButtonKind.Secondary,
                        modifier = Modifier.padding(top = 4.dp).testTag("poll-retry-$id"),
                    )
                }
            }
        } else {
            val closed = snapshot.poll.closedAt != null
            val total = pollTotalVotes(snapshot)
            val actionable = enabled && !state.saving && !closed
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                V4Icon(R.drawable.v4_ic_poll, contentDescription = null, size = 16.dp, tint = palette.accent)
                Text(
                    appString(
                        when {
                            closed -> R.string.poll_kind_closed
                            snapshot.poll.multiple -> R.string.poll_kind_multiple
                            else -> R.string.poll_kind_single
                        },
                    ),
                    style = typography.xs.copy(fontWeight = FontWeight.SemiBold),
                    color = palette.accent,
                    modifier = Modifier.testTag("poll-kind-$id"),
                )
            }
            Text(snapshot.poll.question, style = typography.md.copy(fontWeight = FontWeight.SemiBold), color = palette.text)
            if (!closed) {
                Text(
                    appString(if (snapshot.poll.multiple) R.string.poll_hint_multiple else R.string.poll_hint_single),
                    style = typography.xs,
                    color = palette.secondaryText,
                )
            }
            snapshot.options.sortedBy { it.position }.forEach { option ->
                val selected = option.id in state.selected
                val percent = pollPercent(option.voteCount, total)
                Column(
                    modifier =
                        Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(10.dp))
                            .background(if (selected) palette.accentSoft else Color.Transparent)
                            .selectable(
                                selected = selected,
                                enabled = actionable,
                                role = if (snapshot.poll.multiple) Role.Checkbox else Role.RadioButton,
                                onClick = { controller.toggle(option.id) },
                            )
                            .padding(horizontal = 4.dp, vertical = 2.dp)
                            .testTag("poll-option-${option.id}"),
                ) {
                    Row(Modifier.fillMaxWidth().heightIn(min = 44.dp), verticalAlignment = Alignment.CenterVertically) {
                        // 点击由整行 selectable 处理，控件本身只作状态呈现。
                        Box(Modifier.padding(horizontal = 8.dp).alpha(if (actionable) 1f else 0.5f)) {
                            if (snapshot.poll.multiple) {
                                V4Check(checked = selected)
                            } else {
                                PollRadio(selected = selected, accent = palette.accent, idle = palette.secondaryText)
                            }
                        }
                        Text(option.label, Modifier.weight(1f), style = typography.sm, color = palette.text)
                        Text(
                            if (total > 0) "$percent% · ${option.voteCount}" else option.voteCount.toString(),
                            style = typography.xs.copy(fontWeight = FontWeight.SemiBold),
                            color = palette.accent,
                            modifier = Modifier.padding(end = 12.dp),
                        )
                    }
                    if (total > 0) {
                        PollBar(fraction = percent / 100f, accent = palette.accent, track = palette.accentSoft)
                    }
                }
            }
            if (snapshot.myOptionIds.isNotEmpty()) {
                val mine = snapshot.options.filter { it.id in snapshot.myOptionIds }.joinToString(", ") { it.label }
                if (mine.isNotEmpty()) {
                    Text(
                        appString(R.string.poll_my_choice, mine),
                        style = typography.xs,
                        color = palette.secondaryText,
                        modifier = Modifier.testTag("poll-my-choice-$id"),
                    )
                }
            }
            if (closed) {
                PollNote(appString(R.string.poll_closed_note), background = palette.accentSoft, foreground = palette.accent)
            } else {
                V4Button(
                    text = appString(R.string.poll_vote),
                    onClick = { controller.act("vote") },
                    enabled = actionable && state.selected.isNotEmpty(),
                    modifier = Modifier.fillMaxWidth().testTag("poll-vote-$id"),
                )
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
                    PollTextAction(
                        text = appString(R.string.poll_clear),
                        color = palette.accent,
                        enabled = actionable,
                        onClick = { controller.act("clear") },
                        modifier = Modifier.testTag("poll-clear-$id"),
                    )
                    // 结束入口仅对投票创建者可见（v3-poll-results）。
                    if (snapshot.poll.creatorId == userId) {
                        PollTextAction(
                            text = appString(R.string.poll_close),
                            color = V4Theme.colors.danger,
                            enabled = actionable,
                            onClick = { confirmClose = true },
                            modifier = Modifier.testTag("poll-close-$id"),
                        )
                    }
                }
            }
            if (state.failed) {
                Text(appString(R.string.poll_failed), color = V4Theme.colors.danger, style = typography.xs)
                PollTextAction(
                    text = appString(R.string.poll_retry),
                    color = palette.accent,
                    enabled = !state.saving,
                    onClick = { scope.launch { controller.refresh() } },
                )
            }
        }
    }
    if (confirmClose) {
        // v3-poll-close：结束前二次确认。
        V4ChatConfirm(
            title = appString(R.string.poll_close_confirm_title),
            text = appString(R.string.poll_close_confirm_body),
            confirmLabel = appString(R.string.poll_close),
            confirmTestTag = "poll-close-confirm-$id",
            onConfirm = { controller.act("close") },
            onDismissed = { confirmClose = false },
        )
    }
}

/** 单选圈（与 [V4Check] 同尺寸）：选中为主色粗边。 */
@Composable
private fun PollRadio(selected: Boolean, accent: Color, idle: Color) {
    Box(
        Modifier
            .size(22.dp)
            .border(if (selected) 6.dp else 1.6.dp, if (selected) accent else idle.copy(alpha = 0.6f), CircleShape),
    )
}

@Composable
private fun PollBar(fraction: Float, accent: Color, track: Color) {
    Box(
        Modifier
            .fillMaxWidth()
            .padding(start = 12.dp, end = 12.dp, bottom = 6.dp)
            .height(4.dp)
            .clip(CircleShape)
            .background(track),
    ) {
        Box(Modifier.fillMaxWidth(fraction.coerceIn(0f, 1f)).height(4.dp).background(accent, CircleShape))
    }
}

@Composable
private fun PollTextAction(
    text: String,
    color: Color,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
) {
    Box(
        modifier =
            modifier
                .heightIn(min = 44.dp)
                .clickable(remember { MutableInteractionSource() }, indication = null, enabled = enabled, role = Role.Button, onClick = onClick)
                .padding(horizontal = 8.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            text,
            style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
            color = color.copy(alpha = if (enabled) 1f else 0.38f),
        )
    }
}

@Composable
private fun PollNote(text: String, background: Color, foreground: Color, modifier: Modifier = Modifier) {
    Text(
        text,
        style = V4Theme.typography.sm,
        color = foreground,
        modifier =
            modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(12.dp))
                .background(background)
                .padding(horizontal = 14.dp, vertical = 12.dp),
    )
}

/**
 * 创建投票（v4 全屏页，原型无对应设计，按 v4 设置子页版式绘制）：左上关闭、标题；问题 / 选项（2～12 个，可增删）、
 * 单选 / 多选分段与说明、说明条与错误条；底部“发起投票”。结果不确定时只给“返回聊天核对”（不重复创建）。
 * 校验与提交沿用 v3。
 */
@Composable
fun CreatePollDialog(viewModel: ChatDetailViewModel, onDismiss: () -> Unit) {
    val scope = rememberCoroutineScope()
    var question by remember { mutableStateOf("") }
    val options = remember { mutableStateListOf("", "") }
    var choiceMode by remember { mutableStateOf(PollChoiceMode.Default) }
    var saving by remember { mutableStateOf(false) }
    var failed by remember { mutableStateOf(false) }
    var failureMessage by remember { mutableStateOf<String?>(null) }
    var invalid by remember { mutableStateOf(false) }
    var uncertain by remember { mutableStateOf(false) }
    val close = {
        if (!saving) {
            if (uncertain) viewModel.requestPollRefresh()
            onDismiss()
        }
    }
    val submit = submit@{
        if (saving || uncertain) return@submit
        if (!validPollDraft(question, options)) {
            invalid = true
        } else {
            saving = true; invalid = false; failed = false; failureMessage = null
            val labels = options.toList()
            scope.launch {
                try {
                    viewModel.createPoll(question, labels, choiceMode.multiple)
                    runCatching { viewModel.refreshAfterPollCreation() }
                    onDismiss()
                } catch (cancelled: CancellationException) {
                    throw cancelled
                } catch (error: Exception) {
                    failed = true
                    uncertain = isPollCreationUncertain(error)
                    failureMessage = if (uncertain) null else serverMessageRes(error.message)?.let { AppText.string(it) }
                } finally {
                    saving = false
                }
            }
        }
    }
    Dialog(
        onDismissRequest = close,
        properties = DialogProperties(
            dismissOnBackPress = !saving,
            dismissOnClickOutside = false,
            usePlatformDefaultWidth = false,
            decorFitsSystemWindows = false,
        ),
    ) {
        val colors = V4Theme.colors
        V4ChatPageScaffold(
            title = appString(R.string.poll_create),
            onBack = null,
            modifier = Modifier.statusBarsPadding().testTag("poll-create-page"),
            navigation = {
                V4RoundButton(
                    onClick = { close() },
                    icon = R.drawable.v4_ic_close,
                    contentDescription = appString(R.string.poll_cancel),
                    modifier = Modifier.alpha(if (saving) 0.4f else 1f).testTag("poll-close-dialog"),
                )
            },
            footer = {
                if (uncertain) {
                    V4Button(
                        text = appString(R.string.poll_back_to_chat),
                        onClick = { close() },
                        size = V4ButtonSize.Large,
                        modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 12.dp).testTag("poll-back-to-chat"),
                    )
                } else {
                    V4Button(
                        text = appString(if (saving) R.string.poll_submitting else R.string.poll_create),
                        onClick = { submit() },
                        enabled = !saving,
                        size = V4ButtonSize.Large,
                        modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 12.dp).testTag("poll-submit"),
                    )
                }
            },
        ) {
            if (saving) V4ChatLinearProgress(fraction = null, modifier = Modifier.padding(horizontal = 16.dp))
            if (uncertain) {
                // v3-poll-uncertain：不提供重复创建入口，只引导回群聊核对。
                V4EmptyState(
                    title = appString(R.string.poll_uncertain_title),
                    text = appString(R.string.poll_uncertain),
                    icon = R.drawable.v4_ic_help,
                    modifier = Modifier.testTag("poll-uncertain"),
                )
                PollNote(appString(R.string.poll_uncertain_note), background = colors.accentSoft, foreground = colors.text, modifier = Modifier.padding(horizontal = 16.dp))
            } else {
                V4ChatTextField(
                    value = question,
                    onValueChange = { question = it },
                    tag = "poll-question",
                    label = appString(R.string.poll_question),
                    enabled = !saving,
                    minLines = 3,
                    maxLines = 6,
                    modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 8.dp, bottom = 6.dp),
                )
                V4Section(modifier = Modifier.padding(top = 8.dp)) {
                    options.indices.forEach { index ->
                        Row(
                            Modifier.fillMaxWidth().padding(start = 2.dp, end = 4.dp),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            V4ChatTextField(
                                value = options[index],
                                onValueChange = { options[index] = it },
                                tag = "poll-option-field-$index",
                                placeholder = appString(R.string.poll_option, index + 1),
                                enabled = !saving,
                                background = Color.Transparent,
                                modifier = Modifier.weight(1f),
                            )
                            if (v4PollCanRemoveOption(options.size)) {
                                V4CircleIconButton(
                                    icon = R.drawable.v4_ic_minus_circle,
                                    contentDescription = appString(R.string.poll_remove_option),
                                    onClick = { options.removeAt(index) },
                                    enabled = !saving,
                                    modifier = Modifier.testTag("poll-remove-option-$index"),
                                )
                            }
                        }
                        Box(Modifier.fillMaxWidth().padding(start = 16.dp).height(1.dp).background(colors.separator))
                    }
                    val canAdd = v4PollCanAddOption(options.size, saving)
                    Row(
                        modifier =
                            Modifier
                                .fillMaxWidth()
                                .heightIn(min = 46.dp)
                                .clickable(remember { MutableInteractionSource() }, indication = null, enabled = canAdd, role = Role.Button) { options.add("") }
                                .alpha(if (canAdd) 1f else 0.4f)
                                .padding(horizontal = 14.dp)
                                .testTag("poll-add-option"),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        V4Icon(R.drawable.v4_ic_plus, contentDescription = null, size = 20.dp, tint = colors.accent)
                        Spacer(Modifier.width(8.dp))
                        Text(appString(R.string.poll_add_option), color = colors.accent, style = V4Theme.typography.md)
                    }
                }
                Column(Modifier.fillMaxWidth().padding(horizontal = 16.dp).selectableGroup().testTag("poll-choice-mode"), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    PollChoiceModeSelector(selected = choiceMode, onSelect = { choiceMode = it }, enabled = !saving)
                    Text(
                        appString(choiceMode.hintRes),
                        style = V4Theme.typography.xs,
                        color = colors.textSecondary,
                        modifier = Modifier.padding(horizontal = 16.dp).testTag("poll-choice-mode-hint"),
                    )
                }
                PollNote(appString(R.string.poll_create_note), background = colors.accentSoft, foreground = colors.text, modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 14.dp))
            }
            when (val error = v4PollCreateError(invalid, failed, uncertain, failureMessage)) {
                null -> Unit
                else ->
                    PollNote(
                        when (error) {
                            is V4PollCreateError.Res -> appString(error.res)
                            is V4PollCreateError.Text -> error.text
                        },
                        background = colors.dangerSoft,
                        foreground = colors.danger,
                        modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 10.dp).testTag("poll-create-error"),
                    )
            }
        }
    }
}

/** 单选 / 多选分段（原型 `K.seg` 胶囊样式）：轨道底色 + 选中白色滑块；各项带测试标签（`poll-mode-single` / `poll-mode-multiple`）。 */
@Composable
private fun PollChoiceModeSelector(
    selected: PollChoiceMode,
    onSelect: (PollChoiceMode) -> Unit,
    enabled: Boolean,
) {
    val colors = V4Theme.colors
    Row(
        Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(10.dp))
            .background(colors.controlTrack)
            .padding(2.dp),
        horizontalArrangement = Arrangement.spacedBy(2.dp),
    ) {
        PollChoiceMode.entries.forEach { mode ->
            val isSelected = mode == selected
            Box(
                Modifier
                    .weight(1f)
                    .heightIn(min = 34.dp)
                    .clip(RoundedCornerShape(8.dp))
                    .background(if (isSelected) colors.segmentThumb else Color.Transparent)
                    .selectable(selected = isSelected, enabled = enabled, role = Role.RadioButton, onClick = { onSelect(mode) })
                    .alpha(if (enabled) 1f else 0.4f)
                    .testTag(mode.tag),
                contentAlignment = Alignment.Center,
            ) {
                Text(
                    appString(mode.labelRes),
                    style = V4Theme.typography.sm.copy(fontWeight = if (isSelected) FontWeight.SemiBold else FontWeight.Medium),
                    color = colors.text,
                )
            }
        }
    }
}
