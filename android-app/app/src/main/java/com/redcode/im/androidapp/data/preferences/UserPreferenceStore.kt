package com.redcode.im.androidapp.data.preferences

import com.redcode.im.androidapp.core.model.ChatRoomPreferences
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.core.model.NotificationPreferences
import com.redcode.im.androidapp.core.model.PrivacyPreferences
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.first

interface ChatPreferenceStore {
    fun chatPreferences(roomId: String): Flow<ChatRoomPreferences>

    suspend fun setChatPreferences(roomId: String, preferences: ChatRoomPreferences)

    suspend fun updateChatPreferences(
        roomId: String,
        transform: (ChatRoomPreferences) -> ChatRoomPreferences,
    ): ChatRoomPreferences {
        val updated = transform(chatPreferences(roomId).first()).normalized()
        setChatPreferences(roomId, updated)
        return updated
    }
}

interface UserPreferenceStore : ChatPreferenceStore, TranslationConsentStore {
    val appLanguage: Flow<AppLanguage>

    suspend fun setAppLanguage(language: AppLanguage)

    val acceptedTerms: Flow<Boolean>

    suspend fun setAcceptedTerms(accepted: Boolean)

    val notifications: Flow<NotificationPreferences>

    suspend fun setNotifications(preferences: NotificationPreferences)

    val privacy: Flow<PrivacyPreferences>

    suspend fun setPrivacy(preferences: PrivacyPreferences)
}
