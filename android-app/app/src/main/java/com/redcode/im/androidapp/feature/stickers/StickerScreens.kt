package com.redcode.im.androidapp.feature.stickers

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.feature.settings.v4.V4AcctFootButton
import com.redcode.im.androidapp.feature.settings.v4.V4AcctNote
import com.redcode.im.androidapp.feature.settings.v4.V4AcctPill
import com.redcode.im.androidapp.feature.settings.v4.V4AcctScaffold
import com.redcode.im.androidapp.feature.settings.v4.V4StScaffold
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4BackButton
import com.redcode.im.androidapp.ui.v4.V4Button
import com.redcode.im.androidapp.ui.v4.V4ButtonKind
import com.redcode.im.androidapp.ui.v4.V4EmptyState
import com.redcode.im.androidapp.ui.v4.V4ErrorState
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Loading
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle

// v4 我的贴纸 / 贴纸商店 / 贴纸包详情（011 T031，iOS `V4MyStickersContent` 等；原型无对应设计，按 v4 设置子页版式）：
// 只换视图层，数据、增删与错误文案沿用三个 ViewModel；插桩标签与 v3 相同。

/** 我的贴纸：顶栏“贴纸商店”、操作 / 错误提示、加载 / 空态（去商店）/ 已添加的贴纸包分组（可移除）。 */
@Composable
fun MyStickersScreen(
    viewModel: MyStickersViewModel,
    onBack: () -> Unit,
    onOpenStore: () -> Unit,
    onOpenPack: (String) -> Unit = {},
) {
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    V4StScaffold(
        title = appString(R.string.my_stickers),
        onBack = onBack,
        modifier = Modifier.testTag("my-stickers-screen"),
        topBar = {
            V4TopBar(
                title = appString(R.string.my_stickers),
                style = V4TopBarStyle.Grouped,
                navigation = { V4BackButton(onBack, Modifier.testTag("my-stickers-back")) },
                actions = { V4RoundButton(onClick = onOpenStore, text = appString(R.string.sticker_store), modifier = Modifier.testTag("my-stickers-store")) },
            )
        },
    ) {
        state.operationMessage?.let { V4AcctNote(it, textTag = "my-stickers-message") }
        state.errorMessage?.let { V4AcctNote(it, warn = true, textTag = "my-stickers-error") }
        when (v4StickerListPhase(state.isLoading, state.packs.isEmpty())) {
            V4StickerListPhase.Loading ->
                V4Loading(Modifier.padding(top = 24.dp).testTag("my-stickers-loading"), text = appString(R.string.loading_stickers))
            V4StickerListPhase.Empty ->
                Column(Modifier.fillMaxWidth().testTag("my-stickers-empty"), horizontalAlignment = Alignment.CenterHorizontally) {
                    V4EmptyState(
                        title = appString(R.string.no_sticker_packs),
                        icon = R.drawable.v4_ic_sticker,
                        text = appString(R.string.add_sticker_pack_hint),
                    )
                    V4Button(
                        appString(R.string.browse_stickers),
                        onClick = onOpenStore,
                        modifier = Modifier.padding(bottom = 24.dp).testTag("my-stickers-empty-store"),
                        kind = V4ButtonKind.Secondary,
                    )
                }
            V4StickerListPhase.Content ->
                V4Section(footer = appString(R.string.my_stickers_description)) {
                    state.packs.forEachIndexed { index, pack ->
                        StickerPackRow(
                            pack = pack,
                            subtitle = v4MyStickerSubtitle(pack),
                            action = v4MyStickerAction(pack, state.removingIds),
                            divider = index > 0,
                            rowTag = "my-sticker-${pack.id}",
                            onClick = { onOpenPack(pack.id) },
                            onAction = { viewModel.removePack(pack) },
                        )
                    }
                }
        }
    }
}

/** 贴纸商店：搜索框、错误提示、加载 / 空态（目录为空或无匹配）/ 全部贴纸包分组（添加 / 移除）。 */
@Composable
fun StickerStoreScreen(
    viewModel: StickerStoreViewModel,
    onBack: () -> Unit,
    onOpenPack: (String) -> Unit,
) {
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    V4AcctScaffold(
        title = appString(R.string.sticker_store),
        onBack = onBack,
        modifier = Modifier.testTag("sticker-store-screen"),
        backTag = "sticker-store-back",
    ) {
        StickerSearchField(
            value = state.query,
            onValueChange = viewModel::onQueryChange,
            placeholder = appString(R.string.search_sticker_packs),
            modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 4.dp, bottom = 12.dp),
        )
        state.errorMessage?.let { V4AcctNote(it, warn = true, textTag = "sticker-store-error") }
        when (v4StickerStorePhase(state.isLoading, state.packs.isEmpty(), state.errorMessage)) {
            V4StickerListPhase.Loading ->
                V4Loading(Modifier.padding(top = 24.dp).testTag("sticker-store-loading"), text = appString(R.string.loading_stickers))
            V4StickerListPhase.Empty -> {
                val empty = v4StickerStoreEmpty(state.query)
                V4EmptyState(
                    title = appString(empty.title),
                    modifier = Modifier.testTag("sticker-store-empty"),
                    icon = empty.icon,
                    text = appString(empty.text),
                )
            }
            V4StickerListPhase.Content ->
                V4Section {
                    state.packs.forEachIndexed { index, pack ->
                        StickerPackRow(
                            pack = pack,
                            subtitle = v4StoreStickerSubtitle(pack),
                            action = v4StoreStickerAction(pack, state.mutatingIds),
                            divider = index > 0,
                            rowTag = "sticker-pack-${pack.id}",
                            onClick = { onOpenPack(pack.id) },
                            onAction = { viewModel.togglePack(pack) },
                        )
                    }
                }
            null -> Unit
        }
    }
}

