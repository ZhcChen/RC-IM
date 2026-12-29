package com.redcode.im.androidapp.feature.chat.v4

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.wrapContentSize
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.airbnb.lottie.compose.LottieAnimation
import com.airbnb.lottie.compose.LottieCompositionSpec
import com.airbnb.lottie.compose.rememberLottieAnimatable
import com.airbnb.lottie.compose.rememberLottieComposition
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.MessageLinkPreview
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme
import kotlin.math.cos
import kotlin.math.sin
import kotlin.random.Random

// v4 聊天页富消息视图（011 T027 第二部分 2b）：自绘表情图、大表情（Lottie 动效 + 点击粒子）、无气泡消息外壳
// （贴纸 / 大表情共用：名字胶囊、转发胶囊、时间胶囊）、链接预览卡片与输入框上方的预览条。

/** 自绘表情静态图（面板、快捷回应、表情回应）。不在目录里的字符回退为系统字形。 */
@Composable
fun V4EmojiGlyph(char: String, size: Dp, modifier: Modifier = Modifier) {
    val asset = V4EmojiCatalog.asset(char)
    if (asset != null) {
        Image(
            painter = painterResource(asset.drawable),
            contentDescription = char,
            modifier = modifier.size(size),
        )
    } else {
        Box(modifier.size(size), contentAlignment = Alignment.Center) {
            Text(char, fontSize = (size.value * 0.78f).sp)
        }
    }
}

// region 大表情

/** 点击粒子的字符（原型 `PARTICLE`）：爱心类飘心、庆祝类飘彩带，其余用表情本身。 */
private val V4BurstParticle =
    mapOf(
        "😍" to "❤️", "🥰" to "❤️", "😘" to "❤️", "❤️" to "❤️", "💕" to "❤️", "🥳" to "🎉", "🎉" to "🎉",
        "🤣" to "😂", "😂" to "😂", "🔥" to "🔥", "👍" to "👍", "👏" to "👏", "✨" to "✨", "⭐" to "⭐", "💯" to "💯", "😭" to "😭",
    )

/**
 * 单发大表情（原型 `.big-emoji`）：无气泡；1 个 120、2 个 88、3 个 72dp；进入时播放一遍动效（偏好关闭时静态）；
 * 点击重播并从表情位置向上散开粒子。
 */
@OptIn(ExperimentalFoundationApi::class)
@Composable
fun V4BigEmojiGlyphs(
    assets: List<V4EmojiAsset>,
    animate: Boolean,
    isSelf: Boolean,
    onTap: (() -> Unit)?,
    modifier: Modifier = Modifier,
    onLongPress: (() -> Unit)? = null,
) {
    val size = V4EmojiCatalog.bigEmojiSizeDp(assets.size).dp
    var playToken by remember { mutableIntStateOf(0) }
    var burstToken by remember { mutableIntStateOf(0) }
    val tapModifier =
        if (onTap == null) {
            Modifier
        } else {
            Modifier.combinedClickable(
                interactionSource = remember { MutableInteractionSource() },
                indication = null,
                role = Role.Button,
                onLongClick = onLongPress,
            ) {
                playToken += 1
                if (animate) burstToken += 1
                onTap()
            }
        }
    val scale = remember { Animatable(1f) }
    LaunchedEffect(playToken) {
        if (playToken == 0) return@LaunchedEffect
        // 原型 `big-tap`：420ms 弹一下（35% 处放大到 1.18）。
        scale.animateTo(1.18f, tween(150, easing = CubicBezierEasing(0.34f, 1.56f, 0.64f, 1f)))
        scale.animateTo(1f, tween(270))
    }
    Box(modifier.then(tapModifier), contentAlignment = Alignment.Center) {
        Row(
            Modifier.graphicsLayer {
                scaleX = scale.value
                scaleY = scale.value
            },
            horizontalArrangement = Arrangement.spacedBy(2.dp),
        ) {
            assets.forEach { asset ->
                if (animate) V4LottieEmoji(asset, size, playToken) else V4StaticBigEmoji(asset, size)
            }
        }
        if (burstToken > 0) {
            val particle = V4BurstParticle[assets.first().char] ?: assets.first().char
            V4EmojiBurst(particle = particle, token = burstToken, outgoing = isSelf)
        }
    }
}

