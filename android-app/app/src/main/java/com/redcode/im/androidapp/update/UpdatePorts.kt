package com.redcode.im.androidapp.update

import java.io.File
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

/** 版本来源：不采信服务端的 has_update，由控制器自行比较。 */
interface UpdateSource {
    /** 最新 Android 稳定版；服务端没有发布则返回 null。网络/解析错误抛异常。 */
    suspend fun fetchLatest(): AppUpdateInfo?

    /** 换取短时签名下载直链（公开接口，下载本身不带登录令牌）。 */
    suspend fun resolveDownloadUrl(info: AppUpdateInfo): String
}

/** 流式下载到 [target]（调用方传 .part 文件）。网络错误抛 IOException，写盘错误抛 [UpdateStorageException]。 */
interface UpdateDownloader {
    suspend fun download(
        url: String,
        target: File,
        onProgress: (received: Long, total: Long?) -> Unit,
    )
}

sealed interface InstallLaunchResult {
    data object Launched : InstallLaunchResult

    data class Failed(val detail: String?) : InstallLaunchResult
}

/** 安装端口：Android 适配层负责 Intent/FileProvider/“未知来源”权限。 */
interface ApkInstaller {
    /** 当前是否允许本应用安装 APK（API 26+ 为 canRequestPackageInstalls；24–25 无法预查，恒为 true）。 */
    fun canInstallPackages(): Boolean

    /** 打开“安装未知应用”设置页；无法打开返回 false。 */
    fun openInstallPermissionSettings(): Boolean

    fun install(apk: File): InstallLaunchResult
}

interface UpdatePreferences {
    val autoDownload: StateFlow<Boolean>

    fun setAutoDownload(enabled: Boolean)
}

class InMemoryUpdatePreferences(initialAutoDownload: Boolean = true) : UpdatePreferences {
    private val value = MutableStateFlow(initialAutoDownload)
    override val autoDownload: StateFlow<Boolean> = value.asStateFlow()

    override fun setAutoDownload(enabled: Boolean) {
        value.value = enabled
    }
}
