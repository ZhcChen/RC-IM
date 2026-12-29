package com.redcode.im.androidapp.crash

import com.redcode.im.androidapp.BuildConfig
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.ClientVersionHeaders
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.network.JavaNetHttpTransport
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json

/**
 * 崩溃报告远端数据源（U6/KTD2）：匿名 POST 崩溃记录到
 * `BuildConfig.REDCODE_API_BASE_URL + /api/client/crash-report`，
 * 复用 [JavaNetHttpTransport] 的固定超时（15s/30s），无认证头（R7 匿名上报）。
 *
 * 网络异常向上抛（由 [CrashReportUploader] 决定保留文件）；HTTP 状态码由调用方判定。
 */
class RemoteCrashReportDataSource(
    private val transport: HttpTransport = JavaNetHttpTransport(),
    private val json: Json = CrashReportJson.json,
    private val endpointUrl: String = BuildConfig.REDCODE_API_BASE_URL.trimEnd('/') + APIEndpoint.CRASH_REPORT.path,
) {
    /** @return true 表示 2xx 上报成功；false 表示 4xx/5xx 失败（需保留文件重试）。 */
    suspend fun postCrashReport(record: CrashRecord): Boolean {
        val response: HttpResponse =
            transport.execute(
                HttpRequest(
                    method = HTTPMethod.POST,
                    url = endpointUrl,
                    headers =
                        mapOf(
                            "Content-Type" to "application/json",
                            "Accept" to "application/json",
                        ) + ClientVersionHeaders.headers(),
                    body = json.encodeToString(record),
                ),
            )
        return response.statusCode in 200..299
    }
}
