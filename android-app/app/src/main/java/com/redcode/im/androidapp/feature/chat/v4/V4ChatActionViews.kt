package com.redcode.im.androidapp.feature.chat.v4

import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.MutableTransitionState
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.wrapContentWidth
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.dropShadow
import androidx.compose.ui.zIndex
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.shadow.Shadow
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.DpOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.MessageReadInfo
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.theme.V4Tokens
import com.redcode.im.androidapp.ui.v4.V4Colors
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4TopBar

// v4 聊天页交互视图（011 T027 第二部分 2a）：长按菜单浮层、已读头像堆叠、多选选择圈与底栏、置顶条、
// 会话内搜索顶栏与结果条、正文命中高亮。规则在 `V4ChatActionModels.kt`，这里只负责画。

/** 快捷回应（与 v3、原型 `QUICK` 一致）。 */
val V4QuickReactions: List<String> = listOf("👍", "❤️", "😂", "🎉", "😮", "😢")

private fun Modifier.v4PopShadow(colors: V4Colors, shape: androidx.compose.ui.graphics.Shape): Modifier =
    dropShadow(shape, Shadow(radius = colors.shadowPop.blur, color = colors.shadowPop.color, offset = DpOffset(colors.shadowPop.offsetX, colors.shadowPop.offsetY)))

// region 长按菜单

/**
 * 长按菜单浮层（原型 `.dim` + `.ctx-focus`）：压暗遮罩（底下内容由调用方模糊）、上方快捷回应条、被选消息、
 * 下方菜单卡片；己方消息靠右，对方靠左。内容超高时从顶部开始滚动。点遮罩或返回键关闭。
 */
@Composable
fun BoxScope.V4MessageMenuOverlay(
    isOwn: Boolean,
    items: List<V4MessageMenuItem>,
    readStack: V4ReadStack?,
    /** 为 null 时不显示快捷回应条（019：保留的原文不能回应）。 */
    onReact: ((String) -> Unit)?,
    onItem: (V4MessageMenuItem) -> Unit,
    onDismiss: () -> Unit,
    readAvatar: @Composable (MessageReadInfo, Dp) -> Unit,
    modifier: Modifier = Modifier,
    message: @Composable () -> Unit,
) {
    val colors = V4Theme.colors
    BackHandler(onBack = onDismiss)
    Box(
        modifier
            .matchParentSize()
            .background(colors.overlay)
            .clickable(remember { MutableInteractionSource() }, indication = null, onClick = onDismiss)
            .testTag("v4-message-menu-dim"),
    )
    val appear = remember { MutableTransitionState(false).apply { targetState = true } }
    AnimatedVisibility(
        visibleState = appear,
        modifier = modifier.matchParentSize(),
        enter = fadeIn(tween(180)) + scaleIn(tween(220), initialScale = 0.96f),
        exit = fadeOut(tween(160)),
    ) {
        Column(
            Modifier
                .fillMaxSize()
                .verticalScroll(rememberScrollState())
                .padding(start = 12.dp, end = 12.dp, top = 12.dp, bottom = 24.dp)
                .testTag("v4-message-menu"),
            verticalArrangement = Arrangement.spacedBy(8.dp, Alignment.CenterVertically),
            horizontalAlignment = if (isOwn) Alignment.End else Alignment.Start,
        ) {
            val pill = RoundedCornerShape(999.dp)
            if (onReact != null) Row(
                Modifier
                    .v4PopShadow(colors, pill)
                    .background(colors.bgElevated, pill)
                    .padding(horizontal = 6.dp, vertical = 4.dp)
                    .testTag("v4-message-menu-reactions"),
                horizontalArrangement = Arrangement.spacedBy(2.dp),
            ) {
                V4QuickReactions.forEach { emoji ->
                    Box(
                        Modifier
                            .size(42.dp)
                            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { onReact(emoji) }
                            .testTag("v4-reaction-${emoji.hashCode()}"),
                        contentAlignment = Alignment.Center,
                    ) {
                        // 011 T027 2b：快捷回应用自绘表情（😮 也有导出资产）。
                        V4EmojiGlyph(emoji, 30.dp)
                    }
                }
            }
            // 被选消息：重新渲染的同款气泡，不响应点击（点击落到遮罩以外但不关闭）。
            Box(Modifier.fillMaxWidth().clickable(remember { MutableInteractionSource() }, indication = null) {}) { message() }
            V4MessageMenuCard(items = items, readStack = readStack, onItem = onItem, readAvatar = readAvatar)
        }
    }
}

