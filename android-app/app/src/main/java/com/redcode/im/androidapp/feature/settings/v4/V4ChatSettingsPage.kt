package com.redcode.im.androidapp.feature.settings.v4

import androidx.lifecycle.compose.collectAsStateWithLifecycle

import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.data.preferences.DataStoreUserPreferenceStore
import com.redcode.im.androidapp.data.preferences.V4ChatSettings
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4Theme
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch

// 011 T050 聊天设置（原型 settings.js `chatSettings`）。
// 已接入：回车键发送（全局默认，会话内设置条单独改过的会话以会话为准）、消息字号 / 聊天背景（跳外观页）、大表情动效、
// 发送图片时压缩、显示链接预览。不做（无底层能力或依赖服务端 / 会话页改动）：双击消息快速回应、自动播放动态表情、
// 自动播放视频、收到新消息时取消归档，理由见 docs/reviews/2026-12-01-android-t050.md。

/** 聊天设置与外观共用同一个 DataStore（进程内单例），页面里直接取用，不经外壳注入。 */
@Composable
private fun rememberPreferenceStore(): DataStoreUserPreferenceStore {
    val context = LocalContext.current.applicationContext
    return remember(context) { DataStoreUserPreferenceStore(context) }
}

@Composable
internal fun V4ChatSettingsPage(
    onBack: () -> Unit,
    onOpenAppearance: () -> Unit,
) {
    val store = rememberPreferenceStore()
    val scope = rememberCoroutineScope()
    val chat by store.v4ChatSettings.collectAsStateWithLifecycle(initialValue = V4ChatSettings())
    val appearance = V4Theme.appearance
    fun updateChat(transform: (V4ChatSettings) -> V4ChatSettings) {
        scope.launch { store.updateV4ChatSettings(transform) }
    }
    V4StScaffold(title = appString(R.string.v4_t050_chat_settings), onBack = onBack, modifier = Modifier.testTag("settings-chat-screen")) {
        V4Section(title = appString(R.string.v4_t050_chat_section_messages)) {
            V4ListRow(
                label = appString(R.string.v4_t050_chat_enter_to_send),
                subtitle = appString(R.string.v4_t050_chat_enter_to_send_hint),
                trailing = V4RowTrailing.Switch(chat.enterToSend) { enabled -> updateChat { it.copy(enterToSend = enabled) } },
                modifier = Modifier.testTag("toggle-chat-enter-to-send"),
            )
            V4ListRow(
                label = appString(R.string.v4_appearance_font),
                trailing = V4RowTrailing.Value(appString(appearance.fontScale.labelRes), chevron = true),
                divider = true,
                modifier = Modifier.testTag("chat-settings-font"),
                onClick = onOpenAppearance,
            )
            V4ListRow(
                label = appString(R.string.v4_appearance_wallpaper),
                trailing = V4RowTrailing.Value(appString(V4ChatWallpaperOption.fromPersisted(appearance.wallpaperId).labelRes), chevron = true),
                divider = true,
                modifier = Modifier.testTag("chat-settings-wallpaper"),
                onClick = onOpenAppearance,
            )
        }
        V4Section(title = appString(R.string.v4_t050_chat_section_media)) {
            V4ListRow(
                label = appString(R.string.v4_appearance_big_emoji),
                subtitle = appString(R.string.v4_appearance_big_emoji_hint),
                trailing = V4RowTrailing.Switch(appearance.bigEmojiAnimation) { enabled -> scope.launch { store.setV4BigEmojiAnimation(enabled) } },
                modifier = Modifier.testTag("toggle-chat-big-emoji"),
            )
            V4ListRow(
                label = appString(R.string.v4_t050_chat_compress),
                subtitle = appString(R.string.v4_t050_chat_compress_hint),
                trailing = V4RowTrailing.Switch(chat.compressImages) { enabled -> updateChat { it.copy(compressImages = enabled) } },
                divider = true,
                modifier = Modifier.testTag("toggle-chat-compress"),
            )
        }
        V4Section(title = appString(R.string.v4_t050_chat_section_links), footer = appString(R.string.v4_t050_chat_links_footer)) {
            V4ListRow(
                label = appString(R.string.v4_appearance_link_display),
                trailing = V4RowTrailing.Switch(appearance.linkPreviewDisplay) { enabled -> scope.launch { store.setV4LinkPreviewDisplay(enabled) } },
                modifier = Modifier.testTag("toggle-chat-link-preview"),
            )
        }
    }
}

/** 当前“发送图片时压缩”设置（分享接收等非会话输入入口读取）。 */
suspend fun v4CompressImagesSetting(context: android.content.Context): Boolean =
    runCatching { DataStoreUserPreferenceStore(context.applicationContext).v4ChatSettings.first().compressImages }
        .getOrDefault(V4ChatSettings().compressImages)

/**
 * 会话页的“原图”默认值：聊天设置里关闭“发送图片时压缩”时默认勾选原图。只在设置值变化时回写，
 * 会话内临时改过的勾选不被覆盖。
 */
@Composable
fun V4ApplyDefaultSendOriginal(onDefault: (Boolean) -> Unit) {
    val store = rememberPreferenceStore()
    val settings by store.v4ChatSettings.collectAsStateWithLifecycle(initialValue = null)
    val compress = settings?.compressImages ?: return
    LaunchedEffect(compress) { onDefault(!compress) }
}
