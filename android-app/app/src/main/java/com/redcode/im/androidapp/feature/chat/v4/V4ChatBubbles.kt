package com.redcode.im.androidapp.feature.chat.v4

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.dropShadow
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.compositeOver
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawOutline
import androidx.compose.ui.graphics.shadow.Shadow
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.DpOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.theme.V4Tokens
import com.redcode.im.androidapp.ui.v4.V4BackButton
import com.redcode.im.androidapp.ui.v4.V4Colors
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4TopBar

/**
 * v4 聊天页的视觉部件（011 T027，原型 `shared/components.css` 的消息区域与 `mobile/app.css` 的聊天页）：
 * 壁纸、日期 / 系统胶囊、未读分隔线、带尾巴的气泡外形与配色、引用卡片、转发来源、顶栏。
 * 这里只管外观，消息数据、动作和 v3 面板仍由 `ChatDetailScreen` 与 `ChatDetailViewModel` 提供。
 */

/** 气泡里各类文字的颜色（己方 / 对方、浅 / 深色）。 */
@Immutable
data class V4BubblePalette(
    val background: Color,
    val text: Color,
    /** 时间、状态、“已编辑”。 */
    val meta: Color,
    /** 引用 / 转发 / 语音 / 文件图标底等强调色：对方用主色，己方用气泡辅助色。 */
    val accent: Color,
    val accentSoft: Color,
    val secondaryText: Color,
    /** 正文可点击片段：对方用链接色；己方用当前文字色加下划线。 */
    val link: Color,
    val linkUnderline: Boolean,
)

/**
 * 原型配色：对方气泡 `--bubble-in` / 正文色 / `--bubble-in-meta`；己方气泡 `--bubble-out` / `--bubble-out-meta`，
 * 深色主题下己方气泡是主色实底，正文与引用名用白色。
 */
fun v4BubblePalette(colors: V4Colors, isSelf: Boolean): V4BubblePalette =
    if (isSelf) {
        val text = if (colors.isDark) Color.White else colors.text
        val accent = if (colors.isDark) Color.White else colors.bubbleOutMeta
        V4BubblePalette(
            background = colors.bubbleOut,
            text = text,
            meta = colors.bubbleOutMeta,
            accent = accent,
            accentSoft = colors.bubbleOutMeta.copy(alpha = colors.bubbleOutMeta.alpha * 0.14f),
            secondaryText = text.copy(alpha = 0.72f),
            link = text,
            linkUnderline = true,
        )
    } else {
        V4BubblePalette(
            background = colors.bubbleIn,
            text = colors.text,
            meta = colors.bubbleInMeta,
            accent = colors.accent,
            accentSoft = colors.accentSoft,
            secondaryText = colors.textSecondary,
            link = colors.link,
            linkUnderline = false,
        )
    }

/** 气泡圆角 18dp；带尾巴的一组末条，尾巴一侧的下角收成 4dp（原型 `.bubble.tail`）。 */
fun v4BubbleShape(isSelf: Boolean, tail: Boolean): RoundedCornerShape {
    val r = V4Tokens.Radius.Bubble
    val small = 4.dp
    return RoundedCornerShape(
        topStart = r,
        topEnd = r,
        bottomEnd = if (isSelf && tail) small else r,
        bottomStart = if (!isSelf && tail) small else r,
    )
}

/**
 * 气泡底：投影 + 底色 + 尾巴（原型 `.bubble.tail::before`，宽 10 高 16、向外伸出 6dp 的弧形小角）。
 * [tail] 为 false 或媒体气泡（[drawTail] = false）时只画圆角底。
 */
