package com.redcode.im.androidapp.update

import java.util.Locale

/** 强制更新的原因（011 T031，口径同 iOS `AppUpdateGate.ForcedReason`）。 */
enum class ForcedUpdateReason {
    /** `/versions/latest` 返回 `mandatory = true`：服务端按构建号累积判断（当前与最新之间任一版本强制，FR-061）。 */
    Mandatory,

    /** 接口或 WebSocket 握手返回 426 / `42601`：当前构建号低于服务端 `min_supported_build`（FR-052）。 */
    UnsupportedBuild,
}

/** 更新提示的判定结果：不提示 / 可选更新弹窗 / 强制更新阻断页。 */
sealed interface UpdateGate {
    data object None : UpdateGate

    data class Optional(val info: AppUpdateInfo) : UpdateGate

    /** [info] 为空表示还没拿到可更新的版本信息（426 之后版本检查仍在进行或失败）。 */
    data class Forced(val info: AppUpdateInfo?, val reason: ForcedUpdateReason) : UpdateGate

    companion object {
        /**
         * - 收到 426 / 42601：一律强制，即使版本检查说不是强制版本（服务端最低构建号优先）；
         * - 有更新且 `mandatory`：强制；
         * - 有更新、非强制、且本次运行没点过“稍后”（按构建号）：可选更新；
         * - 其余不提示。
         */
        fun evaluate(state: UpdateState, serverRequiresUpgrade: Boolean, dismissedBuild: Long?): UpdateGate {
            val info = state.updateInfo
            if (serverRequiresUpgrade) return Forced(info, ForcedUpdateReason.UnsupportedBuild)
            if (info == null) return None
            if (info.mandatory) return Forced(info, ForcedUpdateReason.Mandatory)
            return if (dismissedBuild == info.buildNumber) None else Optional(info)
        }
    }
}

/** 更新说明按行拆成列表项（去掉 `- ` / `* ` / `• ` / `· ` 前缀与空行）。 */
fun releaseNoteLines(notes: String?): List<String> =
    notes.orEmpty()
        .lines()
        .map { line ->
            var text = line.trim()
            for (marker in listOf("- ", "* ", "• ", "· ")) {
                if (text.startsWith(marker)) text = text.removePrefix(marker)
            }
            text.trim()
        }
        .filter { it.isNotEmpty() }

/** 安装包大小（“86.4 MB”）；未知或非正数返回 null。 */
fun formatUpdateSize(bytes: Long?): String? {
    val size = bytes?.takeIf { it > 0 } ?: return null
    val units = listOf("B", "KB", "MB", "GB")
    var value = size.toDouble()
    var index = 0
    while (value >= 1024 && index < units.lastIndex) {
        value /= 1024
        index++
    }
    return if (index == 0) "$size B" else String.format(Locale.ROOT, "%.1f %s", value, units[index])
}

/** 下载百分比（0..100）；总大小未知为 null。 */
val UpdateState.Downloading.percent: Int?
    get() = fraction?.let { (it * 100).toInt().coerceIn(0, 100) }
