package com.redcode.im.androidapp.ui.v4.shell

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.foundation.gestures.detectHorizontalDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.unit.IntOffset
import androidx.compose.foundation.layout.offset
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.feature.chat.v4.v4ChatWallpaper
import com.redcode.im.androidapp.feature.settings.v4.V4ChatWallpaperOption
import com.redcode.im.androidapp.feature.settings.v4.V4FontSlider
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.theme.V4Tokens
import com.redcode.im.androidapp.ui.v4.V4Accents
import com.redcode.im.androidapp.ui.v4.V4Appearance
import com.redcode.im.androidapp.ui.v4.V4BackButton
import com.redcode.im.androidapp.ui.v4.V4Check
import com.redcode.im.androidapp.ui.v4.V4FontScale
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4ThemeMode
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle
import com.redcode.im.androidapp.ui.v4.v4Colors

/**
 * 外观设置（设置 → 外观，原型 `settings/appearance`，011 T030）：主题卡片（浅 / 深 / 跟随系统）、9 主色、
 * 聊天字号（预览气泡 + 4 档滑杆）、聊天背景 6 种、大表情动效、链接预览显示（本机）与发送（服务端，v3 服务端隐藏）。
 * 改动立即写入本机偏好并作用到整个外壳。
 */
@Composable
fun V4AppearanceScreen(
    appearance: V4Appearance,
    onThemeMode: (V4ThemeMode) -> Unit,
    onAccent: (String) -> Unit,
    onFontScale: (V4FontScale) -> Unit,
    onBack: () -> Unit,
    onBigEmojiAnimation: (Boolean) -> Unit = {},
    onLinkPreviewDisplay: (Boolean) -> Unit = {},
    onWallpaper: (String) -> Unit = {},
    /** 服务端“发送链接预览”；null 表示服务端不支持（隐藏该行）。 */
    linkPreviewSend: Boolean? = null,
    onLinkPreviewSend: (Boolean) -> Unit = {},
) {
    V4ShellChrome {
        val colors = V4Theme.colors
        Column(Modifier.fillMaxSize().background(colors.groupedBackground).testTag("v4-appearance-screen")) {
            V4TopBar(
                title = appString(R.string.v4_appearance),
                style = V4TopBarStyle.Grouped,
                navigation = { V4BackButton(onClick = onBack, modifier = Modifier.testTag("v4-appearance-back")) },
            )
            Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).navigationBarsPadding()) {
                V4Section(title = appString(R.string.v4_appearance_theme)) {
                    Row(Modifier.fillMaxWidth().padding(12.dp).testTag("v4-appearance-theme"), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                        V4ThemeMode.entries.forEach { mode ->
                            ThemeCard(mode, appearance.accentId, selected = mode == appearance.themeMode, onClick = { onThemeMode(mode) }, modifier = Modifier.weight(1f))
                        }
                    }
                }
                V4Section(title = appString(R.string.v4_appearance_accent), footer = appString(R.string.v4_appearance_accent_footer)) {
                    V4Tokens.Accents.chunked(3).forEach { row ->
                        Row(Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 6.dp)) {
                            row.forEach { accent ->
                                val selected = accent.id == appearance.accentId
                                val swatch = if (colors.isDark) accent.dark.accent else accent.light.accent
                                Column(
                                    Modifier
                                        .weight(1f)
                                        .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { onAccent(accent.id) }
                                        .padding(vertical = 4.dp)
                                        .testTag("v4-appearance-accent-${accent.id}"),
                                    horizontalAlignment = Alignment.CenterHorizontally,
                                    verticalArrangement = Arrangement.spacedBy(6.dp),
                                ) {
                                    Box(
                                        Modifier
                                            .size(40.dp)
                                            .then(if (selected) Modifier.border(2.dp, swatch, CircleShape).padding(4.dp) else Modifier)
                                            .background(swatch, CircleShape),
                                        contentAlignment = Alignment.Center,
                                    ) {
                                        if (selected) V4Icon(R.drawable.v4_ic_check, contentDescription = null, size = 16.dp, tint = Color.White)
                                    }
                                    Text(appString(V4Accents.nameRes(accent.id)), style = V4Theme.typography.xs, color = if (selected) colors.text else colors.textSecondary, maxLines = 1)
                                }
                            }
                        }
                    }
                }
                V4Section(title = appString(R.string.v4_appearance_font)) {
                    Column(
                        Modifier
                            .fillMaxWidth()
                            .clipToBounds()
                            .v4ChatWallpaper(colors, appearance.wallpaperId)
                            .padding(12.dp)
                            .testTag("v4-appearance-font-sample"),
                        verticalArrangement = Arrangement.spacedBy(6.dp),
                    ) {
                        PreviewBubble(appString(R.string.v4_appearance_preview_in), outgoing = false)
                        PreviewBubble(appString(R.string.v4_appearance_preview_out), outgoing = true)
                    }
                    Row(Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 4.dp), verticalAlignment = Alignment.CenterVertically) {
                        Text("A", style = V4Theme.typography.sm, color = colors.textSecondary)
                        FontStepSlider(
                            index = V4FontSlider.index(appearance.fontScale),
                            count = V4FontScale.entries.size,
                            onIndex = { index -> V4FontScale.entries[index].takeIf { it != appearance.fontScale }?.let(onFontScale) },
                            modifier = Modifier.weight(1f).padding(horizontal = 10.dp).testTag("v4-appearance-font"),
                        )
                        Text("A", style = V4Theme.typography.xl, color = colors.textSecondary)
                        Text(appString(appearance.fontScale.labelRes), style = V4Theme.typography.sm, color = colors.accent, modifier = Modifier.padding(start = 10.dp).width(72.dp))
                    }
                }
                V4Section(title = appString(R.string.v4_appearance_wallpaper)) {
                    V4ChatWallpaperOption.entries.chunked(3).forEach { row ->
                        Row(Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 6.dp)) {
                            row.forEach { option ->
                                val selected = option.persistedId == appearance.wallpaperId
                                Column(
                                    Modifier
                                        .weight(1f)
                                        .padding(horizontal = 4.dp)
                                        .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { onWallpaper(option.persistedId) }
                                        .testTag("v4-appearance-wallpaper-${option.persistedId}"),
                                    horizontalAlignment = Alignment.CenterHorizontally,
                                    verticalArrangement = Arrangement.spacedBy(6.dp),
                                ) {
                                    Box(
                                        Modifier
                                            .fillMaxWidth()
                                            .aspectRatio(0.8f)
                                            .clip(RoundedCornerShape(10.dp))
                                            .clipToBounds()
                                            .v4ChatWallpaper(colors, option.persistedId)
                                            .then(if (selected) Modifier.border(2.dp, colors.accent, RoundedCornerShape(10.dp)) else Modifier)
                                            .padding(8.dp),
                                    ) {
                                        Box(Modifier.align(Alignment.TopStart).size(34.dp, 10.dp).background(colors.bubbleIn, CircleShape))
                                        Box(Modifier.align(Alignment.BottomEnd).size(30.dp, 10.dp).background(colors.bubbleOut, CircleShape))
                                    }
                                    Text(appString(option.labelRes), style = V4Theme.typography.xs, color = if (selected) colors.accent else colors.textSecondary)
                                }
                            }
                        }
                    }
                }
                V4Section(footer = appString(R.string.v4_appearance_link_footer)) {
                    V4ListRow(
                        label = appString(R.string.v4_appearance_big_emoji),
                        subtitle = appString(R.string.v4_appearance_big_emoji_hint),
                        trailing = V4RowTrailing.Switch(appearance.bigEmojiAnimation, onBigEmojiAnimation),
                        modifier = Modifier.testTag("v4-appearance-big-emoji"),
                    )
                    V4ListRow(
                        label = appString(R.string.v4_appearance_link_display),
                        trailing = V4RowTrailing.Switch(appearance.linkPreviewDisplay, onLinkPreviewDisplay),
                        divider = true,
                        modifier = Modifier.testTag("v4-appearance-link-preview"),
                    )
                    if (linkPreviewSend != null) {
                        V4ListRow(
                            label = appString(R.string.v4_appearance_link_send),
                            subtitle = appString(R.string.v4_appearance_link_send_hint),
                            trailing = V4RowTrailing.Switch(linkPreviewSend, onLinkPreviewSend),
                            divider = true,
                            modifier = Modifier.testTag("v4-appearance-link-send"),
                        )
                    }
                }
                Spacer(Modifier.height(24.dp))
            }
        }
    }
}