fun Modifier.v4BubbleBackground(
    color: Color,
    isSelf: Boolean,
    tail: Boolean,
    shadow: V4Tokens.Shadow,
    drawTail: Boolean = tail,
): Modifier {
    val shape = v4BubbleShape(isSelf, tail)
    return this
        .dropShadow(shape, Shadow(radius = shadow.blur, color = shadow.color, spread = shadow.spread, offset = DpOffset(shadow.offsetX, shadow.offsetY)))
        .drawBehind {
            if (drawTail) {
                val w = 10.dp.toPx()
                val h = 16.dp.toPx()
                val out = 6.dp.toPx()
                val top = size.height - h
                val path = Path()
                if (isSelf) {
                    // M0 0 V16 H10 C5 14 1 10 0 0 Z（向右伸出）
                    val x = size.width - (w - out)
                    path.moveTo(x, top)
                    path.lineTo(x, top + h)
                    path.lineTo(x + w, top + h)
                    path.cubicTo(x + w * 0.5f, top + h * 0.875f, x + w * 0.1f, top + h * 0.625f, x, top)
                } else {
                    // M10 0 V16 H0 C5 14 9 10 10 0 Z（向左伸出）
                    val x = -out
                    path.moveTo(x + w, top)
                    path.lineTo(x + w, top + h)
                    path.lineTo(x, top + h)
                    path.cubicTo(x + w * 0.5f, top + h * 0.875f, x + w * 0.9f, top + h * 0.625f, x + w, top)
                }
                path.close()
                drawPath(path, color)
            }
        }
        .background(color, shape)
}

/**
 * 聊天壁纸（原型 `.wallpaper`）：135° 三色渐变 + 每 120dp 平铺的四个圆点纹样。
 * 用户在 v3 聊天设置里选了自定义背景色时由调用方改用纯色，不走这里。
 */
fun Modifier.v4ChatWallpaper(
    colors: V4Colors,
    wallpaperId: String = com.redcode.im.androidapp.ui.v4.V4Appearance.DEFAULT_WALLPAPER_ID,
): Modifier {
    // 011 T030：外观页“聊天背景”。渐变取头像色（原型 `--av-6/5/2/3`，深浅色相同），纯色取次级底色。
    val option = com.redcode.im.androidapp.feature.settings.v4.V4ChatWallpaperOption.fromPersisted(wallpaperId)
    option.avatarGradient?.let { index ->
        val gradient = V4Tokens.AvatarGradients[index]
        return drawBehind { drawRect(Brush.verticalGradient(gradient.colors)) }
    }
    if (option == com.redcode.im.androidapp.feature.settings.v4.V4ChatWallpaperOption.Plain) return background(colors.bgSecondary)
    return v4ClassicWallpaper(colors)
}

private fun Modifier.v4ClassicWallpaper(colors: V4Colors): Modifier =
    drawBehind {
        val stops = V4Tokens.Wallpaper.Stops
        // CSS 135°：从左上到右下。
        drawRect(
            Brush.linearGradient(
                colorStops = arrayOf(stops[0] to colors.wallpaperA, stops[1] to colors.wallpaperB, stops[2] to colors.wallpaperC),
                start = Offset.Zero,
                end = Offset(size.width, size.height),
            ),
        )
        val tile = V4Tokens.Wallpaper.PatternTile.toPx()
        var y = 0f
        while (y < size.height) {
            var x = 0f
            while (x < size.width) {
                V4Tokens.Wallpaper.PatternDots.forEach { dot ->
                    drawCircle(colors.wallpaperPattern, radius = dot.radius.toPx(), center = Offset(x + tile * dot.x, y + tile * dot.y))
                }
                x += tile
            }
            y += tile
        }
    }

/**
 * 日期 / 系统消息胶囊（原型 `.date-pill` / `.system-pill`）：半透明深底白字，居中。
 * [actionText] 非空时在正文后追加一个可点的加粗入口（群公告“已更新”系统消息的“查看”）。
 */
