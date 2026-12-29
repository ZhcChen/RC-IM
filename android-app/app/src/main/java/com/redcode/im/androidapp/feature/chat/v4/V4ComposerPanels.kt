package com.redcode.im.androidapp.feature.chat.v4

import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.dropShadow
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.shadow.Shadow
import androidx.compose.ui.layout.boundsInWindow
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.DpOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.StickerItem
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.feature.stickers.StickerThumbnail
import com.redcode.im.androidapp.feature.stickers.localizedLabel
import com.redcode.im.androidapp.feature.stickers.localizedName
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme
import kotlin.math.abs
import kotlin.math.sin
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

// v4 输入区面板（011 T027 第二部分 2b）：表情 / 贴纸面板（原型 `.epanel` / `.sp-panel`）、附件底部面板
// （原型 `.att-sheet`）、录音覆盖层（原型 `.rec`）。只负责画，业务沿用 ChatDetailViewModel 与 v3 选择器。

enum class V4ComposerTab { Emoji, Sticker }

private const val EMOJI_COLUMNS = 8
private const val STICKER_COLUMNS = 4

/** 原型 `.ep-tabs`：居中的两个胶囊页签，选中为主色浅底。 */
@Composable
private fun V4PanelTabs(tab: V4ComposerTab, onTab: (V4ComposerTab) -> Unit) {
    val colors = V4Theme.colors
    Row(
        Modifier.fillMaxWidth().padding(top = 8.dp, bottom = 4.dp),
        horizontalArrangement = Arrangement.spacedBy(6.dp, Alignment.CenterHorizontally),
    ) {
        listOf(V4ComposerTab.Emoji to R.string.v4_emoji_tab, V4ComposerTab.Sticker to R.string.v4_sticker_tab).forEach { (value, label) ->
            val selected = tab == value
            Text(
                appString(label),
                style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
                color = if (selected) colors.accent else colors.textSecondary,
                modifier = Modifier
                    .clip(RoundedCornerShape(999.dp))
                    .background(if (selected) colors.accentSoft else Color.Transparent)
                    .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Tab) { onTab(value) }
                    .padding(horizontal = 14.dp, vertical = 5.dp)
                    .testTag(if (value == V4ComposerTab.Emoji) "composer-tab-emoji" else "composer-tab-sticker"),
            )
        }
    }
}

@Composable
private fun V4PanelSectionTitle(text: String, modifier: Modifier = Modifier) {
    Text(
        text,
        style = V4Theme.typography.xs.copy(fontWeight = FontWeight.SemiBold),
        color = V4Theme.colors.textSecondary,
        modifier = modifier.padding(start = 6.dp, top = 10.dp, bottom = 4.dp),
    )
}

/** 分类 / 贴纸包快捷栏的小圆钮（选中为主色浅底）。 */
@Composable
private fun V4PanelJumpChip(selected: Boolean, description: String, onClick: () -> Unit, modifier: Modifier = Modifier, content: @Composable () -> Unit) {
    val colors = V4Theme.colors
    Box(
        modifier
            .size(36.dp)
            .clip(RoundedCornerShape(10.dp))
            .background(if (selected) colors.accentSoft else Color.Transparent)
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onClick)
            .semantics { contentDescription = description },
        contentAlignment = Alignment.Center,
    ) { content() }
}

private sealed interface PanelRow {
    val key: String

    data class Title(override val key: String, val text: String) : PanelRow

    data class Emojis(override val key: String, val cells: List<V4EmojiAsset>) : PanelRow

    data class Stickers(override val key: String, val cells: List<Pair<StickerPack, StickerItem>>) : PanelRow
}

/**
 * 表情 / 贴纸面板（原型 `.epanel`，高 300、底色、顶部分隔线）。
 * - 表情：快捷栏（最近 + 三个分类）、“最近使用”、按分类的 8 列网格、右下角玻璃退格键；
 * - 贴纸：贴纸包栏（最近 + 各包首图 + 添加）、“最近使用”、按包的 4 列网格、“添加贴纸”。
 */
