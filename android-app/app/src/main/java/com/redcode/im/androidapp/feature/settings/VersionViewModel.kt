package com.redcode.im.androidapp.feature.settings

import androidx.lifecycle.ViewModel
import com.redcode.im.androidapp.update.UpdateController
import com.redcode.im.androidapp.update.UpdateState
import com.redcode.im.androidapp.update.isForced
import com.redcode.im.androidapp.update.updateInfo
import kotlinx.coroutines.flow.StateFlow

/** “版本更新”页：与全局横幅/强制拦截共用同一个 [UpdateController]，自身不持有额外状态。 */
class VersionViewModel(
    private val controller: UpdateController,
) : ViewModel() {
    val state: StateFlow<UpdateState> = controller.state
    val autoDownload: StateFlow<Boolean> = controller.autoDownload
    val currentVersion: String get() = controller.currentVersion

    /** Google Play 等商店渠道：只跳转商店，不提供下载/安装与“自动下载”开关。 */
    val storeDistribution: Boolean get() = !controller.distribution.selfUpdates

    /** 打开页面时：还没有任何新版本信息就做一次手动检查（失败才会展示原因）。 */
    fun onOpened() {
        val current = controller.state.value
        if (current.updateInfo == null && current !is UpdateState.Checking) controller.requestCheck()
    }

    fun refresh() = controller.requestCheck()

    /** 直装渠道下载 APK；商店渠道由控制器改为跳转商店。 */
    fun download() = controller.requestDownload()

    fun install() = controller.requestInstall()

    fun retry() = controller.requestRetry()

    fun setAutoDownload(enabled: Boolean) = controller.setAutoDownload(enabled)

    fun canGoBack(state: UpdateState): Boolean = !state.isForced
}
