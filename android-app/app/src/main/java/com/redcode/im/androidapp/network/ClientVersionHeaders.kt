package com.redcode.im.androidapp.network

import com.redcode.im.androidapp.BuildConfig

/**
 * 客户端版本上报（011 FR-052）：所有发往本项目 API 的 HTTP 请求与 WebSocket 握手都带上
 * `X-Client-Platform`/`X-Client-Version`/`X-Client-Build`，服务端据此记录日志并按
 * `min_supported_build.android` 判定是否返回 HTTP 426（code 42601）。
 *
 * 只用于自家 API；对象存储预签名上传/下载、CDN 资源不带这些头。
 */
object ClientVersionHeaders {
    const val PLATFORM_HEADER = "X-Client-Platform"
    const val VERSION_HEADER = "X-Client-Version"
    const val BUILD_HEADER = "X-Client-Build"
    const val PLATFORM = "android"

    fun headers(
        versionName: String = BuildConfig.VERSION_NAME,
        versionCode: Int = BuildConfig.VERSION_CODE,
    ): Map<String, String> =
        linkedMapOf(
            PLATFORM_HEADER to PLATFORM,
            VERSION_HEADER to versionName,
            BUILD_HEADER to versionCode.toString(),
        )
}