@Composable
fun V4EmojiStickerPanel(
    tab: V4ComposerTab,
    onTab: (V4ComposerTab) -> Unit,
    recentEmoji: List<V4EmojiAsset>,
    onEmoji: (String) -> Unit,
    onBackspace: () -> Unit,
    stickerPacks: List<StickerPack>,
    recentStickers: List<Pair<StickerPack, StickerItem>>,
    loadingStickers: Boolean,
    canSendSticker: Boolean,
    onSticker: (StickerPack, StickerItem) -> Unit,
    onAddStickers: (() -> Unit)?,
    modifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    Box(
        modifier
            .fillMaxWidth()
            .height(300.dp)
            .background(colors.bg)
            .testTag("emoji-panel"),
    ) {
        Box(Modifier.fillMaxWidth().height(1.dp).background(colors.separator))
        Column(Modifier.fillMaxSize()) {
            V4PanelTabs(tab, onTab)
            when (tab) {
                V4ComposerTab.Emoji -> V4EmojiGrid(recentEmoji, onEmoji)
                V4ComposerTab.Sticker -> V4StickerGrid(stickerPacks, recentStickers, loadingStickers, canSendSticker, onSticker, onAddStickers)
            }
        }
        if (tab == V4ComposerTab.Emoji) {
            val label = appString(R.string.v4_emoji_backspace)
            Box(
                Modifier
                    .align(Alignment.BottomEnd)
                    .padding(end = 14.dp, bottom = 16.dp)
                    .size(52.dp, 44.dp)
                    .v4ComposerGlass(colors, RoundedCornerShape(22.dp))
                    .clip(RoundedCornerShape(22.dp))
                    .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onBackspace)
                    .semantics { contentDescription = label }
                    .testTag("emoji-backspace"),
                contentAlignment = Alignment.Center,
            ) { V4Icon(R.drawable.v4_ic_backspace, contentDescription = null, tint = colors.text) }
        }
    }
}

@Composable
private fun V4EmojiGrid(recent: List<V4EmojiAsset>, onEmoji: (String) -> Unit) {
    val listState = rememberLazyListState()
    val scope = rememberCoroutineScope()
    val titles =
        mapOf(
            V4EmojiCategory.Smileys to appString(R.string.v4_emoji_cat_smileys),
            V4EmojiCategory.People to appString(R.string.v4_emoji_cat_people),
            V4EmojiCategory.Symbols to appString(R.string.v4_emoji_cat_symbols),
        )
    val recentTitle = appString(R.string.v4_emoji_recent)
    val rows =
        remember(recent, titles) {
            buildList<PanelRow> {
                if (recent.isNotEmpty()) {
                    add(PanelRow.Title("t-recent", recentTitle))
                    recent.chunked(EMOJI_COLUMNS).forEachIndexed { i, chunk -> add(PanelRow.Emojis("r-recent-$i", chunk)) }
                }
                V4EmojiCatalog.sections.forEach { (category, assets) ->
                    add(PanelRow.Title("t-${category.name}", titles.getValue(category)))
                    assets.chunked(EMOJI_COLUMNS).forEachIndexed { i, chunk -> add(PanelRow.Emojis("r-${category.name}-$i", chunk)) }
                }
            }
        }
    val jumps =
        listOf("t-recent" to recentTitle) + V4EmojiCatalog.sections.map { (category, _) -> "t-${category.name}" to titles.getValue(category) }
    val firstVisibleKey = rows.getOrNull(listState.firstVisibleItemIndex)?.key
    val activeSection = rows.take(listState.firstVisibleItemIndex + 1).lastOrNull { it is PanelRow.Title }?.key ?: firstVisibleKey
    Row(Modifier.fillMaxWidth().padding(horizontal = 12.dp), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
        jumps.forEachIndexed { index, (key, title) ->
            val target = rows.indexOfFirst { it.key == key }
            if (target < 0) return@forEachIndexed
            V4PanelJumpChip(
                selected = activeSection == key,
                description = title,
                onClick = { scope.launch { listState.animateScrollToItem(target) } },
                modifier = Modifier.testTag("emoji-jump-$index"),
            ) {
                if (key == "t-recent") {
                    V4Icon(R.drawable.v4_ic_clock, contentDescription = null, size = 20.dp, tint = V4Theme.colors.textSecondary)
                } else {
                    val sample = V4EmojiCatalog.sections.first { "t-${it.first.name}" == key }.second.first()
                    V4EmojiGlyph(sample.char, 22.dp)
                }
            }
        }
    }
    LazyColumn(state = listState, modifier = Modifier.fillMaxSize(), contentPadding = PaddingValues(start = 8.dp, end = 8.dp, bottom = 64.dp)) {
        items(rows, key = { it.key }) { row ->
            when (row) {
                is PanelRow.Title -> V4PanelSectionTitle(row.text)
                is PanelRow.Emojis ->
                    Row(Modifier.fillMaxWidth()) {
                        row.cells.forEach { asset ->
                            V4EmojiCell(asset, onEmoji, Modifier.weight(1f))
                        }
                        repeat(EMOJI_COLUMNS - row.cells.size) { Spacer(Modifier.weight(1f)) }
                    }
                is PanelRow.Stickers -> Unit
            }
        }
    }
}