/** 菜单卡片（原型 `.ctx-menu`）：宽 230（内容更宽时按内容加宽）、圆角 12、浮层底色与阴影。 */
@Composable
fun V4MessageMenuCard(
    items: List<V4MessageMenuItem>,
    readStack: V4ReadStack?,
    onItem: (V4MessageMenuItem) -> Unit,
    readAvatar: @Composable (MessageReadInfo, Dp) -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    val shape = RoundedCornerShape(V4Tokens.Radius.Md)
    Column(
        modifier
            .widthIn(min = 230.dp, max = 320.dp)
            .width(androidx.compose.foundation.layout.IntrinsicSize.Max)
            .v4PopShadow(colors, shape)
            .background(colors.bgElevated, shape)
            .padding(vertical = 4.dp)
            .testTag("message-action-list"),
    ) {
        items.forEach { item ->
            val tint = if (item.danger) colors.danger else colors.icon
            Row(
                Modifier
                    .fillMaxWidth()
                    .heightIn(min = 40.dp)
                    .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { onItem(item) }
                    .padding(horizontal = 16.dp, vertical = 8.dp)
                    .testTag("message-action-${item.name.lowercase()}"),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(14.dp),
            ) {
                V4Icon(item.icon, contentDescription = null, size = 20.dp, tint = tint)
                val label =
                    if (item == V4MessageMenuItem.Reads && readStack != null) {
                        if (readStack.isEmpty) appString(R.string.v4_chat_read_none) else appString(R.string.v4_chat_read_by_count, readStack.total)
                    } else {
                        appString(item.title)
                    }
                Text(
                    label,
                    style = V4Theme.typography.md,
                    color = if (item.danger) colors.danger else colors.text,
                    maxLines = 1,
                    modifier = Modifier.weight(1f, fill = item != V4MessageMenuItem.Reads),
                )
                if (item == V4MessageMenuItem.Reads && readStack != null && !readStack.isEmpty) {
                    V4ReadAvatarStack(readStack.avatars, avatar = readAvatar, modifier = Modifier.padding(start = 8.dp))
                }
            }
        }
    }
}

/** 已读头像堆叠（`ChatlyRender.readStack`）：22dp 头像、2dp 浮层底色描边、依次左移 7dp，前面的压在上面。 */
@Composable
fun V4ReadAvatarStack(
    readers: List<MessageReadInfo>,
    avatar: @Composable (MessageReadInfo, Dp) -> Unit,
    modifier: Modifier = Modifier,
    size: Dp = 22.dp,
) {
    if (readers.isEmpty()) return
    val colors = V4Theme.colors
    val ring = 2.dp
    Box(modifier.testTag("v4-read-stack")) {
        readers.forEachIndexed { index, reader ->
            Box(
                Modifier
                    .zIndex((readers.size - index).toFloat())
                    .offset(x = (size - 7.dp) * index)
                    .size(size + ring * 2)
                    .background(colors.bgElevated, CircleShape)
                    .padding(ring)
                    .testTag("v4-read-stack-${reader.userId}"),
                contentAlignment = Alignment.Center,
            ) {
                avatar(reader, size)
            }
        }
        // 占位：撑开堆叠的总宽度（最后一个头像的位置 + 自身宽度）。
        Spacer(Modifier.width((size - 7.dp) * (readers.size - 1) + size + ring * 2).height(size + ring * 2))
    }
}

// endregion

// region 多选