@Composable
private fun V4StaticBigEmoji(asset: V4EmojiAsset, size: Dp) {
    Image(
        painter = painterResource(asset.bigDrawable),
        contentDescription = asset.char,
        contentScale = ContentScale.Fit,
        modifier = Modifier.size(size).testTag("big-emoji-static-${asset.codepoint}"),
    )
}

/** Lottie 大表情：组合未加载完时先显示静态大图；进入与每次点击各播放一遍（约 6 秒一圈），结束停在首帧静止姿态。 */
@Composable
private fun V4LottieEmoji(asset: V4EmojiAsset, size: Dp, playToken: Int) {
    val composition by rememberLottieComposition(LottieCompositionSpec.Asset(asset.lottieAsset))
    val animatable = rememberLottieAnimatable()
    LaunchedEffect(composition, playToken) {
        val loaded = composition ?: return@LaunchedEffect
        animatable.animate(loaded, iterations = 1)
        animatable.snapTo(loaded, progress = 0f)
    }
    val loaded = composition
    if (loaded == null) {
        V4StaticBigEmoji(asset, size)
    } else {
        LottieAnimation(
            composition = loaded,
            progress = { animatable.progress },
            modifier = Modifier.size(size).testTag("big-emoji-lottie-${asset.codepoint}"),
        )
    }
}

/** 点击粒子（原型 `burst`）：9 个粒子从中心向上方 120° 扇形散开，1.3 秒淡出。 */
@Composable
private fun V4EmojiBurst(particle: String, token: Int, outgoing: Boolean) {
    data class P(val tx: Float, val ty: Float, val rotation: Float, val scale: Float, val delayMs: Int)
    val particles =
        remember(token) {
            val random = Random(token * 7919 + particle.hashCode())
            val direction = if (outgoing) -1 else 1
            List(9) { i ->
                val angle = Math.toRadians(-150.0 + random.nextDouble() * 120.0)
                val dist = 90 + random.nextDouble() * 120
                P(
                    tx = (cos(angle) * dist + direction * 20).toFloat(),
                    ty = (sin(angle) * dist - 40).toFloat(),
                    rotation = (random.nextFloat() * 80f - 40f),
                    scale = 0.8f + random.nextFloat() * 0.6f,
                    delayMs = i * 40,
                )
            }
        }
    Box(Modifier.size(0.dp).wrapContentSize(unbounded = true), contentAlignment = Alignment.Center) {
        particles.forEach { p ->
            val progress = remember(token) { Animatable(0f) }
            LaunchedEffect(token) {
                kotlinx.coroutines.delay(p.delayMs.toLong())
                progress.animateTo(1f, tween(1300, easing = CubicBezierEasing(0.2f, 0.8f, 0.3f, 1f)))
            }
            Box(
                Modifier.graphicsLayer {
                    val t = progress.value
                    translationX = p.tx * t * density
                    translationY = p.ty * t * density
                    rotationZ = p.rotation * t
                    val s = 0.3f + (p.scale - 0.3f) * t
                    scaleX = s
                    scaleY = s
                    alpha = when {
                        t <= 0f -> 0f
                        t < 0.12f -> t / 0.12f
                        t < 0.7f -> 1f
                        else -> (1f - t) / 0.3f
                    }
                },
            ) { V4EmojiGlyph(particle, 28.dp) }
        }
    }
}

// endregion

// region 无气泡消息外壳

/** 无气泡消息上的半透明胶囊（原型 `.big-name` / `.big-meta`）。 */
@Composable
fun V4FloatingPill(modifier: Modifier = Modifier, content: @Composable () -> Unit) {
    Box(
        modifier
            .background(V4Theme.colors.systemPill, RoundedCornerShape(999.dp))
            .padding(horizontal = 8.dp, vertical = 3.dp),
        contentAlignment = Alignment.Center,
    ) { content() }
}

/**
 * 贴纸 / 大表情的外壳（原型 `.sticker-msg` / `.big-emoji`）：自上而下为发送者名胶囊（群聊组内首条）、
 * “转发自”胶囊、引用卡片、内容、时间胶囊、表情回应；己方靠右、对方靠左。
 */