@Composable
private fun V4EmojiCell(asset: V4EmojiAsset, onEmoji: (String) -> Unit, modifier: Modifier) {
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val scale by animateFloatAsState(if (pressed) 1.15f else 1f, tween(120), label = "emoji-cell")
    Box(
        modifier
            .aspectRatio(1f)
            .clip(RoundedCornerShape(12.dp))
            .background(if (pressed) V4Theme.colors.bgHover else Color.Transparent)
            .clickable(interaction, indication = null, role = Role.Button) { onEmoji(asset.char) }
            .semantics { contentDescription = asset.char }
            .testTag("emoji-item-${asset.codepoint}"),
        contentAlignment = Alignment.Center,
    ) {
        V4EmojiGlyph(asset.char, 34.dp, Modifier.graphicsLayer { scaleX = scale; scaleY = scale })
    }
}

@Composable
private fun V4StickerGrid(
    packs: List<StickerPack>,
    recent: List<Pair<StickerPack, StickerItem>>,
    loading: Boolean,
    enabled: Boolean,
    onSticker: (StickerPack, StickerItem) -> Unit,
    onAddStickers: (() -> Unit)?,
) {
    val colors = V4Theme.colors
    val listState = rememberLazyListState()
    val scope = rememberCoroutineScope()
    val recentTitle = appString(R.string.v4_emoji_recent)
    val packNames = packs.map { it.localizedName() }
    val rows =
        remember(packs, recent, recentTitle, packNames) {
            buildList<PanelRow> {
                if (recent.isNotEmpty()) {
                    add(PanelRow.Title("t-recent", recentTitle))
                    recent.chunked(STICKER_COLUMNS).forEachIndexed { i, chunk -> add(PanelRow.Stickers("r-recent-$i", chunk)) }
                }
                packs.forEachIndexed { packIndex, pack ->
                    if (pack.items.isEmpty()) return@forEachIndexed
                    add(PanelRow.Title("t-pack-${pack.id}", packNames[packIndex]))
                    pack.items.map { pack to it }.chunked(STICKER_COLUMNS).forEachIndexed { i, chunk -> add(PanelRow.Stickers("r-${pack.id}-$i", chunk)) }
                }
            }
        }
    val activeSection = rows.take(listState.firstVisibleItemIndex + 1).lastOrNull { it is PanelRow.Title }?.key
    LazyRow(
        Modifier.fillMaxWidth().testTag("sticker-pack-bar"),
        contentPadding = PaddingValues(horizontal = 12.dp),
        horizontalArrangement = Arrangement.spacedBy(4.dp),
    ) {
        val recentIndex = rows.indexOfFirst { it.key == "t-recent" }
        if (recentIndex >= 0) {
            item(key = "jump-recent") {
                V4PanelJumpChip(activeSection == "t-recent", recentTitle, { scope.launch { listState.animateScrollToItem(recentIndex) } }) {
                    V4Icon(R.drawable.v4_ic_clock, contentDescription = null, size = 20.dp, tint = colors.textSecondary)
                }
            }
        }
        items(packs.filter { it.items.isNotEmpty() }, key = { "jump-${it.id}" }) { pack ->
            val target = rows.indexOfFirst { it.key == "t-pack-${pack.id}" }
            V4PanelJumpChip(activeSection == "t-pack-${pack.id}", pack.localizedName(), { if (target >= 0) scope.launch { listState.animateScrollToItem(target) } }, Modifier.testTag("sticker-pack-${pack.id}")) {
                StickerThumbnail(item = pack.items.first(), modifier = Modifier.size(30.dp), fallbackFontSize = 9.sp)
            }
        }
        if (onAddStickers != null) {
            item(key = "jump-add") {
                V4PanelJumpChip(false, appString(R.string.v4_sticker_add), onAddStickers, Modifier.testTag("sticker-add")) {
                    V4Icon(R.drawable.v4_ic_plus, contentDescription = null, size = 20.dp, tint = colors.textSecondary)
                }
            }
        }
    }
    if (rows.isEmpty()) {
        Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
            if (loading) {
                CircularProgressIndicator(Modifier.size(24.dp), strokeWidth = 2.dp, color = colors.accent)
            } else {
                Text(appString(R.string.v4_sticker_empty), style = V4Theme.typography.sm, color = colors.textSecondary)
            }
        }
        return
    }
    LazyColumn(state = listState, modifier = Modifier.fillMaxSize().testTag("sticker-panel"), contentPadding = PaddingValues(start = 8.dp, end = 8.dp, bottom = 16.dp)) {
        items(rows, key = { it.key }) { row ->
            when (row) {
                is PanelRow.Title -> V4PanelSectionTitle(row.text)
                is PanelRow.Stickers ->
                    Row(Modifier.fillMaxWidth().padding(bottom = 4.dp), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                        row.cells.forEach { (pack, item) ->
                            val label = item.localizedLabel()
                            Box(
                                Modifier
                                    .weight(1f)
                                    .aspectRatio(1f)
                                    .clip(RoundedCornerShape(12.dp))
                                    .clickable(enabled = enabled, role = Role.Button) { onSticker(pack, item) }
                                    .semantics { contentDescription = label }
                                    .testTag("sticker-item-${item.id}"),
                                contentAlignment = Alignment.Center,
                            ) {
                                StickerThumbnail(item = item, modifier = Modifier.fillMaxSize().padding(6.dp), fallbackFontSize = 11.sp)
                            }
                        }
                        repeat(STICKER_COLUMNS - row.cells.size) { Spacer(Modifier.weight(1f)) }
                    }
                is PanelRow.Emojis -> Unit
            }
        }
        if (onAddStickers != null) {
            item(key = "add-more") {
                Row(
                    Modifier
                        .fillMaxWidth()
                        .padding(top = 8.dp)
                        .clip(RoundedCornerShape(12.dp))
                        .background(colors.bgSecondary)
                        .clickable(onClick = onAddStickers)
                        .padding(vertical = 12.dp),
                    horizontalArrangement = Arrangement.Center,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    V4Icon(R.drawable.v4_ic_plus, contentDescription = null, size = 18.dp, tint = colors.accent)
                    Spacer(Modifier.width(6.dp))
                    Text(appString(R.string.v4_sticker_add), style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold), color = colors.accent)
                }
            }
        }
    }
}

