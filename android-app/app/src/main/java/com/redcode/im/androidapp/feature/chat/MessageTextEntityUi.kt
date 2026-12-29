package com.redcode.im.androidapp.feature.chat

import android.content.ActivityNotFoundException
import android.content.ClipData
import android.content.Context
import android.content.Intent
import androidx.core.net.toUri
import androidx.browser.customtabs.CustomTabColorSchemeParams
import androidx.browser.customtabs.CustomTabsIntent
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.ClipEntry
import androidx.compose.ui.platform.LocalClipboard
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.LinkAnnotation
import androidx.compose.ui.text.LinkInteractionListener
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextLayoutResult
import androidx.compose.ui.text.TextLinkStyles
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextDecoration
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.appString
import kotlinx.coroutines.launch
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.semantics.Role
import com.redcode.im.androidapp.ui.v4.V4OverlayHost
import com.redcode.im.androidapp.ui.v4.V4Sheet
import com.redcode.im.androidapp.ui.v4.V4Theme

/**
 * 聊天页正文片段的交互入口：点击链接应用内打开，点击邮箱/电话/卡号弹出操作；长按片段弹出操作（链接含“复制链接”）。
 * 由聊天页提供（[rememberChatTextEntityHost]），气泡通过 [LocalChatTextActions] 取用。
 */
@Stable
internal class ChatTextActions(
    val onEntityTap: (TextEntity) -> Unit,
    val onEntityLongPress: (TextEntity) -> Unit,
    val copyText: (String) -> Unit,
)

internal val LocalChatTextActions = staticCompositionLocalOf<ChatTextActions?> { null }

/**
 * 在「@所有人」高亮的基础上，把识别出的片段加上链接样式与点击（[LinkAnnotation.Clickable]）。
 * 链接样式与 mention 样式叠加，不改文本本身（复制/翻译不受影响）。
 */
internal fun buildMessageRichText(
    text: String,
    mentionHighlightColor: Color,
    mentionEnabled: Boolean,
    entities: List<TextEntity>,
    linkColor: Color,
    onEntityClick: ((TextEntity) -> Unit)?,
    /** v4：对方气泡用链接色不加下划线；己方气泡用当前文字色加下划线（保证浅色主色底上的对比度）。 */
    underline: Boolean = true,
    /** 本人的可被 @ 的 token（小写账号 / 昵称）：@到自己的片段同样高亮。 */
    selfMentionTokens: Set<String> = emptySet(),
    /** 024 FR-009：可点击的 @名字（已对应到成员）与点击回调（参数为被 @ 成员的 userId）；样式沿用 @ 高亮，不加链接样式。 */
    mentionSpans: List<MentionMembers.MentionSpan> = emptyList(),
    onMentionClick: ((String) -> Unit)? = null,
): AnnotatedString {
    val base = buildMentionAllHighlightedText(text, mentionHighlightColor, enabled = mentionEnabled, selfTokens = selfMentionTokens)
    val clickableEntities = if (onEntityClick == null) emptyList() else entities
    // 与链接 / 邮箱 / 电话 / 卡号片段重叠的 @ 区间让给片段本身。
    val clickableMentions =
        if (onMentionClick == null) {
            emptyList()
        } else {
            mentionSpans.filter { span -> clickableEntities.none { span.range.first < it.end && span.range.last + 1 > it.start } }
        }
    if (clickableEntities.isEmpty() && clickableMentions.isEmpty()) return base
    val linkStyles =
        TextLinkStyles(style = SpanStyle(color = linkColor, textDecoration = if (underline) TextDecoration.Underline else TextDecoration.None))
    return buildAnnotatedString {
        append(base)
        clickableMentions.forEach { span ->
            addLink(
                LinkAnnotation.Clickable(
                    tag = "mention:${span.range.first}",
                    linkInteractionListener = LinkInteractionListener { onMentionClick?.invoke(span.userId) },
                ),
                span.range.first,
                span.range.last + 1,
            )
        }
        clickableEntities.forEach { entity ->
            addLink(
                LinkAnnotation.Clickable(
                    tag = "${entity.type.wireName}:${entity.start}",
                    styles = linkStyles,
                    linkInteractionListener = LinkInteractionListener { onEntityClick?.invoke(entity) },
                ),
                entity.start,
                entity.end,
            )
        }
    }
}

/** 长按位置命中的片段；只在该字符的实际包围盒内才算命中（行尾空白处不算）。 */
internal fun textEntityAt(entities: List<TextEntity>, layout: TextLayoutResult, position: Offset): TextEntity? {
    if (entities.isEmpty()) return null
    val offset = layout.getOffsetForPosition(position)
    val textLength = layout.layoutInput.text.length
    return listOf(offset, offset - 1)
        .filter { it in 0 until textLength }
        .firstNotNullOfOrNull { index ->
            entities.firstOrNull { index >= it.start && index < it.end }
                ?.takeIf { layout.getBoundingBox(index).inflate(4f).contains(position) }
        }
}