/** 消息左侧选择圈（原型 `.selbox`）：24dp，未选白描边 + 浅暗底，已选主色实底 + 白勾。 */
@Composable
fun V4SelectionCircle(selected: Boolean, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Box(
        modifier
            .size(24.dp)
            .background(if (selected) colors.accent else Color.Black.copy(alpha = 0.12f), CircleShape)
            .border(1.6.dp, if (selected) colors.accent else Color.White.copy(alpha = 0.9f), CircleShape),
        contentAlignment = Alignment.Center,
    ) {
        if (selected) V4Icon(R.drawable.v4_ic_check, contentDescription = null, size = 14.dp, tint = Color.White)
    }
}

/** 多选顶栏（原型：左“取消”胶囊、中“已选择 n 条”）。 */
@Composable
fun V4SelectionTopBar(count: Int, onCancel: () -> Unit, modifier: Modifier = Modifier) {
    V4TopBar(
        title = appString(R.string.v4_chat_selected_messages, count),
        modifier = modifier.testTag("v4-select-topbar"),
        bordered = true,
        navigation = {
            V4RoundButton(onClick = onCancel, text = appString(R.string.cancel), modifier = Modifier.testTag("v4-select-cancel"))
        },
    )
}

/** 多选底栏（原型 `.selbar.glass`）：高 60 的玻璃胶囊，“转发 / 收藏 / 复制 / 撤回 / 删除”等分（019 FR-005、011 T052），不可用时灰色。 */
@Composable
fun V4SelectionBar(
    actions: V4MessageSelection.Actions,
    onForward: () -> Unit,
    onCopy: () -> Unit,
    onDelete: () -> Unit,
    modifier: Modifier = Modifier,
    onRecall: (() -> Unit)? = null,
    /** 011 T052：批量收藏（原型 `sel-fav`）；null 时不显示。 */
    onFavorite: (() -> Unit)? = null,
) {
    val colors = V4Theme.colors
    val shape = RoundedCornerShape(30.dp)
    Row(
        modifier
            .fillMaxWidth()
            .padding(start = 12.dp, end = 12.dp, top = 8.dp, bottom = 16.dp)
            .height(60.dp)
            .v4ComposerGlass(colors, shape)
            .padding(4.dp)
            .testTag("v4-select-bar"),
    ) {
        @Composable
        fun action(icon: Int, label: String, enabled: Boolean, danger: Boolean, tag: String, onClick: () -> Unit) {
            val tint =
                when {
                    !enabled -> colors.textTertiary
                    danger -> colors.danger
                    else -> colors.accent
                }
            Column(
                Modifier
                    .weight(1f)
                    .fillMaxSize()
                    .clickable(remember { MutableInteractionSource() }, indication = null, enabled = enabled, role = Role.Button, onClick = onClick)
                    .testTag(tag),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.spacedBy(1.dp, Alignment.CenterVertically),
            ) {
                V4Icon(icon, contentDescription = null, tint = tint)
                Text(label, fontSize = 10.5.sp, fontWeight = FontWeight.SemiBold, color = tint, maxLines = 1)
            }
        }
        action(R.drawable.v4_ic_forward, appString(R.string.forward), actions.forward, false, "v4-select-forward", onForward)
        if (onFavorite != null) action(R.drawable.v4_ic_bookmark, appString(R.string.favorite), actions.favorite, false, "v4-select-favorite", onFavorite)
        action(R.drawable.v4_ic_copy, appString(R.string.message_action_copy), actions.copy, false, "v4-select-copy", onCopy)
        if (onRecall != null) action(R.drawable.v4_ic_recall, appString(R.string.v4_019c_recall), actions.recall, true, "v4-select-recall", onRecall)
        action(R.drawable.v4_ic_trash, appString(R.string.delete), actions.delete, true, "v4-select-delete", onDelete)
    }
}

// endregion

// region 置顶条

/**
 * 置顶条（原型 `.pinned-bar.pin2`）：左侧最多 4 段指示、“置顶消息 i/n” + 单行预览、右侧列表按钮；
 * 点条跳到当前这条（由调用方轮换到更早一条），点右侧按钮打开置顶列表。
 */