@Composable
fun V4TimelinePill(
    text: String,
    modifier: Modifier = Modifier,
    textModifier: Modifier = Modifier,
    actionText: String? = null,
    onAction: (() -> Unit)? = null,
    actionModifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    Box(modifier = modifier.fillMaxWidth().padding(vertical = 6.dp), contentAlignment = Alignment.Center) {
        if (actionText == null || onAction == null) {
            Text(
                text,
                style = V4Theme.typography.sm.copy(fontWeight = FontWeight.Medium),
                color = Color.White,
                textAlign = TextAlign.Center,
                modifier = textModifier
                    .padding(horizontal = 24.dp)
                    .background(colors.systemPill, RoundedCornerShape(999.dp))
                    .padding(horizontal = 10.dp, vertical = 3.dp),
            )
        } else {
            Row(
                modifier = Modifier
                    .padding(horizontal = 24.dp)
                    .background(colors.systemPill, RoundedCornerShape(999.dp))
                    .padding(start = 10.dp, end = 4.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Text(
                    text,
                    style = V4Theme.typography.sm.copy(fontWeight = FontWeight.Medium),
                    color = Color.White,
                    textAlign = TextAlign.Center,
                    modifier = textModifier.weight(1f, fill = false).padding(vertical = 3.dp),
                )
                Text(
                    actionText,
                    style = V4Theme.typography.sm.copy(fontWeight = FontWeight.Bold),
                    color = Color.White,
                    modifier = actionModifier
                        .clip(RoundedCornerShape(999.dp))
                        .clickable(role = Role.Button, onClick = onAction)
                        .padding(horizontal = 6.dp, vertical = 3.dp),
                )
            }
        }
    }
}

/** 未读分隔线（原型 `.unread-sep`）：横贯全宽的半透明条，“以下为新消息”。 */
@Composable
fun V4UnreadSeparator(modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Text(
        appString(R.string.v4_chat_unread_separator),
        style = V4Theme.typography.sm.copy(fontWeight = FontWeight.Medium),
        color = colors.textSecondary,
        textAlign = TextAlign.Center,
        modifier = modifier
            .fillMaxWidth()
            .padding(top = 8.dp, bottom = 2.dp)
            .background(colors.bg.copy(alpha = 0.78f))
            .padding(vertical = 4.dp)
            .testTag("unread-separator"),
    )
}

/** 引用卡片（原型 `.quote`）：左侧 3dp 色条、浅底，发送者名 600，正文单行省略。 */
@Composable
fun V4QuoteCard(
    senderName: String,
    text: String,
    palette: V4BubblePalette,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    Row(
        modifier = modifier
            .height(IntrinsicSize.Min)
            .clip(RoundedCornerShape(topStart = 4.dp, topEnd = 6.dp, bottomEnd = 6.dp, bottomStart = 4.dp))
            .background(palette.accentSoft)
            .clickable(remember { MutableInteractionSource() }, indication = null, onClick = onClick),
    ) {
        Box(Modifier.width(3.dp).fillMaxHeight().background(palette.accent))
        Column(Modifier.padding(start = 8.dp, end = 8.dp, top = 3.dp, bottom = 3.dp)) {
            Text(
                senderName,
                style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
                color = palette.accent,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
            val (quoteText, quoteEmoji) = rememberV4InlineEmojiText(androidx.compose.ui.text.AnnotatedString(text))
            Text(
                quoteText,
                inlineContent = quoteEmoji,
                style = V4Theme.typography.sm,
                color = palette.secondaryText,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
        }
    }
}

/** 转发来源（原型 `.fwd`）：转发图标 + “转发自 名字”。 */
@Composable
fun V4ForwardHeader(name: String, palette: V4BubblePalette, modifier: Modifier = Modifier) {
    Row(modifier = modifier, verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
        V4Icon(R.drawable.v4_ic_forward, contentDescription = null, size = 14.dp, tint = palette.accent)
        Text(
            appString(R.string.v4_chat_forwarded_from, name),
            style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
            color = palette.accent,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
    }
}

/** 发送失败时气泡外侧的重发按钮（原型 `.retry`）：28dp 红底白色感叹号。 */
@Composable
fun V4RetryButton(onClick: () -> Unit, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    val label = appString(R.string.send_failed_retry)
    Box(
        modifier = modifier
            .size(28.dp)
            .background(colors.danger, CircleShape)
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onClick)
            .semantics { contentDescription = label },
        contentAlignment = Alignment.Center,
    ) {
        V4Icon(R.drawable.v4_ic_alert, contentDescription = null, size = 20.dp, tint = Color.White)
    }
}

/** 群聊里对方消息旁的头像位：一组消息只有最后一条显示头像，其余留空占位。 */
val V4MessageAvatarSize: Dp = 34.dp

/**
 * 聊天页顶栏（原型 `.topbar.chat-head`）：返回 + 其它会话未读数、居中的标题与副标题（点按进资料）、
 * 右侧头像（点按进资料）。副标题：私聊为在线状态（在线时主色），群聊为成员数。
 */
@Composable
fun V4ChatTopBar(
    title: String,
    subtitle: String?,
    subtitleAccent: Boolean,
    muted: Boolean,
    backUnreadLabel: String?,
    onBack: () -> Unit,
    onOpenInfo: () -> Unit,
    avatar: @Composable () -> Unit,
    modifier: Modifier = Modifier,
    subtitleModifier: Modifier = Modifier,
    /** 011 T046：连接状态（等待网络 / 连接中），有值时替换副标题（原型 `small.conn`）。 */
    connectionText: String? = null,
) {
    val colors = V4Theme.colors
    val infoLabel = appString(R.string.v4_chat_open_info)
    V4TopBar(
        title = null,
        modifier = modifier,
        bordered = true,
        navigation = {
            V4BackButton(onClick = onBack, count = backUnreadLabel, modifier = Modifier.testTag("chat-back"))
        },
        actions = {
            Box(
                Modifier
                    .size(V4Theme.dimens.roundButtonTouch)
                    .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onOpenInfo)
                    .testTag("chat-actions-more")
                    .semantics { contentDescription = infoLabel },
                contentAlignment = Alignment.Center,
            ) {
                avatar()
            }
        },
        center = {
            Column(
                modifier = Modifier
                    .clickable(remember { MutableInteractionSource() }, indication = null, onClick = onOpenInfo)
                    .testTag("chat-header-title"),
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(3.dp)) {
                    Text(
                        title,
                        style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                        color = colors.text,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.weight(1f, fill = false),
                    )
                    if (muted) V4Icon(R.drawable.v4_ic_mute, contentDescription = null, size = 16.dp, tint = colors.textTertiary)
                }
                if (connectionText != null) {
                    V4ConnectionStatusLabel(
                        text = connectionText,
                        style = V4Theme.typography.sm,
                        color = colors.textSecondary,
                        spinnerSize = 11.dp,
                        gap = 6.dp,
                    )
                } else if (subtitle != null) {
                    Text(
                        subtitle,
                        style = V4Theme.typography.sm,
                        color = if (subtitleAccent) colors.accent else colors.textSecondary,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = subtitleModifier,
                    )
                }
            }
        },
    )
}

/** 输入栏圆钮（原型 `.cbtn.glass`）：44dp 玻璃圆钮；[filled] 为主色实心（有文字时的发送键）。 */
@Composable
fun V4ComposerRoundButton(
    icon: Int,
    contentDescription: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    filled: Boolean = false,
    selected: Boolean = false,
    enabled: Boolean = true,
) {
    val colors = V4Theme.colors
    val shape = CircleShape
    val tint =
        when {
            filled -> Color.White
            selected -> colors.accent
            else -> colors.text
        }
    Box(
        modifier = modifier
            .size(44.dp)
            .then(
                if (filled) {
                    Modifier
                        .dropShadow(shape, Shadow(radius = 6.dp, color = Color.Black.copy(alpha = 0.12f), offset = DpOffset(0.dp, 2.dp)))
                        .background(if (enabled) colors.accent else colors.badgeMuted, shape)
                } else {
                    Modifier.v4ComposerGlass(colors, shape)
                },
            )
            .clip(shape)
            .clickable(remember { MutableInteractionSource() }, indication = null, enabled = enabled, role = Role.Button, onClick = onClick)
            .semantics { this.contentDescription = contentDescription },
        contentAlignment = Alignment.Center,
    ) {
        V4Icon(icon, contentDescription = null, tint = tint)
    }
}

/**
 * 输入栏玻璃（原型 `.cbtn.glass` / `.cinput.glass`）：压在壁纸上。消息列表在输入栏上方结束、不从它下面滚过，
 * 所以用不取样的玻璃底（底色 80% 叠在壁纸上 + 描边 + 轻投影），不做实时模糊。
 */
fun Modifier.v4ComposerGlass(colors: V4Colors, shape: Shape): Modifier =
    this
        .dropShadow(shape, Shadow(radius = 10.dp, color = Color.Black.copy(alpha = if (colors.isDark) 0.35f else 0.10f), offset = DpOffset(0.dp, 3.dp)))
        .background(colors.glassTint.compositeOver(colors.wallpaperB), shape)
        .drawBehind {
            val outline = shape.createOutline(size, layoutDirection, this)
            drawOutline(outline, colors.glassBorder, style = Stroke(1.dp.toPx()))
        }

/** 气泡内与正文同行的辅助文字（“已编辑”、时间）字号：原型 11.5px。 */
val V4BubbleMetaFontSize = 11.5.sp