/**
 * 长按检测放在 Initial 阶段：先于链接的点击处理看到手势；判定为长按后消费后续事件，
 * 链接点击因此被取消，避免“长按复制链接”时又打开链接。短按、滑动不受影响。
 */
internal fun Modifier.messageTextLongPress(onLongPress: (Offset) -> Unit): Modifier =
    pointerInput(onLongPress) {
        awaitPointerEventScope {
            while (true) {
                val downEvent = awaitPointerEvent(PointerEventPass.Initial)
                val down = downEvent.changes.firstOrNull { it.pressed && !it.previousPressed } ?: continue
                // 成员版 withTimeoutOrNull（AwaitPointerEventScope）：超时返回 null 即判定为长按。
                val endedEarly =
                    withTimeoutOrNull(viewConfiguration.longPressTimeoutMillis) {
                        var ended = false
                        while (!ended) {
                            val event = awaitPointerEvent(PointerEventPass.Initial)
                            val change = event.changes.firstOrNull { it.id == down.id }
                            ended = change == null || !change.pressed || change.isConsumed ||
                                (change.position - down.position).getDistance() > viewConfiguration.touchSlop
                        }
                        true
                    }
                if (endedEarly == null) {
                    onLongPress(down.position)
                    while (true) {
                        val event = awaitPointerEvent(PointerEventPass.Initial)
                        event.changes.forEach { it.consume() }
                        if (event.changes.none { it.pressed }) break
                    }
                }
            }
        }
    }

/** 聊天页持有的片段操作状态：当前弹层片段 + 打开/复制等系统交互（环境随重组更新）。 */
@Stable
internal class ChatTextEntityHost {
    var sheetEntity by mutableStateOf<TextEntity?>(null)
    internal var environment: TextEntityEnvironment? = null

    val actions =
        ChatTextActions(
            onEntityTap = { entity ->
                if (entity.type == TextEntityType.Url) environment?.openUrl(entity) else sheetEntity = entity
            },
            onEntityLongPress = { entity -> sheetEntity = entity },
            copyText = { text -> environment?.let { it.copy(text, it.copiedText) } },
        )
}

@Composable
internal fun rememberChatTextEntityHost(onToast: (String) -> Unit): ChatTextEntityHost {
    val host = remember { ChatTextEntityHost() }
    val context = LocalContext.current
    val clipboard = LocalClipboard.current
    val clipboardScope = rememberCoroutineScope()
    host.environment =
        TextEntityEnvironment(
            context = context,
            toolbarColor = V4Theme.colors.accent.toArgb(),
            copiedText = appString(R.string.message_text_copied),
            noBrowserText = appString(R.string.text_entity_no_browser_link_copied),
            noAppText = appString(R.string.text_entity_no_app_copied),
            onToast = onToast,
            onInviteLink = com.redcode.im.androidapp.feature.rooms.v4.LocalGroupInviteLinkOpener.current,
            setClipboard = { text ->
                clipboardScope.launch { clipboard.setClipEntry(ClipEntry(ClipData.newPlainText("plain text", text))) }
            },
        )
    return host
}

internal class TextEntityEnvironment(
    val context: Context,
    val toolbarColor: Int,
    val copiedText: String,
    val noBrowserText: String,
    val noAppText: String,
    val onToast: (String) -> Unit,
    val setClipboard: (String) -> Unit,
    /** 群邀请链接（`www.imchatly.com` / `a.imchatly.com` 的 `/g/<code>`）进应用内加群页；为空时按普通链接打开。 */
    val onInviteLink: ((String) -> Unit)? = null,
) {
    fun copy(text: String, toast: String) {
        setClipboard(text)
        onToast(toast)
    }

    /** 链接用 Custom Tabs 应用内打开；没有可用浏览器时复制链接并提示。只放行 http/https。 */
    fun openUrl(entity: TextEntity) {
        val uri = entity.uri ?: return
        if (!uri.startsWith("http://", ignoreCase = true) && !uri.startsWith("https://", ignoreCase = true)) return
        val inviteOpener = onInviteLink
        if (inviteOpener != null) {
            com.redcode.im.androidapp.feature.rooms.v4.V4InviteLinkCode.codeFromUrl(uri)?.let { code ->
                inviteOpener(code)
                return
            }
        }
        val intent =
            CustomTabsIntent.Builder()
                .setDefaultColorSchemeParams(CustomTabColorSchemeParams.Builder().setToolbarColor(toolbarColor).build())
                .setShowTitle(true)
                .setShareState(CustomTabsIntent.SHARE_STATE_ON)
                .build()
        try {
            intent.launchUrl(context, uri.toUri())
        } catch (_: ActivityNotFoundException) {
            copy(entity.text, noBrowserText)
        } catch (_: SecurityException) {
            copy(entity.text, noBrowserText)
        }
    }

    /** 拨号（ACTION_DIAL，不申请电话权限）/ 发邮件（ACTION_SENDTO mailto:）；无可处理应用时复制并提示。 */
    fun startExternal(entity: TextEntity) {
        val uri = entity.uri ?: return
        val action =
            when (entity.type) {
                TextEntityType.Phone -> Intent.ACTION_DIAL
                TextEntityType.Email -> Intent.ACTION_SENDTO
                else -> return
            }
        try {
            context.startActivity(Intent(action, uri.toUri()).apply { if (context !is android.app.Activity) addFlags(Intent.FLAG_ACTIVITY_NEW_TASK) })
        } catch (_: ActivityNotFoundException) {
            copy(entity.text, noAppText)
        } catch (_: SecurityException) {
            copy(entity.text, noAppText)
        }
    }
}

