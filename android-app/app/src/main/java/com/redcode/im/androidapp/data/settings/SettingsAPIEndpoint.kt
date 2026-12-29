package com.redcode.im.androidapp.data.settings

import com.redcode.im.androidapp.core.model.SettingsDocumentKind
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod

object SettingsAPIEndpoint {
    fun general(): APIEndpoint = APIEndpoint(HTTPMethod.GET, "/settings/general")

    fun asrModels(): APIEndpoint = APIEndpoint(HTTPMethod.GET, "/settings/asr-models")

    fun asrModelDownloadUrl(file: String): APIEndpoint =
        APIEndpoint(HTTPMethod.GET, "/settings/asr-models/download-url", mapOf("file" to file))

    /** 协议类文档；[language] 非空时请求对应语言版本（服务端没有该语言版本则回落默认文档）。 */
    fun document(kind: SettingsDocumentKind, language: String? = null): APIEndpoint {
        val query = language?.takeIf { it.isNotBlank() }?.let { mapOf("lang" to it) } ?: emptyMap()
        return when (kind) {
            SettingsDocumentKind.PrivacyPolicy -> APIEndpoint(HTTPMethod.GET, "/settings/privacy-policy", query)
            SettingsDocumentKind.UserAgreement -> APIEndpoint(HTTPMethod.GET, "/settings/user-agreement", query)
        }
    }
}