/** 贴纸包详情：头部卡片（图标、名称、说明、套装标签）；已添加显示贴纸网格与“移除”，未添加显示说明与“添加”。 */
@Composable
fun StickerPackDetailScreen(
    viewModel: StickerPackDetailViewModel,
    onBack: () -> Unit,
) {
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    val colors = V4Theme.colors
    V4AcctScaffold(
        title = appString(R.string.sticker_pack),
        onBack = onBack,
        modifier = Modifier.testTag("sticker-pack-detail-screen"),
        backTag = "sticker-pack-detail-back",
    ) {
        when (v4StickerDetailPhase(state.isLoading, state.pack != null)) {
            V4StickerDetailPhase.Loading ->
                V4Loading(Modifier.padding(top = 24.dp).testTag("sticker-pack-detail-loading"), text = appString(R.string.loading_stickers))
            V4StickerDetailPhase.Missing ->
                Column(Modifier.fillMaxWidth().testTag("sticker-pack-detail-error"), horizontalAlignment = Alignment.CenterHorizontally) {
                    V4ErrorState(
                        title = state.errorMessage ?: appString(R.string.sticker_pack_not_found),
                        icon = R.drawable.v4_ic_sticker,
                    )
                    V4Button(
                        appString(R.string.retry),
                        onClick = viewModel::refresh,
                        modifier = Modifier.padding(bottom = 24.dp).testTag("sticker-pack-detail-retry"),
                    )
                }
            V4StickerDetailPhase.Content -> {
                val pack = state.pack ?: return@V4AcctScaffold
                Column(
                    Modifier
                        .padding(start = 16.dp, end = 16.dp, top = 8.dp, bottom = 14.dp)
                        .fillMaxWidth()
                        .background(colors.sectionBackground, V4Theme.shapes.md)
                        .padding(18.dp)
                        .testTag("sticker-pack-detail-header"),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.spacedBy(6.dp),
                ) {
                    StickerPackIcon(size = 64.dp, modifier = Modifier.padding(bottom = 4.dp))
                    Text(
                        pack.localizedName(),
                        style = V4Theme.typography.xl.copy(fontWeight = FontWeight.Bold),
                        color = colors.text,
                        textAlign = TextAlign.Center,
                        modifier = Modifier.testTag("sticker-pack-detail-name"),
                    )
                    pack.description?.takeIf { it.isNotBlank() }?.let { description ->
                        Text(description, style = V4Theme.typography.sm, color = colors.textSecondary, textAlign = TextAlign.Center)
                    }
                    if (pack.isSuite) {
                        Text(
                            appString(R.string.sticker_suite),
                            style = V4Theme.typography.xs.copy(fontWeight = FontWeight.SemiBold),
                            color = colors.accent,
                            modifier = Modifier.background(colors.accentSoft, CircleShape).padding(horizontal = 10.dp, vertical = 3.dp),
                        )
                    }
                }
                state.errorMessage?.let { V4AcctNote(it, warn = true, textTag = "sticker-pack-detail-error") }
                val label = appString(v4StickerDetailActionLabel(pack.isAdded, state.isMutating))
                if (pack.isAdded) {
                    V4Section(title = appString(R.string.sticker_list)) {
                        StickerGrid(pack, Modifier.testTag("sticker-pack-detail-grid"))
                    }
                    V4AcctFootButton(label, viewModel::togglePack, "sticker-pack-detail-remove", enabled = !state.isMutating, kind = V4ButtonKind.Danger)
                } else {
                    Text(
                        appString(R.string.add_sticker_pack_to_use),
                        style = V4Theme.typography.md,
                        color = colors.textSecondary,
                        textAlign = TextAlign.Center,
                        modifier = Modifier.fillMaxWidth().padding(horizontal = 32.dp, vertical = 12.dp).testTag("sticker-pack-detail-boundary"),
                    )
                    V4AcctFootButton(label, viewModel::togglePack, "sticker-pack-detail-add", enabled = !state.isMutating)
                }
            }
        }
    }
}

