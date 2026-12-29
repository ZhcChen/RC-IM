package com.redcode.im.androidapp.feature.settings

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.core.config.AppEdition
import com.redcode.im.androidapp.core.config.AppFeatureFlags
import com.redcode.im.androidapp.core.model.AppSettings
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.core.model.DocumentContent
import com.redcode.im.androidapp.core.model.NotificationPreferences
import com.redcode.im.androidapp.core.model.PrivacyPreferences
import com.redcode.im.androidapp.core.model.SettingsDocumentKind
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.data.settings.SettingsRepository
import com.redcode.im.androidapp.data.preferences.UserPreferenceStore
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.launch
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError

data class SettingsDocumentUiState(
    val kind: SettingsDocumentKind? = null,
    val isLoading: Boolean = false,
    val document: DocumentContent? = null,
    val errorMessage: String? = null,
)

class SettingsViewModel(
    private val settingsRepository: SettingsRepository,
    private val userPreferenceStore: UserPreferenceStore = InMemoryUserPreferenceStore(),
) : ViewModel() {
    val settings: StateFlow<AppSettings> = settingsRepository.settings
    /** 实际生效的具体语言：西语固定版恒为西语（011 FR-030）；正常版跟随偏好，“跟随系统”按系统语言解析。 */
    val appLanguage: Flow<AppLanguage> = userPreferenceStore.appLanguage.map { AppLanguage.effective(it) }

    /** 用户的语言选择（可能是“跟随系统”），供语言列表打勾、设置首页摘要与 `AppLocalization` 使用。 */
    val appLanguageChoice: Flow<AppLanguage> =
        userPreferenceStore.appLanguage.map { AppEdition.current.fixedLanguage ?: it }

    /** 设置页/登录页是否显示语言切换入口。 */
    val languageEntryVisible: Boolean
        get() = AppFeatureFlags.languageSwitcherVisible
    val notifications: Flow<NotificationPreferences> = userPreferenceStore.notifications
    val privacy: Flow<PrivacyPreferences> = userPreferenceStore.privacy
    private val documentState = MutableStateFlow(SettingsDocumentUiState())
    val document = documentState.asStateFlow()

    fun toggleNotification() {
        setNotificationEnabled(!settings.value.notificationEnabled)
    }

    fun setNotificationEnabled(enabled: Boolean) {
        viewModelScope.launch {
            settingsRepository.setNotificationEnabled(enabled)
        }
    }

    fun setAppLanguage(language: AppLanguage) {
        // 西语固定版没有语言入口，任何路径的切换请求都忽略，避免写入将来切回正常版后才生效的偏好。
        if (AppEdition.current.fixedLanguage != null) return
        // 正常版只接受语言列表中的选项（跟随系统 + 9 种语言）；选“跟随系统”持久化为 "system"。
        if (language !in AppLanguage.options()) return
        viewModelScope.launch {
            userPreferenceStore.setAppLanguage(language)
        }
    }

    fun updateNotifications(transform: (NotificationPreferences) -> NotificationPreferences) {
        viewModelScope.launch {
            val current = userPreferenceStore.notifications.first()
            userPreferenceStore.setNotifications(transform(current))
        }
    }

    fun updatePrivacy(transform: (PrivacyPreferences) -> PrivacyPreferences) {
        viewModelScope.launch {
            val current = userPreferenceStore.privacy.first()
            userPreferenceStore.setPrivacy(transform(current))
        }
    }

    fun loadDocument(kind: SettingsDocumentKind) {
        documentState.value = SettingsDocumentUiState(kind = kind, isLoading = true)
        viewModelScope.launch {
            runCatchingCancellable {
                settingsRepository.fetchDocument(kind)
            }.onSuccess { loaded ->
                documentState.value = SettingsDocumentUiState(kind = kind, document = loaded)
            }.onFailure { error ->
                documentState.value =
                    SettingsDocumentUiState(
                        kind = kind,
                        errorMessage = localizeServerError(error) ?: AppText.string(
                            when (kind) {
                                SettingsDocumentKind.PrivacyPolicy -> R.string.g2_privacy_policy_load_failed
                                SettingsDocumentKind.UserAgreement -> R.string.g2_user_agreement_load_failed
                            },
                        ),
                    )
            }
        }
    }

    fun dismissDocument() {
        documentState.value = SettingsDocumentUiState()
    }
}