// region 附件面板

enum class V4AttachTab { Gallery, File, Poll }

/**
 * 附件底部面板（原型 `.att-sheet`）：圆角 22 的底色面板、把手、标题行（相册页签右侧“原图”单选）、内容，
 * 底部悬浮玻璃页签栏（相册 / 文件 / 投票，投票只在群聊有权限时出现）。
 * 相册页沿用现有能力：拍照、录像、系统相册选择（原型的最近照片网格需要读取相册权限，v3 未申请，暂不做）。
 */
@Composable
fun BoxScope.V4AttachSheet(
    visible: Boolean,
    onDismiss: () -> Unit,
    canCreatePoll: Boolean,
    enabled: Boolean,
    sendOriginal: Boolean,
    onSendOriginalChange: (Boolean) -> Unit,
    onPickGallery: () -> Unit,
    onTakePhoto: () -> Unit,
    onRecordVideo: () -> Unit,
    onPickFile: () -> Unit,
    onCreatePoll: () -> Unit,
    /** 当前会话能否发起投票（加密模式等不可用时为 false，投票页显示原因与“重新加载”）。 */
    pollAvailable: Boolean = true,
    onRetryPoll: () -> Unit = {},
    /** 011 T052：文件页“以文件形式发送图片”（原图、不压缩，按文件消息发送）。 */
    onPickImageAsFile: () -> Unit = {},
) {
    val colors = V4Theme.colors
    var tab by remember { mutableStateOf(V4AttachTab.Gallery) }
    LaunchedEffect(visible) { if (visible) tab = V4AttachTab.Gallery }
    BackHandler(enabled = visible, onBack = onDismiss)
    AnimatedVisibility(visible, Modifier.matchParentSize(), enter = fadeIn(tween(180)), exit = fadeOut(tween(200))) {
        Box(
            Modifier
                .fillMaxSize()
                .background(colors.overlay)
                .clickable(remember { MutableInteractionSource() }, indication = null, onClick = onDismiss)
                .testTag("attach-sheet-dim"),
        )
    }
    AnimatedVisibility(
        visible,
        Modifier.align(Alignment.BottomCenter),
        enter = slideInVertically(tween(300)) { it },
        exit = slideOutVertically(tween(240)) { it },
    ) {
        val shape = RoundedCornerShape(topStart = 22.dp, topEnd = 22.dp)
        Box(
            Modifier
                .fillMaxWidth()
                .dropShadow(shape, Shadow(radius = 30.dp, color = Color.Black.copy(alpha = 0.15f), offset = DpOffset(0.dp, (-8).dp)))
                .background(colors.bg, shape)
                .clip(shape)
                .clickable(remember { MutableInteractionSource() }, indication = null) {}
                .navigationBarsPadding()
                .testTag("composer-more-panel"),
        ) {
            Column(Modifier.fillMaxWidth().padding(bottom = 96.dp)) {
                Box(
                    Modifier
                        .padding(top = 8.dp, bottom = 2.dp)
                        .size(38.dp, 5.dp)
                        .background(colors.badgeMuted, RoundedCornerShape(3.dp))
                        .align(Alignment.CenterHorizontally),
                )
                Row(Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 6.dp, bottom = 10.dp), verticalAlignment = Alignment.CenterVertically) {
                    Text(
                        appString(
                            when (tab) {
                                V4AttachTab.Gallery -> R.string.v4_attach_photos_title
                                V4AttachTab.File -> R.string.v4_attach_files_title
                                V4AttachTab.Poll -> R.string.v4_attach_poll_title
                            },
                        ),
                        style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold),
                        color = colors.text,
                        modifier = Modifier.weight(1f),
                    )
                    if (tab == V4AttachTab.Gallery) V4OriginalToggle(sendOriginal, enabled, onSendOriginalChange)
                }
                when (tab) {
                    V4AttachTab.Gallery -> V4AttachGallery(enabled, onPickGallery, onTakePhoto, onRecordVideo)
                    V4AttachTab.File -> V4AttachFiles(enabled, onPickFile, onPickImageAsFile)
                    V4AttachTab.Poll -> V4AttachPoll(v4AttachPollState(pollAvailable, editing = false, uploading = !enabled), onCreatePoll, onRetryPoll)
                }
            }
            val tabs = listOfNotNull(
                Triple(V4AttachTab.Gallery, R.drawable.v4_ic_image, R.string.v4_attach_tab_gallery),
                Triple(V4AttachTab.File, R.drawable.v4_ic_file, R.string.v4_attach_tab_file),
                Triple(V4AttachTab.Poll, R.drawable.v4_ic_poll, R.string.v4_attach_tab_poll).takeIf { canCreatePoll },
            )
            Row(
                Modifier
                    .align(Alignment.BottomCenter)
                    .padding(start = 12.dp, end = 12.dp, bottom = 16.dp)
                    .fillMaxWidth()
                    .height(60.dp)
                    .v4ComposerGlass(colors, RoundedCornerShape(30.dp))
                    .padding(4.dp)
                    .testTag("attach-tabs"),
            ) {
                tabs.forEach { (value, icon, label) ->
                    val selected = tab == value
                    Column(
                        Modifier
                            .weight(1f)
                            .fillMaxSize()
                            .clip(RoundedCornerShape(26.dp))
                            .background(if (selected) colors.accentSoft else Color.Transparent)
                            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Tab) { tab = value }
                            .testTag("attach-tab-${value.name.lowercase()}"),
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.Center,
                    ) {
                        V4Icon(icon, contentDescription = null, tint = if (selected) colors.accent else colors.text)
                        Text(appString(label), style = TextStyle(fontSize = 10.5.sp, fontWeight = FontWeight.SemiBold), color = if (selected) colors.accent else colors.text)
                    }
                }
            }
        }
    }
}

