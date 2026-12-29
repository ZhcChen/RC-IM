package com.redcode.im.androidapp.update

import java.io.File

/** 更新失败原因，与桌面端 update_models.dart 的 UpdateFailureReason 一一对应。 */
enum class UpdateFailureReason {
    Network,
    NoPackage,
    MissingChecksum,
    SizeMismatch,
    ChecksumMismatch,
    Storage,
    InstallPermissionDenied,
    InstallFailed,

    /** Play 渠道：设备上既没有 Play 商店也没有可打开网页的浏览器。 */
    StoreUnavailable,
}

/** 服务端 `/versions/latest` 返回的 Android 版本，只保留更新流程需要的字段。 */
data class AppUpdateInfo(
    val id: String,
    val version: String,
    /** 与应用 versionCode 对比的构建号；缺失或 0 表示未知。 */
    val buildNumber: Long,
    val mandatory: Boolean,
    /** SHA-256（十六进制），没有则禁止下载/安装。 */
    val checksum: String?,
    val fileSize: Long?,
    val downloadUrl: String?,
    val releaseNotes: String?,
)

sealed interface UpdateState {
    data object Idle : UpdateState

    data class Checking(val manual: Boolean) : UpdateState

    data object UpToDate : UpdateState

    data class Available(val info: AppUpdateInfo) : UpdateState

    data class Downloading(
        val info: AppUpdateInfo,
        val received: Long,
        val total: Long?,
    ) : UpdateState {
        /** 0..1；总大小未知时为 null（界面显示不定进度）。 */
        val fraction: Float?
            get() = total?.takeIf { it > 0 }?.let { (received.toFloat() / it).coerceIn(0f, 1f) }
    }

    data class Ready(
        val info: AppUpdateInfo,
        val file: File,
        /** 已把用户带到“安装未知应用”设置页，回到前台后继续安装。 */
        val awaitingInstallPermission: Boolean = false,
    ) : UpdateState

    data class Installing(val info: AppUpdateInfo, val file: File) : UpdateState

    data class Failed(
        val reason: UpdateFailureReason,
        val info: AppUpdateInfo? = null,
        val detail: String? = null,
    ) : UpdateState
}

/** 当前状态关联的新版本信息（没有则为 null）。 */
val UpdateState.updateInfo: AppUpdateInfo?
    get() =
        when (this) {
            is UpdateState.Available -> info
            is UpdateState.Downloading -> info
            is UpdateState.Ready -> info
            is UpdateState.Installing -> info
            is UpdateState.Failed -> info
            else -> null
        }

/** 当前是否被强制更新拦截（mandatory 新版本尚未装上）。 */
val UpdateState.isForced: Boolean
    get() = updateInfo?.mandatory == true