@Composable
fun V4BubblelessMessage(
    isSelf: Boolean,
    senderName: String?,
    senderNameColor: Color,
    senderNameModifier: Modifier,
    forwardName: String?,
    quote: (@Composable () -> Unit)?,
    footer: @Composable (Color) -> Unit,
    reactions: (@Composable () -> Unit)?,
    modifier: Modifier = Modifier,
    content: @Composable () -> Unit,
) {
    Column(
        modifier,
        horizontalAlignment = if (isSelf) Alignment.End else Alignment.Start,
        verticalArrangement = Arrangement.spacedBy(3.dp),
    ) {
        if (senderName != null) {
            V4FloatingPill(senderNameModifier) {
                Text(
                    senderName,
                    style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
                    color = Color.White,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
        }
        if (forwardName != null) {
            V4FloatingPill {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    V4Icon(R.drawable.v4_ic_forward, contentDescription = null, size = 13.dp, tint = Color.White)
                    Text(
                        appString(R.string.v4_chat_forwarded_from, forwardName),
                        style = V4Theme.typography.xs,
                        color = Color.White,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
            }
        }
        quote?.invoke()
        content()
        V4FloatingPill { footer(Color.White) }
        reactions?.invoke()
    }
}

/** 贴纸图（原型 150px）：本地图未就绪时显示加载圈；下载失败显示占位与“重试”。 */
@Composable
fun V4StickerImage(
    bitmap: ImageBitmap?,
    loading: Boolean,
    failed: Boolean,
    onRetry: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    val label = appString(R.string.v4_sticker_message)
    Box(
        modifier
            .size(150.dp)
            .semantics { contentDescription = label },
        contentAlignment = Alignment.Center,
    ) {
        when {
            bitmap != null ->
                Image(bitmap = bitmap, contentDescription = null, contentScale = ContentScale.Fit, modifier = Modifier.size(150.dp))
            failed ->
                Column(
                    Modifier
                        .size(120.dp)
                        .background(colors.bg.copy(alpha = 0.85f), RoundedCornerShape(18.dp))
                        .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onRetry)
                        .testTag("sticker-retry"),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.Center,
                ) {
                    V4Icon(R.drawable.v4_ic_sticker, contentDescription = null, tint = colors.textSecondary, size = 32.dp)
                    Spacer(Modifier.height(4.dp))
                    Text(appString(R.string.retry), style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold), color = colors.accent)
                }
            else ->
                Box(Modifier.size(120.dp).background(colors.bg.copy(alpha = 0.5f), RoundedCornerShape(18.dp)), contentAlignment = Alignment.Center) {
                    if (loading) CircularProgressIndicator(Modifier.size(24.dp), strokeWidth = 2.dp, color = colors.accent)
                    else V4Icon(R.drawable.v4_ic_sticker, contentDescription = null, tint = colors.textTertiary, size = 32.dp)
                }
        }
    }
}

// endregion

// region 链接预览

/** 封面：经服务端取签名地址并缓存（[loadCover] 返回本地路径），解码失败或没有封面时不画图片。 */
@Composable
private fun rememberLinkPreviewCover(preview: MessageLinkPreview, loadCover: suspend (MessageLinkPreview) -> String?): ImageBitmap? {
    val path by produceState<String?>(initialValue = null, preview.imageKey, preview.draftImageUrl) {
        value = if (preview.imageKey == null && preview.draftImageUrl == null) null else loadCover(preview)
    }
    return com.redcode.im.androidapp.feature.chat.rememberAttachmentImage(path)
}

/**
 * 链接预览卡片（原型未画，按 Telegram 样式）：左侧 3dp 色条 + 浅底；站点名（强调色）、标题（600，最多 2 行）、
 * 描述（最多 3 行）；宽封面整宽放在下方，近方形小图放右侧缩略图。点卡片打开链接（同正文链接的应用内浏览）。
 */
@Composable
fun V4LinkPreviewCard(
    preview: MessageLinkPreview,
    palette: V4BubblePalette,
    loadCover: suspend (MessageLinkPreview) -> String?,
    onOpen: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val layout = v4LinkPreviewImageLayout(preview)
    val cover = if (layout == V4LinkPreviewImageLayout.None) null else rememberLinkPreviewCover(preview, loadCover)
    Row(
        modifier
            .height(IntrinsicSize.Min)
            .clip(RoundedCornerShape(topStart = 4.dp, topEnd = 8.dp, bottomEnd = 8.dp, bottomStart = 4.dp))
            .background(palette.accentSoft)
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onOpen)
            .testTag("link-preview-card"),
    ) {
        Box(Modifier.width(3.dp).fillMaxHeight().background(palette.accent))
        Column(Modifier.weight(1f, fill = false).padding(start = 8.dp, end = 8.dp, top = 5.dp, bottom = 6.dp)) {
            preview.displaySiteName?.let {
                Text(it, style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold), color = palette.accent, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
            preview.title?.let {
                Text(it, style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold), color = palette.text, maxLines = 2, overflow = TextOverflow.Ellipsis)
            }
            preview.description?.let {
                Text(it, style = V4Theme.typography.sm, color = palette.secondaryText, maxLines = 3, overflow = TextOverflow.Ellipsis)
            }
            if (layout == V4LinkPreviewImageLayout.Large && cover != null) {
                val ratio = (preview.imageWidth?.toFloat() ?: cover.width.toFloat()) / (preview.imageHeight?.toFloat() ?: cover.height.toFloat()).coerceAtLeast(1f)
                Image(
                    bitmap = cover,
                    contentDescription = null,
                    contentScale = ContentScale.Crop,
                    modifier = Modifier
                        .padding(top = 6.dp)
                        .fillMaxWidth()
                        .aspectRatio(ratio.coerceIn(1.2f, 2.4f))
                        .clip(RoundedCornerShape(6.dp))
                        .testTag("link-preview-cover"),
                )
            }
        }
        if (layout == V4LinkPreviewImageLayout.Thumbnail && cover != null) {
            Image(
                bitmap = cover,
                contentDescription = null,
                contentScale = ContentScale.Crop,
                modifier = Modifier
                    .padding(top = 6.dp, end = 6.dp, bottom = 6.dp)
                    .size(56.dp)
                    .clip(RoundedCornerShape(6.dp))
                    .testTag("link-preview-thumb"),
            )
        }
    }
}