/** 贴纸包行（iOS `V4StickerPackRow`）：图标 44 + 名称 / 副标题 + 行尾胶囊（添加 = 主色实底，移除 = 危险浅底）。 */
@Composable
private fun StickerPackRow(
    pack: StickerPack,
    subtitle: V4StickerSubtitle?,
    action: V4StickerRowAction,
    divider: Boolean,
    rowTag: String,
    onClick: () -> Unit,
    onAction: () -> Unit,
) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val separator = colors.separator
    Row(
        Modifier
            .fillMaxWidth()
            .heightIn(min = 64.dp)
            .background(if (pressed) colors.bgHover else Color.Transparent)
            .drawBehind {
                if (divider) drawLine(separator, Offset(72.dp.toPx(), 0f), Offset(size.width, 0f), 1.dp.toPx())
            }
            .padding(horizontal = 14.dp, vertical = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Row(
            Modifier
                .weight(1f)
                .clickable(interaction, indication = null, role = Role.Button, onClick = onClick)
                .testTag(rowTag),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            StickerPackIcon(size = 44.dp)
            Column(Modifier.weight(1f)) {
                Text(
                    pack.localizedName(),
                    style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                    color = colors.text,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
                val text =
                    when (subtitle) {
                        is V4StickerSubtitle.Count -> appString(subtitle.res, subtitle.count)
                        is V4StickerSubtitle.Raw -> subtitle.text
                        null -> null
                    }
                if (text != null) {
                    Text(text, style = V4Theme.typography.sm, color = colors.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
            }
        }
        V4AcctPill(
            text = appString(v4StickerActionLabel(action)),
            onClick = onAction,
            modifier = Modifier.testTag(action.tag),
            primary = action.add,
            danger = !action.add,
            enabled = !action.busy,
            busy = action.busy,
        )
    }
}

/** 贴纸包图标：主色浅底圆角块 + 贴纸图标（v3 同样不加载包封面）。 */
@Composable
private fun StickerPackIcon(size: Dp, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Box(
        modifier.size(size).background(colors.accentSoft, RoundedCornerShape(size * 0.28f)),
        contentAlignment = Alignment.Center,
    ) {
        V4Icon(R.drawable.v4_ic_sticker, contentDescription = null, size = size * 0.5f, tint = colors.accent)
    }
}

/** 4 列贴纸网格：缩略图沿用 v3 的 [StickerThumbnail] 与图片缓存，最后一行空位补齐。 */
@Composable
private fun StickerGrid(pack: StickerPack, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Column(modifier.fillMaxWidth().padding(14.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        v4StickerGridRows(pack.items).forEach { row ->
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                row.forEach { item ->
                    Box(
                        Modifier.weight(1f).aspectRatio(1f).background(colors.controlTrack, RoundedCornerShape(12.dp)),
                        contentAlignment = Alignment.Center,
                    ) {
                        if (item != null) {
                            StickerThumbnail(item = item, modifier = Modifier.fillMaxSize().padding(6.dp), fallbackFontSize = 14.sp)
                        }
                    }
                }
            }
        }
    }
}

/** 贴纸包搜索框（版式同 `V4SearchField`）：输入框与清除钮带 v3 插桩标签。 */
@Composable
private fun StickerSearchField(
    value: String,
    onValueChange: (String) -> Unit,
    placeholder: String,
    modifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    val dimens = V4Theme.dimens
    val style = V4Theme.typography.md.copy(color = colors.text)
    Row(
        modifier
            .fillMaxWidth()
            .heightIn(min = dimens.searchHeight)
            .background(colors.controlTrack, RoundedCornerShape(dimens.searchRadius))
            .padding(horizontal = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        V4Icon(R.drawable.v4_ic_search, contentDescription = null, size = dimens.iconSm, tint = colors.textSecondary)
        Box(Modifier.weight(1f), contentAlignment = Alignment.CenterStart) {
            if (value.isEmpty()) Text(placeholder, style = style, color = colors.textSecondary, maxLines = 1)
            BasicTextField(
                value = value,
                onValueChange = onValueChange,
                singleLine = true,
                textStyle = style,
                cursorBrush = SolidColor(colors.accent),
                modifier = Modifier.fillMaxWidth().testTag("sticker-search"),
            )
        }
        if (value.isNotEmpty()) {
            Box(
                Modifier
                    .size(32.dp)
                    .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { onValueChange("") }
                    .testTag("sticker-search-clear"),
                contentAlignment = Alignment.Center,
            ) {
                V4Icon(R.drawable.v4_ic_x_circle, contentDescription = appString(R.string.clear), size = dimens.iconSm, tint = colors.textTertiary)
            }
        }
    }
}