@Composable
fun V4PinnedBar(
    count: Int,
    carousel: V4PinnedCarousel,
    preview: String,
    jumping: Boolean,
    onJump: () -> Unit,
    onOpenList: () -> Unit,
    modifier: Modifier = Modifier,
) {
    if (count <= 0) return
    val colors = V4Theme.colors
    Row(
        modifier
            .fillMaxWidth()
            .heightIn(min = 48.dp)
            .background(colors.bg)
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onJump)
            .padding(start = 12.dp, end = 4.dp, top = 6.dp, bottom = 6.dp)
            .testTag("pinned-message-summary"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        val segments = carousel.segmentCount(count)
        val active = carousel.activeSegment(count)
        Column(Modifier.width(3.dp).height(34.dp), verticalArrangement = Arrangement.spacedBy(2.dp)) {
            repeat(segments) { index ->
                Box(
                    Modifier
                        .fillMaxWidth()
                        .weight(1f)
                        .background(if (index == active) colors.accent else colors.accent.copy(alpha = 0.3f), RoundedCornerShape(2.dp)),
                )
            }
        }
        Column(Modifier.weight(1f)) {
            Text(
                if (count > 1) appString(R.string.v4_chat_pinned_position, carousel.ordinal(count), count) else appString(R.string.pinned_message),
                style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
                color = colors.accent,
                maxLines = 1,
                modifier = Modifier.testTag("pinned-message-count"),
            )
            Text(
                preview,
                style = V4Theme.typography.sm,
                color = colors.textSecondary,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                modifier = Modifier.testTag("pinned-message-preview"),
            )
        }
        Box(
            Modifier
                .size(40.dp)
                .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onOpenList)
                .testTag("pinned-message-list"),
            contentAlignment = Alignment.Center,
        ) {
            if (jumping) {
                com.redcode.im.androidapp.ui.v4.V4Spinner(Modifier.testTag("pinned-message-jumping"))
            } else {
                V4Icon(if (count > 1) R.drawable.v4_ic_list_pin else R.drawable.v4_ic_pin, contentDescription = appString(R.string.v4_chat_pinned_all), size = 20.dp)
            }
        }
    }
    Box(Modifier.fillMaxWidth().height(1.dp).background(colors.separator))
}

// endregion

// region 会话内搜索