/** 原型 `.orig`：圆形单选 + “原图”，选中时主色粗边。 */
@Composable
private fun V4OriginalToggle(checked: Boolean, enabled: Boolean, onChange: (Boolean) -> Unit) {
    val colors = V4Theme.colors
    Row(
        Modifier
            .clip(RoundedCornerShape(999.dp))
            .clickable(enabled = enabled, role = Role.Checkbox) { onChange(!checked) }
            .padding(horizontal = 6.dp, vertical = 4.dp)
            .testTag("composer-original-image-switch"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        Box(
            Modifier
                .size(18.dp)
                .border(if (checked) 5.dp else 1.6.dp, if (checked) colors.accent else colors.badgeMuted, CircleShape),
        )
        Text(appString(R.string.v4_attach_original), style = V4Theme.typography.sm, color = if (checked) colors.accent else colors.textSecondary)
    }
}

@Composable
private fun V4AttachGallery(enabled: Boolean, onPickGallery: () -> Unit, onTakePhoto: () -> Unit, onRecordVideo: () -> Unit) {
    val colors = V4Theme.colors
    Row(Modifier.fillMaxWidth().padding(horizontal = 2.dp), horizontalArrangement = Arrangement.spacedBy(2.dp)) {
        V4AttachTile(R.drawable.v4_ic_camera, appString(R.string.take_photo), dark = true, enabled = enabled, onClick = onTakePhoto, modifier = Modifier.weight(1f).testTag("camera-photo"))
        V4AttachTile(R.drawable.v4_ic_video, appString(R.string.record_video), dark = true, enabled = enabled, onClick = onRecordVideo, modifier = Modifier.weight(1f).testTag("camera-video"))
        V4AttachTile(R.drawable.v4_ic_image, appString(R.string.v4_attach_tab_gallery), dark = false, enabled = enabled, onClick = onPickGallery, modifier = Modifier.weight(1f).testTag("pick-image"))
    }
    V4AttachCell(R.drawable.v4_ic_image, appString(R.string.v4_attach_choose_gallery), appString(R.string.v4_attach_choose_gallery_hint), enabled, onPickGallery, Modifier.padding(top = 8.dp).testTag("pick-image-row"))
    Spacer(Modifier.height(4.dp))
    Box(Modifier.fillMaxWidth().height(1.dp).padding(start = 70.dp).background(colors.separator))
}

@Composable
private fun V4AttachTile(icon: Int, label: String, dark: Boolean, enabled: Boolean, onClick: () -> Unit, modifier: Modifier) {
    val colors = V4Theme.colors
    Column(
        modifier
            .aspectRatio(1f)
            .background(if (dark) Color(0xFF1C1C1E) else colors.accentSoft)
            .clickable(enabled = enabled, role = Role.Button, onClick = onClick),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(6.dp, Alignment.CenterVertically),
    ) {
        V4Icon(icon, contentDescription = null, tint = if (dark) Color.White else colors.accent, size = 28.dp)
        Text(label, style = V4Theme.typography.xs, color = if (dark) Color.White else colors.accent, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

/** 原型 `.cell.accent`：主色图标 + 主色文字的单行。 */
@Composable
private fun V4AttachCell(icon: Int, label: String, subtitle: String?, enabled: Boolean, onClick: () -> Unit, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Row(
        modifier
            .fillMaxWidth()
            .clickable(enabled = enabled, role = Role.Button, onClick = onClick)
            .heightIn(min = 52.dp)
            .padding(horizontal = 16.dp, vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Box(Modifier.size(38.dp), contentAlignment = Alignment.Center) { V4Icon(icon, contentDescription = null, tint = colors.accent) }
        Spacer(Modifier.width(16.dp))
        Column(Modifier.weight(1f)) {
            Text(label, style = V4Theme.typography.md, color = colors.accent)
            if (subtitle != null) Text(subtitle, style = V4Theme.typography.xs, color = colors.textSecondary)
        }
    }
}

@Composable
private fun V4AttachFiles(enabled: Boolean, onPickFile: () -> Unit, onPickImageAsFile: () -> Unit) {
    V4AttachCell(R.drawable.v4_ic_folder, appString(R.string.v4_attach_pick_file), null, enabled, onPickFile, Modifier.testTag("pick-attachment"))
    // 原型 `.att-files` 第二行：图片 / 视频不压缩，按文件消息发送（保留原图与原文件名）。
    // “最近文件”分组不做：本机没有已发送 / 已下载文件的索引，系统文件选择器自带“最近”。
    V4AttachCell(R.drawable.v4_ic_image, appString(R.string.v4_t052_attach_image_as_file), null, enabled, onPickImageAsFile, Modifier.testTag("pick-image-as-file"))
}

/**
 * 投票页（iOS 收尾同款）：说明 + “发起投票”主按钮；投票暂不可用时按钮置灰，下方是“重新加载”胶囊与原因提示。
 */
@Composable
private fun V4AttachPoll(state: V4AttachPollState, onCreatePoll: () -> Unit, onRetryPoll: () -> Unit) {
    val colors = V4Theme.colors
    Column(Modifier.fillMaxWidth().padding(horizontal = 16.dp)) {
        Text(appString(R.string.v4_attach_poll_hint), style = V4Theme.typography.sm, color = colors.textSecondary)
        Spacer(Modifier.height(12.dp))
        Text(
            appString(R.string.poll_create),
            style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
            color = Color.White,
            textAlign = TextAlign.Center,
            modifier = Modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(14.dp))
                .background(if (state.createEnabled) colors.accent else colors.badgeMuted)
                .clickable(enabled = state.createEnabled, role = Role.Button, onClick = onCreatePoll)
                .padding(vertical = 13.dp)
                .testTag("create-poll"),
        )
        if (state.showRetry) {
            Row(Modifier.fillMaxWidth().padding(top = 12.dp), verticalAlignment = Alignment.CenterVertically) {
                V4ChatChip(
                    text = appString(R.string.poll_retry),
                    icon = R.drawable.v4_ic_refresh,
                    onClick = onRetryPoll,
                    modifier = Modifier.testTag("retry-poll-availability"),
                )
                // v3-poll-unavailable：说明当前会话为何不能发起投票，不改变会话安全模式。
                Text(
                    appString(R.string.poll_unavailable_short),
                    style = V4Theme.typography.sm,
                    color = colors.textSecondary,
                    maxLines = 2,
                    modifier = Modifier.weight(1f).padding(start = 10.dp).testTag("poll-unavailable-hint"),
                )
            }
        }
    }
}

// endregion

// region 录音

/** 录音覆盖层的三个目标（原型 `.rec-t`：左取消、右转文字；原生端在中间加“锁定”）。 */
enum class V4VoiceZone { Cancel, Lock, Transcribe }

/**
 * 录音覆盖层（原型 `.rec`）：底部渐变遮罩；上方三个 76dp 圆形目标（手指移入时放大并变色）；提示胶囊；
 * 底部玻璃信息条（闪烁红点、时长、波形）；右下 92dp 主色麦克风 + 音量光圈（拖到取消时变红）。
 * 锁定后：目标只剩取消 / 转文字（可点），提示变为“已锁定”，麦克风变为发送键。
 */
@Composable
fun BoxScope.V4VoiceRecordingOverlay(
    startedAtMillis: Long?,
    hotZone: V4VoiceZone?,
    locked: Boolean,
    onZoneBounds: (V4VoiceZone, Rect?) -> Unit,
    onCancel: () -> Unit,
    onTranscribe: () -> Unit,
    onSendLocked: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    var now by remember { mutableLongStateOf(android.os.SystemClock.uptimeMillis()) }
    LaunchedEffect(startedAtMillis) {
        while (startedAtMillis != null) {
            now = android.os.SystemClock.uptimeMillis()
            delay(100)
        }
    }
    val elapsed = startedAtMillis?.let { now - it } ?: 0L
    val t = elapsed / 1000f
    val amp = 0.35f + abs(sin(t * 5.3f)) * 0.45f
    Box(modifier.matchParentSize().testTag("voice-recording-overlay")) {
        Box(
            Modifier
                .matchParentSize()
                .background(
                    Brush.verticalGradient(
                        0f to Color.Transparent,
                        0.38f to colors.bg.copy(alpha = 0.4f),
                        0.58f to colors.bg.copy(alpha = 0.86f),
                        1f to colors.bg.copy(alpha = 0.96f),
                    ),
                ),
        )
        Row(
            Modifier.align(Alignment.BottomCenter).padding(start = 30.dp, end = 30.dp, bottom = 190.dp).fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
        ) {
            V4VoiceTarget(V4VoiceZone.Cancel, R.drawable.v4_ic_trash, null, appString(R.string.cancel), hotZone == V4VoiceZone.Cancel, danger = true, onBounds = onZoneBounds, onClick = onCancel, modifier = Modifier.testTag("voice-cancel-send"))
            if (!locked) {
                V4VoiceTarget(V4VoiceZone.Lock, R.drawable.v4_ic_lock, null, appString(R.string.v4_voice_lock), hotZone == V4VoiceZone.Lock, danger = false, onBounds = onZoneBounds, onClick = null, modifier = Modifier.testTag("voice-lock"))
            } else {
                onZoneBounds(V4VoiceZone.Lock, null)
            }
            V4VoiceTarget(V4VoiceZone.Transcribe, null, appString(R.string.v4_voice_text_glyph), appString(R.string.voice_to_text), hotZone == V4VoiceZone.Transcribe, danger = false, onBounds = onZoneBounds, onClick = onTranscribe, modifier = Modifier.testTag("voice-transcribe"))
        }
        Text(
            appString(if (locked) R.string.v4_voice_locked else R.string.v4_voice_hint),
            style = V4Theme.typography.sm,
            color = colors.textSecondary,
            textAlign = TextAlign.Center,
            modifier = Modifier
                .align(Alignment.BottomCenter)
                .padding(bottom = 292.dp, start = 16.dp, end = 16.dp)
                .dropShadow(RoundedCornerShape(999.dp), Shadow(radius = 10.dp, color = Color.Black.copy(alpha = 0.08f), offset = DpOffset(0.dp, 2.dp)))
                .background(colors.bg, RoundedCornerShape(999.dp))
                .padding(horizontal = 12.dp, vertical = 6.dp)
                .testTag("voice-release-hint"),
        )
        Row(
            Modifier
                .align(Alignment.BottomStart)
                .navigationBarsPadding()
                .padding(start = 14.dp, end = 110.dp, bottom = 30.dp)
                .fillMaxWidth()
                .height(44.dp)
                .v4ComposerGlass(colors, RoundedCornerShape(22.dp))
                .padding(horizontal = 14.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            val blink = rememberInfiniteTransition(label = "rec-dot")
            val dotAlpha by blink.animateFloat(1f, 0.2f, infiniteRepeatable(tween(500), RepeatMode.Reverse), label = "rec-dot-alpha")
            Box(Modifier.size(10.dp).graphicsLayer { alpha = dotAlpha }.background(colors.danger, CircleShape))
            Text(
                v4RecordingClock(elapsed),
                style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold, fontFeatureSettings = "tnum"),
                color = colors.text,
                modifier = Modifier.width(60.dp).testTag("voice-recording-duration"),
            )
            Row(Modifier.weight(1f).height(24.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(2.dp)) {
                repeat(22) { i ->
                    val fraction = ((4f + abs(sin(t * 6f + i * 0.7f)) * 14f * amp) / 18f).coerceIn(0.15f, 1f)
                    Box(
                        Modifier
                            .width(3.dp)
                            .height(18.dp)
                            .graphicsLayer { scaleY = fraction }
                            .background(colors.accent, RoundedCornerShape(2.dp)),
                    )
                }
            }
        }
        val micColor = if (hotZone == V4VoiceZone.Cancel) colors.danger else colors.accent
        val sendLabel = appString(R.string.v4_voice_send)
        Box(
            Modifier
                .align(Alignment.BottomEnd)
                .navigationBarsPadding()
                .padding(end = 6.dp, bottom = 8.dp)
                .size(92.dp),
            contentAlignment = Alignment.Center,
        ) {
            Box(Modifier.size(120.dp).graphicsLayer { scaleX = 1f + amp * 0.6f * 0.6f; scaleY = scaleX }.background(micColor.copy(alpha = 0.22f), CircleShape))
            Box(
                Modifier
                    .size(92.dp)
                    .dropShadow(CircleShape, Shadow(radius = 24.dp, color = micColor.copy(alpha = 0.45f), offset = DpOffset(0.dp, 8.dp)))
                    .background(micColor, CircleShape)
                    .then(
                        if (locked) {
                            Modifier
                                .clip(CircleShape)
                                .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onSendLocked)
                                .semantics { contentDescription = sendLabel }
                                .testTag("voice-send-locked")
                        } else {
                            Modifier
                        },
                    ),
                contentAlignment = Alignment.Center,
            ) {
                V4Icon(if (locked) R.drawable.v4_ic_send else R.drawable.v4_ic_mic, contentDescription = null, tint = Color.White, size = 34.dp)
            }
        }
    }
}

@Composable
private fun V4VoiceTarget(
    zone: V4VoiceZone,
    icon: Int?,
    glyph: String?,
    label: String,
    hot: Boolean,
    danger: Boolean,
    onBounds: (V4VoiceZone, Rect?) -> Unit,
    onClick: (() -> Unit)?,
    modifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    val scale by animateFloatAsState(if (hot) 1.18f else 1f, tween(160), label = "rec-target")
    val background = if (hot) (if (danger) colors.danger else colors.accent) else colors.bg
    val content = if (hot) Color.White else colors.textSecondary
    Column(
        modifier
            .onGloballyPositioned { onBounds(zone, it.boundsInWindow()) }
            .graphicsLayer { scaleX = scale; scaleY = scale }
            .size(76.dp)
            .dropShadow(CircleShape, Shadow(radius = 16.dp, color = Color.Black.copy(alpha = 0.12f), offset = DpOffset(0.dp, 4.dp)))
            .background(background, CircleShape)
            .clip(CircleShape)
            .then(if (onClick != null) Modifier.clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onClick) else Modifier),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(2.dp, Alignment.CenterVertically),
    ) {
        if (icon != null) V4Icon(icon, contentDescription = null, tint = content)
        if (glyph != null) Text(glyph, style = TextStyle(fontSize = 22.sp, lineHeight = 24.sp, fontWeight = FontWeight.Bold), color = content)
        Text(label, style = TextStyle(fontSize = 11.sp), color = content, maxLines = 1)
    }
}

// endregion