/**
 * 输入框上方的链接预览条（原型 `.cbar` 同款玻璃条）：链接图标、标题与站点/描述、×（本条不带预览）。
 * 加载中显示“正在获取预览…”。
 */
@Composable
fun V4LinkPreviewComposerBar(
    draft: V4LinkPreviewDraft,
    loadCover: suspend (MessageLinkPreview) -> String?,
    onDismiss: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    val ready = draft as? V4LinkPreviewDraft.Ready
    if (ready == null && draft !is V4LinkPreviewDraft.Loading) return
    val shape = RoundedCornerShape(16.dp)
    Row(
        modifier
            .fillMaxWidth()
            .padding(horizontal = 10.dp, vertical = 4.dp)
            .v4ComposerGlass(colors, shape)
            .heightIn(min = 48.dp)
            .padding(start = 12.dp, end = 4.dp, top = 6.dp, bottom = 6.dp)
            .testTag("link-preview-bar"),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        V4Icon(R.drawable.v4_ic_link, contentDescription = null, tint = colors.accent, size = 22.dp)
        Spacer(Modifier.width(10.dp))
        Box(Modifier.width(2.dp).height(34.dp).background(colors.accent, RoundedCornerShape(1.dp)))
        Spacer(Modifier.width(8.dp))
        Column(Modifier.weight(1f)) {
            if (ready == null) {
                Text(appString(R.string.v4_link_preview_loading), style = V4Theme.typography.sm, color = colors.textSecondary, maxLines = 1)
            } else {
                val preview = ready.preview
                Text(
                    preview.title ?: preview.displaySiteName ?: preview.url,
                    style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
                    color = colors.accent,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
                Text(
                    preview.description ?: preview.displaySiteName ?: preview.url,
                    style = V4Theme.typography.sm,
                    color = colors.textSecondary,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
        }
        if (ready != null && v4LinkPreviewImageLayout(ready.preview) != V4LinkPreviewImageLayout.None) {
            val cover = rememberLinkPreviewCover(ready.preview, loadCover)
            if (cover != null) {
                Image(
                    bitmap = cover,
                    contentDescription = null,
                    contentScale = ContentScale.Crop,
                    modifier = Modifier.padding(start = 6.dp).size(36.dp).clip(RoundedCornerShape(6.dp)),
                )
            }
        }
        val removeLabel = appString(R.string.v4_link_preview_remove)
        Box(
            Modifier
                .size(36.dp)
                .clip(CircleShape)
                .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onDismiss)
                .semantics { contentDescription = removeLabel }
                .testTag("link-preview-dismiss"),
            contentAlignment = Alignment.Center,
        ) {
            V4Icon(R.drawable.v4_ic_close, contentDescription = null, tint = colors.textSecondary, size = 18.dp)
        }
    }
}

// endregion
