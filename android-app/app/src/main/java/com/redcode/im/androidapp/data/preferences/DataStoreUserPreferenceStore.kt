package com.redcode.im.androidapp.data.preferences

import android.content.Context
import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.Preferences
import androidx.datastore.preferences.core.booleanPreferencesKey
import androidx.datastore.preferences.core.edit
import androidx.datastore.preferences.core.stringPreferencesKey
import androidx.datastore.preferences.preferencesDataStore
import com.redcode.im.androidapp.core.model.ChatRoomPreferences
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.core.model.NotificationPreferences
import com.redcode.im.androidapp.core.model.PrivacyPreferences
import com.redcode.im.androidapp.ui.v4.V4Accents
import com.redcode.im.androidapp.ui.v4.V4Appearance
import com.redcode.im.androidapp.ui.v4.V4AppearanceStore
import com.redcode.im.androidapp.ui.v4.V4ComposerRecentsStore
import com.redcode.im.androidapp.ui.v4.V4FontScale
import com.redcode.im.androidapp.ui.v4.V4ThemeMode
import java.security.MessageDigest
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.map
import kotlinx.serialization.SerializationException
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json

private val Context.redCodePreferences by preferencesDataStore(name = "redcode_preferences")

class DataStoreUserPreferenceStore internal constructor(
    private val dataStore: DataStore<Preferences>,
) : UserPreferenceStore, V4AppearanceStore, V4ComposerRecentsStore, V4ChatSettingsStore {
    constructor(context: Context) : this(context.applicationContext.redCodePreferences)
    private val json = Json { ignoreUnknownKeys = true }

    override val appLanguage: Flow<AppLanguage> =
        dataStore.data.map { preferences ->
            AppLanguage.fromPersisted(preferences[APP_LANGUAGE_KEY])
        }

    override suspend fun setAppLanguage(language: AppLanguage) {
        dataStore.edit { preferences ->
            preferences[APP_LANGUAGE_KEY] = language.languageTag
        }
    }

    override val acceptedTerms: Flow<Boolean> =
        dataStore.data.map { preferences ->
            preferences[ACCEPTED_TERMS_KEY] ?: false
        }

    override suspend fun setAcceptedTerms(accepted: Boolean) {
        dataStore.edit { preferences ->
            preferences[ACCEPTED_TERMS_KEY] = accepted
        }
    }

    override val translationDisclosureAccepted: Flow<Boolean> =
        dataStore.data.map { preferences ->
            preferences[TRANSLATION_DISCLOSURE_KEY] ?: false
        }

    override suspend fun setTranslationDisclosureAccepted(accepted: Boolean) {
        dataStore.edit { preferences ->
            preferences[TRANSLATION_DISCLOSURE_KEY] = accepted
        }
    }

    override val notifications: Flow<NotificationPreferences> =
        dataStore.data.map { preferences ->
            preferences[NOTIFICATIONS_KEY]
                ?.let(::decodeJson)
                ?: NotificationPreferences()
        }

    override suspend fun setNotifications(preferences: NotificationPreferences) {
        dataStore.edit { values ->
            values[NOTIFICATIONS_KEY] = json.encodeToString(preferences)
        }
    }

    override val privacy: Flow<PrivacyPreferences> =
        dataStore.data.map { preferences ->
            preferences[PRIVACY_KEY]
                ?.let(::decodeJson)
                ?: PrivacyPreferences()
        }

    override suspend fun setPrivacy(preferences: PrivacyPreferences) {
        dataStore.edit { values ->
            values[PRIVACY_KEY] = json.encodeToString(preferences)
        }
    }

    override fun chatPreferences(roomId: String): Flow<ChatRoomPreferences> =
        dataStore.data.map { preferences -> currentChatPreferences(preferences, roomId) }

    /** 011 T050：会话没单独设置“回车键发送”时跟随聊天设置里的全局开关。 */
    private fun currentChatPreferences(
        preferences: Preferences,
        roomId: String,
    ): ChatRoomPreferences {
        val raw = preferences[chatPreferencesKey(roomId)]
        val decoded = raw?.let(::decodeChatPreferences) ?: ChatRoomPreferences()
        val global = preferences[V4_CHAT_ENTER_TO_SEND_KEY] ?: V4ChatSettings().enterToSend
        return decoded.copy(enterToSend = ChatEnterToSendOverride.effective(raw, global))
    }

    override val v4ChatSettings: Flow<V4ChatSettings> =
        dataStore.data.map { preferences ->
            val defaults = V4ChatSettings()
            V4ChatSettings(
                enterToSend = preferences[V4_CHAT_ENTER_TO_SEND_KEY] ?: defaults.enterToSend,
                compressImages = preferences[V4_CHAT_COMPRESS_KEY] ?: defaults.compressImages,
            )
        }

    override suspend fun updateV4ChatSettings(transform: (V4ChatSettings) -> V4ChatSettings) {
        dataStore.edit { values ->
            val defaults = V4ChatSettings()
            val current =
                V4ChatSettings(
                    enterToSend = values[V4_CHAT_ENTER_TO_SEND_KEY] ?: defaults.enterToSend,
                    compressImages = values[V4_CHAT_COMPRESS_KEY] ?: defaults.compressImages,
                )
            val next = transform(current)
            values[V4_CHAT_ENTER_TO_SEND_KEY] = next.enterToSend
            values[V4_CHAT_COMPRESS_KEY] = next.compressImages
        }
    }

    override suspend fun setChatPreferences(roomId: String, preferences: ChatRoomPreferences) {
        dataStore.edit { values ->
            values[chatPreferencesKey(roomId)] = json.encodeToString(preferences.normalized())
        }
    }

    override suspend fun updateChatPreferences(
        roomId: String,
        transform: (ChatRoomPreferences) -> ChatRoomPreferences,
    ): ChatRoomPreferences {
        var updated = ChatRoomPreferences()
        dataStore.edit { values ->
            val key = chatPreferencesKey(roomId)
            val raw = values[key]
            val current = currentChatPreferences(values, roomId)
            updated = transform(current).normalized()
            // 只有这次改了回车发送、或原来就单独设置过，才把会话值显式写入；否则继续跟随全局。
            val explicit = updated.enterToSend != current.enterToSend || ChatEnterToSendOverride.explicitValue(raw) != null
            values[key] = ChatEnterToSendOverride.encode(json.encodeToString(updated), updated.enterToSend, explicit)
        }
        return updated
    }

    override val v4Appearance: Flow<V4Appearance> =
        dataStore.data.map { preferences ->
            V4Appearance.fromPersisted(
                themeMode = preferences[V4_THEME_MODE_KEY],
                accentId = preferences[V4_ACCENT_KEY],
                fontScale = preferences[V4_FONT_SCALE_KEY],
                bigEmojiAnimation = preferences[V4_BIG_EMOJI_ANIM_KEY],
                linkPreviewDisplay = preferences[V4_LINK_PREVIEW_KEY],
                wallpaperId = preferences[V4_WALLPAPER_KEY],
            )
        }

    override suspend fun setV4BigEmojiAnimation(enabled: Boolean) {
        dataStore.edit { values -> values[V4_BIG_EMOJI_ANIM_KEY] = enabled }
    }

    override suspend fun setV4LinkPreviewDisplay(enabled: Boolean) {
        dataStore.edit { values -> values[V4_LINK_PREVIEW_KEY] = enabled }
    }

    override suspend fun setV4Wallpaper(wallpaperId: String) {
        dataStore.edit { values -> values[V4_WALLPAPER_KEY] = wallpaperId }
    }

    override val recentEmoji: Flow<List<String>> =
        dataStore.data.map { preferences -> decodeRecents(preferences[V4_RECENT_EMOJI_KEY]) }

    override val recentStickers: Flow<List<String>> =
        dataStore.data.map { preferences -> decodeRecents(preferences[V4_RECENT_STICKERS_KEY]) }

    override suspend fun setRecentEmoji(values: List<String>) {
        dataStore.edit { prefs -> prefs[V4_RECENT_EMOJI_KEY] = values.joinToString(RECENTS_SEPARATOR) }
    }

    override suspend fun setRecentStickers(values: List<String>) {
        dataStore.edit { prefs -> prefs[V4_RECENT_STICKERS_KEY] = values.joinToString(RECENTS_SEPARATOR) }
    }

    private fun decodeRecents(raw: String?): List<String> =
        raw?.split(RECENTS_SEPARATOR)?.map(String::trim)?.filter(String::isNotEmpty)?.distinct()?.take(MAX_RECENTS).orEmpty()

    override suspend fun setV4ThemeMode(mode: V4ThemeMode) {
        dataStore.edit { values -> values[V4_THEME_MODE_KEY] = mode.persistedId }
    }

    override suspend fun setV4Accent(accentId: String) {
        dataStore.edit { values -> values[V4_ACCENT_KEY] = V4Accents.normalize(accentId) }
    }

    override suspend fun setV4FontScale(scale: V4FontScale) {
        dataStore.edit { values -> values[V4_FONT_SCALE_KEY] = scale.persistedId }
    }

    internal suspend fun setRawV4AccentForTesting(raw: String) {
        dataStore.edit { values -> values[V4_ACCENT_KEY] = raw }
    }

    internal suspend fun setRawChatPreferencesForTesting(roomId: String, raw: String) {
        dataStore.edit { values ->
            values[chatPreferencesKey(roomId)] = raw
        }
    }

    internal suspend fun setRawNotificationsForTesting(raw: String) {
        dataStore.edit { values ->
            values[NOTIFICATIONS_KEY] = raw
        }
    }

    internal suspend fun setRawPrivacyForTesting(raw: String) {
        dataStore.edit { values ->
            values[PRIVACY_KEY] = raw
        }
    }

    internal suspend fun setRawAppLanguageForTesting(raw: String) {
        dataStore.edit { values ->
            values[APP_LANGUAGE_KEY] = raw
        }
    }

    private fun decodeChatPreferences(raw: String): ChatRoomPreferences =
        try {
            json.decodeFromString<ChatRoomPreferences>(raw).normalized()
        } catch (_: SerializationException) {
            ChatRoomPreferences()
        } catch (_: IllegalArgumentException) {
            ChatRoomPreferences()
        }

    private inline fun <reified T> decodeJson(raw: String): T? =
        try {
            json.decodeFromString<T>(raw)
        } catch (_: SerializationException) {
            null
        } catch (_: IllegalArgumentException) {
            null
        }

    private fun chatPreferencesKey(roomId: String) =
        stringPreferencesKey("chat_preferences_${sha256(roomId)}")

    private fun sha256(value: String): String {
        val digest = MessageDigest.getInstance("SHA-256").digest(value.toByteArray(Charsets.UTF_8))
        return digest.joinToString("") { "%02x".format(it) }
    }

    companion object {
        private val APP_LANGUAGE_KEY = stringPreferencesKey("app_language")
        private val ACCEPTED_TERMS_KEY = booleanPreferencesKey("accepted_terms")
        private val TRANSLATION_DISCLOSURE_KEY = booleanPreferencesKey("translation_disclosure_accepted")
        private val NOTIFICATIONS_KEY = stringPreferencesKey("notification_preferences")
        private val PRIVACY_KEY = stringPreferencesKey("privacy_preferences")
        private val V4_THEME_MODE_KEY = stringPreferencesKey("v4_theme_mode")
        private val V4_ACCENT_KEY = stringPreferencesKey("v4_accent")
        private val V4_FONT_SCALE_KEY = stringPreferencesKey("v4_font_scale")
        private val V4_BIG_EMOJI_ANIM_KEY = booleanPreferencesKey("v4_big_emoji_animation")
        private val V4_LINK_PREVIEW_KEY = booleanPreferencesKey("v4_link_preview_display")
        private val V4_WALLPAPER_KEY = stringPreferencesKey("v4_chat_wallpaper")
        private val V4_CHAT_ENTER_TO_SEND_KEY = booleanPreferencesKey("v4_chat_enter_to_send")
        private val V4_CHAT_COMPRESS_KEY = booleanPreferencesKey("v4_chat_compress_images")
        private val V4_RECENT_EMOJI_KEY = stringPreferencesKey("v4_recent_emoji")
        private val V4_RECENT_STICKERS_KEY = stringPreferencesKey("v4_recent_stickers")
        private const val RECENTS_SEPARATOR = "\n"
        private const val MAX_RECENTS = 24
    }
}
