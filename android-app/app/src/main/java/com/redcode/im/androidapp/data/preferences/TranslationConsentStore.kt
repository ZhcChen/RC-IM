package com.redcode.im.androidapp.data.preferences

import kotlinx.coroutines.flow.Flow

/**
 * 翻译首次使用说明的确认状态（本机偏好）。
 *
 * 翻译会把消息文字经服务器发给第三方翻译服务商，用户确认过一次说明后才允许发起请求。
 */
interface TranslationConsentStore {
    val translationDisclosureAccepted: Flow<Boolean>

    suspend fun setTranslationDisclosureAccepted(accepted: Boolean)
}