@Composable
private fun ThemeCard(mode: V4ThemeMode, accentId: String, selected: Boolean, onClick: () -> Unit, modifier: Modifier) {
    val colors = V4Theme.colors
    Column(
        modifier
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onClick)
            .testTag("v4-appearance-theme-${mode.persistedId}"),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Row(
            Modifier
                .fillMaxWidth()
                .aspectRatio(0.78f)
                .clip(RoundedCornerShape(12.dp))
                .then(if (selected) Modifier.border(2.dp, colors.accent, RoundedCornerShape(12.dp)) else Modifier.border(1.dp, colors.separator, RoundedCornerShape(12.dp))),
        ) {
            val themes = if (mode == V4ThemeMode.System) listOf(false, true) else listOf(mode == V4ThemeMode.Dark)
            themes.forEach { dark -> MiniPreview(dark, accentId, Modifier.weight(1f)) }
        }
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            V4Check(selected, Modifier.size(20.dp))
            Text(appString(mode.labelRes), style = V4Theme.typography.sm, color = colors.text)
        }
    }
}

@Composable
private fun MiniPreview(dark: Boolean, accentId: String, modifier: Modifier) {
    val mini = v4Colors(dark, accentId)
    Box(modifier.fillMaxSize().clipToBounds().v4ChatWallpaper(mini).padding(8.dp)) {
        Box(Modifier.align(Alignment.TopStart).padding(top = 6.dp).size(36.dp, 12.dp).background(mini.bubbleIn, CircleShape))
        Box(Modifier.align(Alignment.Center).size(30.dp, 12.dp).background(mini.bubbleOut, CircleShape).padding(start = 20.dp))
    }
}

