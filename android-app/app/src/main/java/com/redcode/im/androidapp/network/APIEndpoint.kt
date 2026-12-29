package com.redcode.im.androidapp.network

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import java.net.URLEncoder

data class APIEndpoint(
    val method: HTTPMethod,
    val path: String,
    val queryParams: Map<String, String> = emptyMap(),
) {
    init {
        require(path.startsWith("/")) { "API path 必须以 / 开头" }
    }

    fun url(environment: RedCodeEnvironment): String {
        val baseUrl = environment.apiBaseUrl.trimEnd('/') + path
        if (queryParams.isEmpty()) return baseUrl
        val query =
            queryParams.entries.joinToString("&") { (key, value) ->
                "${key.urlEncode()}=${value.urlEncode()}"
            }
        return "$baseUrl?$query"
    }

    private fun String.urlEncode(): String = URLEncoder.encode(this, "UTF-8")

    companion object {
        /** 客户端崩溃上报端点（U6）：匿名 POST，基址由 BuildConfig.REDCODE_API_BASE_URL 直接拼接（KTD2）。 */
        val CRASH_REPORT = APIEndpoint(HTTPMethod.POST, "/api/client/crash-report")
    }
}