/** 片段操作弹层（标题显示片段内容）：url 打开/复制链接；email 复制/发邮件；phone 复制/拨打；card 复制。 */
@Composable
internal fun TextEntityActionSheetHost(host: ChatTextEntityHost) {
    val entity = host.sheetEntity ?: return
    val environment = host.environment ?: return
    val dismiss = { host.sheetEntity = null }
    val actions =
        buildList {
            when (entity.type) {
                TextEntityType.Url -> {
                    add(TextEntitySheetAction(appString(R.string.text_entity_open_link), "text-entity-open") { environment.openUrl(entity) })
                    add(TextEntitySheetAction(appString(R.string.text_entity_copy_link), "text-entity-copy") { environment.copy(entity.text, environment.copiedText) })
                }
                TextEntityType.Email -> {
                    add(TextEntitySheetAction(appString(R.string.text_entity_copy), "text-entity-copy") { environment.copy(entity.text, environment.copiedText) })
                    add(TextEntitySheetAction(appString(R.string.text_entity_send_email), "text-entity-email") { environment.startExternal(entity) })
                }
                TextEntityType.Phone -> {
                    add(TextEntitySheetAction(appString(R.string.text_entity_copy), "text-entity-copy") { environment.copy(entity.text, environment.copiedText) })
                    add(TextEntitySheetAction(appString(R.string.text_entity_call), "text-entity-call") { environment.startExternal(entity) })
                }
                TextEntityType.Card ->
                    add(TextEntitySheetAction(appString(R.string.text_entity_copy), "text-entity-copy") { environment.copy(entity.text, environment.copiedText) })
            }
        }
    val colors = V4Theme.colors
    // v4 底部弹层（全屏浮层，盖住输入栏）：标题显示片段内容，下方是分组卡片里的操作行。
    V4OverlayHost(onDismissed = dismiss) { visible, close ->
        V4Sheet(visible = visible, onDismiss = close) {
            Column(
                modifier =
                    Modifier
                        .fillMaxWidth()
                        .padding(start = 16.dp, end = 16.dp, top = 4.dp, bottom = 22.dp)
                        .testTag("text-entity-sheet-${entity.type.wireName}"),
            ) {
                Text(
                    entity.text,
                    style = V4Theme.typography.sm.copy(fontWeight = FontWeight.Medium),
                    color = colors.textSecondary,
                    textAlign = TextAlign.Center,
                    maxLines = 3,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.fillMaxWidth().padding(horizontal = 8.dp).testTag("text-entity-sheet-title"),
                )
                Spacer(Modifier.height(12.dp))
                Column(
                    modifier =
                        Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(12.dp))
                            .background(colors.bgSecondary),
                ) {
                    actions.forEachIndexed { index, action ->
                        val separator = colors.separator
                        Box(
                            modifier =
                                Modifier
                                    .fillMaxWidth()
                                    .heightIn(min = 52.dp)
                                    .drawBehind {
                                        if (index > 0) drawLine(separator, Offset(16.dp.toPx(), 0f), Offset(size.width, 0f), 1.dp.toPx())
                                    }
                                    .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) {
                                        action.onClick()
                                        close()
                                    }
                                    .padding(horizontal = 16.dp)
                                    .testTag(action.tag),
                            contentAlignment = androidx.compose.ui.Alignment.CenterStart,
                        ) {
                            Text(action.label, style = V4Theme.typography.md, color = colors.accent)
                        }
                    }
                }
            }
        }
    }
}

private class TextEntitySheetAction(
    val label: String,
    val tag: String,
    val onClick: () -> Unit,
)