@Composable
private fun PreviewBubble(text: String, outgoing: Boolean) {
    val colors = V4Theme.colors
    Row(Modifier.fillMaxWidth(), horizontalArrangement = if (outgoing) Arrangement.End else Arrangement.Start) {
        Text(
            text,
            style = V4Theme.typography.message.copy(fontWeight = FontWeight.Normal),
            color = colors.text,
            modifier = Modifier
                .background(if (outgoing) colors.bubbleOut else colors.bubbleIn, RoundedCornerShape(16.dp))
                .padding(horizontal = 12.dp, vertical = 7.dp),
        )
    }
}

/** 字号档位滑杆（原型 `.st-slider`）：主色已走过的轨道 + 刻度点 + 白色圆钮；点按或拖动吸附到最近档位。 */
@Composable
private fun FontStepSlider(index: Int, count: Int, onIndex: (Int) -> Unit, modifier: Modifier) {
    val colors = V4Theme.colors
    var width by remember { mutableIntStateOf(0) }
    val latestIndex by androidx.compose.runtime.rememberUpdatedState(index)
    val latestOnIndex by androidx.compose.runtime.rememberUpdatedState(onIndex)
    fun snap(x: Float): Int =
        if (width <= 0 || count <= 1) latestIndex else kotlin.math.round(x / width * (count - 1)).toInt().coerceIn(0, count - 1)
    val fraction = if (count <= 1) 0f else index / (count - 1).toFloat()
    Box(
        modifier
            .height(32.dp)
            .onSizeChanged { width = it.width }
            .pointerInput(count, width) { detectTapGestures { latestOnIndex(snap(it.x)) } }
            .pointerInput(count, width) {
                detectHorizontalDragGestures { change, _ ->
                    change.consume()
                    latestOnIndex(snap(change.position.x))
                }
            },
        contentAlignment = Alignment.CenterStart,
    ) {
        Box(Modifier.fillMaxWidth().height(4.dp).background(colors.badgeMuted, CircleShape))
        Box(Modifier.fillMaxWidth(fraction.coerceAtLeast(0.001f)).height(4.dp).background(colors.accent, CircleShape))
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
            repeat(count) { Box(Modifier.size(6.dp).background(if (it <= index) colors.accent else colors.badgeMuted, CircleShape)) }
        }
        val thumbX = with(androidx.compose.ui.platform.LocalDensity.current) { ((width - 26.dp.toPx()) * fraction).toInt() }
        Box(
            Modifier
                .offset { IntOffset(thumbX, 0) }
                .size(26.dp)
                .border(0.5.dp, colors.separator, CircleShape)
                .background(Color.White, CircleShape),
        )
    }
}