/** 搜索顶栏（原型 `.topbar.chat-search`）：搜索框占满左侧 + 右侧“取消”。 */
@Composable
fun V4ChatSearchTopBar(
    query: String,
    onQueryChange: (String) -> Unit,
    onSearch: () -> Unit,
    onCancel: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    val focus = remember { FocusRequester() }
    LaunchedEffect(Unit) { runCatching { focus.requestFocus() } }
    Row(
        modifier
            .fillMaxWidth()
            .height(V4Theme.dimens.topBarHeight)
            .background(colors.bg)
            .padding(start = 12.dp, end = 4.dp)
            .testTag("v4-chat-search-topbar"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(4.dp),
    ) {
        Row(
            Modifier
                .weight(1f)
                .height(40.dp)
                .background(colors.controlTrack, RoundedCornerShape(20.dp))
                .padding(horizontal = 12.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            V4Icon(R.drawable.v4_ic_search, contentDescription = null, size = 18.dp, tint = colors.textSecondary)
            Box(Modifier.weight(1f), contentAlignment = Alignment.CenterStart) {
                val style = V4Theme.typography.md.copy(color = colors.text)
                if (query.isEmpty()) Text(appString(R.string.v4_chat_search_placeholder), style = style, color = colors.textSecondary, maxLines = 1)
                BasicTextField(
                    value = query,
                    onValueChange = onQueryChange,
                    singleLine = true,
                    textStyle = style,
                    cursorBrush = SolidColor(colors.accent),
                    keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
                    keyboardActions = KeyboardActions(onSearch = { onSearch() }),
                    modifier = Modifier.fillMaxWidth().focusRequester(focus).testTag("message-search-input"),
                )
            }
        }
        Box(
            Modifier
                .heightIn(min = 44.dp)
                .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onCancel)
                .padding(horizontal = 10.dp)
                .testTag("v4-chat-search-cancel"),
            contentAlignment = Alignment.Center,
        ) {
            Text(appString(R.string.cancel), style = V4Theme.typography.md.copy(fontWeight = FontWeight.Medium), color = colors.accent)
        }
    }
    Box(Modifier.fillMaxWidth().height(1.dp).background(colors.separator))
}

/** 搜索结果条（原型 `.sbar.glass`）：状态文字 + 上（更早）/ 下（更新）跳转。 */
@Composable
fun V4ChatSearchDock(
    state: V4ChatSearchState,
    onOlder: () -> Unit,
    onNewer: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    val shape = RoundedCornerShape(26.dp)
    val text =
        when (val status = state.status) {
            V4ChatSearchState.Status.Prompt -> appString(R.string.v4_chat_search_prompt)
            V4ChatSearchState.Status.Searching -> appString(R.string.v4_chat_search_searching)
            V4ChatSearchState.Status.None -> appString(R.string.v4_chat_search_none)
            is V4ChatSearchState.Status.Position -> appString(R.string.v4_chat_search_position, status.current, status.total)
        }
    Row(
        modifier
            .fillMaxWidth()
            .padding(start = 10.dp, end = 10.dp, top = 8.dp, bottom = 16.dp)
            .height(52.dp)
            .v4ComposerGlass(colors, shape)
            .padding(start = 18.dp, end = 4.dp)
            .testTag("message-search-results"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(4.dp),
    ) {
        Text(text, style = V4Theme.typography.md.copy(fontWeight = FontWeight.Medium), color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f).testTag("message-search-status"))
        SearchStepButton(R.drawable.v4_ic_arrow_up, appString(R.string.v4_chat_search_older), state.canGoOlder, "message-search-older", onOlder)
        SearchStepButton(R.drawable.v4_ic_down, appString(R.string.v4_chat_search_newer), state.canGoNewer, "message-search-newer", onNewer)
    }
}

@Composable
private fun SearchStepButton(icon: Int, label: String, enabled: Boolean, tag: String, onClick: () -> Unit) {
    val colors = V4Theme.colors
    Box(
        Modifier
            .size(44.dp)
            .clickable(remember { MutableInteractionSource() }, indication = null, enabled = enabled, role = Role.Button, onClick = onClick)
            .testTag(tag),
        contentAlignment = Alignment.Center,
    ) {
        V4Icon(icon, contentDescription = label, tint = if (enabled) colors.accent else colors.textTertiary)
    }
}

/** 无结果时浮在时间线中间的卡片（原型 `.search-none.glass`）。 */
@Composable
fun V4ChatSearchNoneCard(modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Column(
        modifier
            .wrapContentWidth()
            .v4ComposerGlass(colors, RoundedCornerShape(20.dp))
            .padding(horizontal = 22.dp, vertical = 14.dp)
            .testTag("message-search-none"),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(2.dp),
    ) {
        Text(appString(R.string.v4_chat_search_none), style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.text)
        Text(appString(R.string.v4_chat_search_none_hint), style = V4Theme.typography.sm, color = colors.textSecondary)
    }
}

/**
 * 正文命中高亮（原型 `mark.hl` / `mark.hl.cur`）：普通命中为主色 22% 底；当前结果为主色实底 + 主色上的文字色。
 * 在已有样式（链接、@ 提及）之上叠加背景，不改文本。
 */
fun AnnotatedString.withV4SearchHighlights(query: String, current: Boolean, colors: V4Colors): AnnotatedString {
    val ranges = v4SearchHighlightRanges(text, query)
    if (ranges.isEmpty()) return this
    val builder = AnnotatedString.Builder(this)
    val style =
        if (current) {
            SpanStyle(background = colors.accent, color = colors.accentText)
        } else {
            SpanStyle(background = colors.accent.copy(alpha = 0.22f))
        }
    ranges.forEach { builder.addStyle(style, it.first, it.last + 1) }
    return builder.toAnnotatedString()
}

// endregion
