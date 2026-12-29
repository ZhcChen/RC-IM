package com.redcode.im.androidapp.ui.v4

import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update

/**
 * v4 外观偏好存储。正式实现是 [com.redcode.im.androidapp.data.preferences.DataStoreUserPreferenceStore]
 * （与语言、通知等偏好同一个 DataStore，键名 `v4_theme_mode` / `v4_accent` / `v4_font_scale`）。
 */
interface V4AppearanceStore {
    val v4Appearance: Flow<V4Appearance>

    suspend fun setV4ThemeMode(mode: V4ThemeMode)

    suspend fun setV4Accent(accentId: String)

    suspend fun setV4FontScale(scale: V4FontScale)

    suspend fun setV4BigEmojiAnimation(enabled: Boolean) = Unit

    suspend fun setV4LinkPreviewDisplay(enabled: Boolean) = Unit

    suspend fun setV4Wallpaper(wallpaperId: String) = Unit
}

/**
 * 表情 / 贴纸面板的“最近使用”（只存本机）。贴纸按 `<pack_id>/<item_id>` 记录。
 * 正式实现与外观偏好同一个 DataStore（键 `v4_recent_emoji` / `v4_recent_stickers`）。
 */
interface V4ComposerRecentsStore {
    val recentEmoji: Flow<List<String>>
    val recentStickers: Flow<List<String>>

    suspend fun setRecentEmoji(values: List<String>)

    suspend fun setRecentStickers(values: List<String>)
}

class InMemoryV4ComposerRecentsStore : V4ComposerRecentsStore {
    private val emoji = MutableStateFlow<List<String>>(emptyList())
    private val stickers = MutableStateFlow<List<String>>(emptyList())
    override val recentEmoji: Flow<List<String>> = emoji.asStateFlow()
    override val recentStickers: Flow<List<String>> = stickers.asStateFlow()

    override suspend fun setRecentEmoji(values: List<String>) {
        emoji.value = values
    }

    override suspend fun setRecentStickers(values: List<String>) {
        stickers.value = values
    }
}

/** 内存实现：预览页与单测使用，不落盘。 */
class InMemoryV4AppearanceStore(initial: V4Appearance = V4Appearance.Default) : V4AppearanceStore {
    private val state = MutableStateFlow(initial.normalized())
    override val v4Appearance: Flow<V4Appearance> = state.asStateFlow()

    val current: V4Appearance get() = state.value

    override suspend fun setV4ThemeMode(mode: V4ThemeMode) {
        state.update { it.copy(themeMode = mode) }
    }

    override suspend fun setV4Accent(accentId: String) {
        state.update { it.copy(accentId = V4Accents.normalize(accentId)) }
    }

    override suspend fun setV4FontScale(scale: V4FontScale) {
        state.update { it.copy(fontScale = scale) }
    }

    override suspend fun setV4BigEmojiAnimation(enabled: Boolean) {
        state.update { it.copy(bigEmojiAnimation = enabled) }
    }

    override suspend fun setV4LinkPreviewDisplay(enabled: Boolean) {
        state.update { it.copy(linkPreviewDisplay = enabled) }
    }

    override suspend fun setV4Wallpaper(wallpaperId: String) {
        state.update { it.copy(wallpaperId = wallpaperId.takeIf { id -> id in V4Appearance.WALLPAPER_IDS } ?: V4Appearance.DEFAULT_WALLPAPER_ID) }
    }
}
