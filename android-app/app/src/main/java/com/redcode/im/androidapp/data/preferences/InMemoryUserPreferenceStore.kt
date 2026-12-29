package com.redcode.im.androidapp.data.preferences

import com.redcode.im.androidapp.core.model.ChatRoomPreferences
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.core.model.NotificationPreferences
import com.redcode.im.androidapp.core.model.PrivacyPreferences
import com.redcode.im.androidapp.ui.v4.InMemoryV4ComposerRecentsStore
import com.redcode.im.androidapp.ui.v4.V4ComposerRecentsStore
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.update

class InMemoryUserPreferenceStore(
    initialAcceptedTerms: Boolean = false,
    initialAppLanguage: AppLanguage = AppLanguage.Default,
) : UserPreferenceStore, V4ComposerRecentsStore by InMemoryV4ComposerRecentsStore() {
    private val language = MutableStateFlow(initialAppLanguage)
    private val accepted = MutableStateFlow(initialAcceptedTerms)
    private val roomPreferences = MutableStateFlow<Map<String, ChatRoomPreferences>>(emptyMap())
    private val notificationPreferences = MutableStateFlow(NotificationPreferences())
    private val privacyPreferences = MutableStateFlow(PrivacyPreferences())
    private val translationDisclosure = MutableStateFlow(false)
    override val acceptedTerms = accepted.asStateFlow()
    override val appLanguage = language.asStateFlow()
    override val notifications = notificationPreferences.asStateFlow()
    override val privacy = privacyPreferences.asStateFlow()
    override val translationDisclosureAccepted = translationDisclosure.asStateFlow()

    override suspend fun setAcceptedTerms(accepted: Boolean) {
        this.accepted.value = accepted
    }

    override suspend fun setTranslationDisclosureAccepted(accepted: Boolean) {
        translationDisclosure.value = accepted
    }

    override suspend fun setAppLanguage(language: AppLanguage) {
        this.language.value = language
    }

    override suspend fun setNotifications(preferences: NotificationPreferences) {
        notificationPreferences.value = preferences
    }

    override suspend fun setPrivacy(preferences: PrivacyPreferences) {
        privacyPreferences.value = preferences
    }

    override fun chatPreferences(roomId: String) =
        roomPreferences.map { preferences ->
            preferences[roomId] ?: ChatRoomPreferences()
        }

    override suspend fun setChatPreferences(roomId: String, preferences: ChatRoomPreferences) {
        roomPreferences.value = roomPreferences.value + (roomId to preferences.normalized())
    }

    override suspend fun updateChatPreferences(
        roomId: String,
        transform: (ChatRoomPreferences) -> ChatRoomPreferences,
    ): ChatRoomPreferences {
        var updated = ChatRoomPreferences()
        roomPreferences.update { current ->
            updated = transform(current[roomId] ?: ChatRoomPreferences()).normalized()
            current + (roomId to updated)
        }
        return updated
    }
}
