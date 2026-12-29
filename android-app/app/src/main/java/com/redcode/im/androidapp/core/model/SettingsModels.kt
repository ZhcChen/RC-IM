package com.redcode.im.androidapp.core.model

import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

data class AppSettings(
    val appName: String = "Chatly",
    val notificationEnabled: Boolean = true,
    val darkModeEnabled: Boolean = false,
    val chatBackground: String? = null,
    val messageRuntime: MessageRuntimeSettings = MessageRuntimeSettings(),
    /** 后台全局开关：是否允许申请方撤回已发出的好友申请；旧服务端不返回时视为允许。 */
    val friendRequestWithdrawEnabled: Boolean = true,
    /** 后台「注册账号手机号规则」；未生效（或旧服务端）时为 null，登录/注册页保持普通账号输入。 */
    val accountPhoneRule: AccountPhoneRule? = null,
    /** 后台「群成员资料仅群主/管理员可见」；旧服务端不返回时视为关闭。 */
    val groupMemberProfileAdminOnly: Boolean = false,
    /** 后台「语音转文字（TinyASR）」全局总开关；旧服务端不返回时视为开启。 */
    val asrEnabled: Boolean = true,
)

/** `GET /settings/general` 的 `account_phone_rule`：注册账号须为「区号 + local_length 位号码」。 */
@Serializable
data class AccountPhoneRule(
    @SerialName("country_code")
    val countryCode: String,
    @SerialName("local_length")
    val localLength: Int,
)

@Serializable
data class NotificationPreferences(
    val mentions: Boolean = true,
    val summaries: Boolean = true,
    val fileAlerts: Boolean = true,
)

@Serializable
data class PrivacyPreferences(
    val readReceipt: Boolean = true,
    val typingStatus: Boolean = true,
    val autoDownloadMedia: Boolean = false,
)

@Serializable
data class MessageRuntimeSettings(
    @SerialName("server_storage_mode")
    val serverStorageMode: String = "persist",
    @SerialName("content_audit_mode")
    val contentAuditMode: String = "plaintext",
    @SerialName("updated_at")
    val updatedAt: String? = null,
    @SerialName("updated_by")
    val updatedBy: String? = null,
) {
    val isE2ee: Boolean
        get() = contentAuditMode == "e2ee"

    fun requireSupported(): MessageRuntimeSettings {
        require(serverStorageMode in SUPPORTED_STORAGE_MODES) { "未知的消息存储模式：$serverStorageMode" }
        require(contentAuditMode in SUPPORTED_AUDIT_MODES) { "未知的消息审计模式：$contentAuditMode" }
        return this
    }

    private companion object {
        val SUPPORTED_STORAGE_MODES = setOf("persist", "relay_only")
        val SUPPORTED_AUDIT_MODES = setOf("plaintext", "e2ee")
    }
}

@Serializable
data class GeneralSettings(
    @SerialName("app_name")
    val appName: String = "Chatly",
    @SerialName("message_runtime")
    val messageRuntime: MessageRuntimeSettings = MessageRuntimeSettings(),
    @SerialName("friend_request_withdraw_enabled")
    val friendRequestWithdrawEnabled: Boolean = true,
    @SerialName("account_phone_rule")
    val accountPhoneRule: AccountPhoneRule? = null,
    @SerialName("group_member_profile_admin_only")
    val groupMemberProfileAdminOnly: Boolean = false,
    @SerialName("asr_enabled")
    val asrEnabled: Boolean = true,
)

enum class SettingsDocumentKind(@StringRes private val titleRes: Int) {
    PrivacyPolicy(R.string.g3_privacy_policy_title),
    UserAgreement(R.string.legal_user_agreement_title),
    ;

    val title: String
        get() = AppText.string(titleRes)
}

@Serializable
data class DocumentContent(
    val title: String,
    val content: String,
    @SerialName("updated_at")
    val updatedAt: String? = null,
)
