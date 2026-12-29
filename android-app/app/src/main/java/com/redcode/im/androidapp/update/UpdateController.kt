package com.redcode.im.androidapp.update

import java.io.File
import java.io.IOException
import java.util.concurrent.atomic.AtomicBoolean
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.network.ClientUpgradeSignal
import com.redcode.im.androidapp.ui.i18n.AppText

/**
 * Android 自动更新状态机（idle/checking/upToDate/available/downloading/ready/installing/failed），
 * 与桌面端 update_controller.dart 同构。纯 JVM：网络、下载、安装、偏好都经端口注入。
 *
 * 所有耗时操作在内部 `busy` 闸门内串行：检查/下载/安装同一时刻只会有一个在跑，重复触发被忽略。
 */
class UpdateController(
    private val scope: CoroutineScope,
    private val source: UpdateSource,
    private val downloader: UpdateDownloader,
    private val installer: ApkInstaller,
    private val files: UpdateFiles,
    private val preferences: UpdatePreferences,
    private val currentVersionCode: Long,
    private val currentVersionName: String,
    private val ioDispatcher: CoroutineDispatcher = Dispatchers.IO,
    private val clock: () -> Long = System::currentTimeMillis,
    private val checkIntervalMillis: Long = UpdateScheduler.DEFAULT_INTERVAL_MILLIS,
    /** 任一接口 / WS 握手收到 426 / 42601 时被置位（011 T031）；null 表示不接入。 */
    private val upgradeSignal: ClientUpgradeSignal? = null,
    /** Play 渠道不下载/安装 APK，只经 [storeLauncher] 跳转商店。 */
    val distribution: UpdateDistribution = UpdateDistribution.Direct,
    private val storeLauncher: StoreLauncher? = null,
) {
    init {
        require(distribution.selfUpdates || storeLauncher != null) { "Store distribution requires a StoreLauncher" }
    }

    private val _state = MutableStateFlow<UpdateState>(UpdateState.Idle)
    val state: StateFlow<UpdateState> = _state.asStateFlow()

    /** 收到过服务端“客户端版本过低”（426 / 42601）。 */
    val serverRequiresUpgrade: StateFlow<Boolean> = upgradeSignal?.raised ?: MutableStateFlow(false)

    private val _dismissedBuild = MutableStateFlow<Long?>(null)

    /** 用户点了“稍后”的构建号；强制更新不受影响。 */
    val dismissedBuild: StateFlow<Long?> = _dismissedBuild.asStateFlow()

    val autoDownload: StateFlow<Boolean> get() = preferences.autoDownload

    val currentVersion: String get() = currentVersionName

    private val busy = AtomicBoolean(false)

    init {
        // 收到 426：立即阻断（判定见 [gate]），并检查一次版本以拿到更新信息（已拿到就不重复请求）。
        upgradeSignal?.let { signal ->
            scope.launch {
                signal.raised.collect { raised ->
                    if (raised && _state.value.updateInfo == null) check(manual = false)
                }
            }
        }
    }

    /** 当前判定：不提示 / 可选更新 / 强制更新。 */
    fun gate(): UpdateGate = UpdateGate.evaluate(_state.value, serverRequiresUpgrade.value, _dismissedBuild.value)

    @Volatile
    private var lastCheckAt: Long? = null

    fun setAutoDownload(enabled: Boolean) = preferences.setAutoDownload(enabled)

    /** 忽略可选更新；强制更新（mandatory 或 426）不能被忽略。 */
    fun dismiss() {
        val gate = gate() as? UpdateGate.Optional ?: return
        _dismissedBuild.value = gate.info.buildNumber
    }

    // ---- 非挂起入口（界面调用） ----

    fun requestCheck() {
        scope.launch { check(manual = true) }
    }

    fun requestDownload() {
        scope.launch { download() }
    }

    fun requestInstall() {
        scope.launch { install() }
    }

    fun requestRetry() {
        scope.launch { retry() }
    }

    /** 应用回到前台（ON_RESUME）：接上“未知来源”授权后的安装；系统安装器被取消后恢复按钮。 */
    fun onForeground() {
        // 商店渠道从不进入 Ready/Installing，也没有“未知来源”授权流程。
        if (!distribution.selfUpdates) return
        when (val current = _state.value) {
            is UpdateState.Ready ->
                if (current.awaitingInstallPermission) {
                    scope.launch {
                        if (installer.canInstallPackages()) {
                            install()
                        } else {
                            _state.value = UpdateState.Failed(UpdateFailureReason.InstallPermissionDenied, current.info)
                        }
                    }
                }
            is UpdateState.Installing -> _state.value = UpdateState.Ready(current.info, current.file)
            else -> Unit
        }
    }

    // ---- 挂起实现（也供单测直接调用） ----

    /** 距上次成功检查不足间隔则跳过（返回 true）；否则做一次静默后台检查。强制更新状态下不节流（用户可能刚更新完）。 */
    suspend fun checkIfDue(): Boolean {
        val last = lastCheckAt
        if (gate() !is UpdateGate.Forced && last != null && clock() - last in 0 until checkIntervalMillis) return true
        return check(manual = false)
    }

    /** @return 是否成功拿到服务端结果；被闸门挡住或失败返回 false。 */
    suspend fun check(manual: Boolean): Boolean {
        if (!busy.compareAndSet(false, true)) return false
        try {
            return runCheck(manual)
        } finally {
            busy.set(false)
        }
    }

    /** 直装渠道下载 APK；商店渠道改为跳转商店商品页（不触碰下载器/安装器）。 */
    suspend fun download() {
        if (!busy.compareAndSet(false, true)) return
        try {
            if (!distribution.selfUpdates) {
                openStore()
                return
            }
            val current = _state.value
            if (current is UpdateState.Ready || current is UpdateState.Installing) return
            val info = current.updateInfo ?: return
            runDownload(info)
        } finally {
            busy.set(false)
        }
    }

    suspend fun install() {
        if (!busy.compareAndSet(false, true)) return
        try {
            if (!distribution.selfUpdates) {
                openStore()
                return
            }
            runInstall()
        } finally {
            busy.set(false)
        }
    }

    suspend fun retry() {
        val current = _state.value as? UpdateState.Failed
        if (current == null) {
            check(manual = true)
            return
        }
        when {
            current.info == null || current.reason == UpdateFailureReason.MissingChecksum -> check(manual = true)
            !distribution.selfUpdates -> download()
            current.reason == UpdateFailureReason.InstallPermissionDenied ||
                current.reason == UpdateFailureReason.InstallFailed -> install()
            else -> download()
        }
    }

    private suspend fun runCheck(manual: Boolean): Boolean {
        val before = _state.value
        val showChecking = manual && before.updateInfo == null
        if (showChecking) _state.value = UpdateState.Checking(manual = true)
        val info =
            try {
                source.fetchLatest()
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                // 后台检查失败保持安静（恢复检查前状态）；手动检查才展示原因。
                _state.value =
                    if (showChecking) {
                        UpdateState.Failed(UpdateFailureReason.Network, null, error.message)
                    } else {
                        before
                    }
                return false
            }
        lastCheckAt = clock()
        if (info == null || !VersionComparator.isNewer(info.buildNumber, info.version, currentVersionCode, currentVersionName)) {
            _state.value = UpdateState.UpToDate
            _dismissedBuild.value = null
            // 426 之后重新检查确认没有可更新的版本（服务端配置已撤销等）：解除阻断，下一次 426 会再次触发。
            upgradeSignal?.reset()
            runCatching { files.cleanupExcept(null) }
            return true
        }
        val dismissed = _dismissedBuild.value
        if (dismissed != null && dismissed != info.buildNumber) _dismissedBuild.value = null
        if (!distribution.selfUpdates) {
            // 商店渠道：只提示新版本（含强制更新），由用户点击后跳转商店；从不自动下载。
            _state.value = UpdateState.Available(info)
            return true
        }
        when {
            before is UpdateState.Ready && before.info.buildNumber == info.buildNumber -> {
                _state.value = before.copy(info = info)
            }
            before is UpdateState.Installing && before.info.buildNumber == info.buildNumber -> Unit
            else -> {
                _state.value = UpdateState.Available(info)
                // 强制更新不受“自动下载”开关影响。
                if (info.mandatory || preferences.autoDownload.value) runDownload(info)
            }
        }
        return true
    }

    private suspend fun runDownload(info: AppUpdateInfo) {
        val checksum = info.checksum?.takeIf { it.isNotBlank() }
        if (checksum == null) {
            fail(UpdateFailureReason.MissingChecksum, info)
            return
        }
        val code = info.buildNumber
        val apk = files.apk(code)
        // 已下载且校验通过则直接复用；否则删除后重下。
        if (apk.exists()) {
            if (verify(apk, info, checksum) == UpdateVerifyResult.Ok) {
                _state.value = UpdateState.Ready(info, apk)
                return
            }
            apk.delete()
        }
        _state.value = UpdateState.Downloading(info, 0, info.fileSize)
        try {
            files.prepare(code)
        } catch (error: IOException) {
            fail(UpdateFailureReason.Storage, info, error.message)
            return
        }
        val part = files.part(code)
        part.delete()
        val url =
            try {
                source.resolveDownloadUrl(info)
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                fail(UpdateFailureReason.Network, info, error.message)
                return
            }
        try {
            downloader.download(url, part) { received, total ->
                _state.value = UpdateState.Downloading(info, received, total ?: info.fileSize)
            }
        } catch (error: CancellationException) {
            part.delete()
            throw error
        } catch (error: UpdateStorageException) {
            part.delete()
            fail(UpdateFailureReason.Storage, info, error.message)
            return
        } catch (error: Exception) {
            part.delete()
            fail(UpdateFailureReason.Network, info, error.message)
            return
        }
        when (verify(part, info, checksum)) {
            UpdateVerifyResult.Ok -> Unit
            UpdateVerifyResult.Missing -> {
                fail(UpdateFailureReason.NoPackage, info)
                return
            }
            UpdateVerifyResult.SizeMismatch -> {
                part.delete()
                fail(UpdateFailureReason.SizeMismatch, info)
                return
            }
            UpdateVerifyResult.ChecksumMismatch -> {
                part.delete()
                fail(UpdateFailureReason.ChecksumMismatch, info)
                return
            }
        }
        try {
            files.commit(part, apk)
        } catch (error: IOException) {
            part.delete()
            fail(UpdateFailureReason.Storage, info, error.message)
            return
        }
        _state.value = UpdateState.Ready(info, apk)
    }

    private suspend fun runInstall() {
        val current = _state.value
        val info: AppUpdateInfo
        val file: File
        when (current) {
            is UpdateState.Ready -> {
                info = current.info
                file = current.file
            }
            is UpdateState.Failed -> {
                info = current.info ?: return
                file = files.apk(info.buildNumber)
            }
            else -> return
        }
        val checksum = info.checksum?.takeIf { it.isNotBlank() }
        if (checksum == null) {
            fail(UpdateFailureReason.MissingChecksum, info)
            return
        }
        // 安装前再校验一次：缓存目录里的文件可能被替换或损坏。
        when (verify(file, info, checksum)) {
            UpdateVerifyResult.Ok -> Unit
            UpdateVerifyResult.Missing -> {
                fail(UpdateFailureReason.NoPackage, info)
                return
            }
            UpdateVerifyResult.SizeMismatch -> {
                file.delete()
                fail(UpdateFailureReason.SizeMismatch, info)
                return
            }
            UpdateVerifyResult.ChecksumMismatch -> {
                file.delete()
                fail(UpdateFailureReason.ChecksumMismatch, info)
                return
            }
        }
        if (!installer.canInstallPackages()) {
            _state.value = UpdateState.Ready(info, file, awaitingInstallPermission = true)
            if (!installer.openInstallPermissionSettings()) {
                fail(UpdateFailureReason.InstallPermissionDenied, info)
            }
            return
        }
        _state.value = UpdateState.Installing(info, file)
        when (val result = installer.install(file)) {
            InstallLaunchResult.Launched -> Unit
            is InstallLaunchResult.Failed -> fail(UpdateFailureReason.InstallFailed, info, result.detail)
        }
    }

    /** 商店渠道：打开商店商品页；成功后保持（或恢复为）“有新版本”，失败才进入 StoreUnavailable。 */
    private fun openStore() {
        val info = _state.value.updateInfo ?: return
        val launcher = storeLauncher ?: return
        val opened =
            try {
                launcher.openStorePage()
            } catch (error: RuntimeException) {
                fail(UpdateFailureReason.StoreUnavailable, info, error.message)
                return
            }
        if (opened) {
            _state.value = UpdateState.Available(info)
        } else {
            fail(UpdateFailureReason.StoreUnavailable, info)
        }
    }

    private suspend fun verify(
        file: File,
        info: AppUpdateInfo,
        checksum: String,
    ): UpdateVerifyResult = withContext(ioDispatcher) { UpdatePackageVerifier.verify(file, info.fileSize, checksum) }

    private fun fail(
        reason: UpdateFailureReason,
        info: AppUpdateInfo?,
        detail: String? = null,
    ) {
        _state.value = UpdateState.Failed(reason, info, detail)
    }

    companion object {
        /** 未接入真实服务（单测/预览）时使用：永远“已是最新”。 */
        fun disabled(scope: CoroutineScope): UpdateController =
            UpdateController(
                scope = scope,
                source =
                    object : UpdateSource {
                        override suspend fun fetchLatest(): AppUpdateInfo? = null

                        override suspend fun resolveDownloadUrl(info: AppUpdateInfo): String = error(AppText.string(R.string.g4_update_disabled))
                    },
                downloader =
                    object : UpdateDownloader {
                        override suspend fun download(
                            url: String,
                            target: File,
                            onProgress: (received: Long, total: Long?) -> Unit,
                        ) = error(AppText.string(R.string.g4_update_disabled))
                    },
                installer =
                    object : ApkInstaller {
                        override fun canInstallPackages(): Boolean = false

                        override fun openInstallPermissionSettings(): Boolean = false

                        override fun install(apk: File): InstallLaunchResult = InstallLaunchResult.Failed(AppText.string(R.string.g4_update_disabled))
                    },
                files = UpdateFiles(File(System.getProperty("java.io.tmpdir") ?: ".", "redcode-updates-disabled")),
                preferences = InMemoryUpdatePreferences(),
                currentVersionCode = Long.MAX_VALUE,
                currentVersionName = "0",
            )
    }
}

/** 应用存活且在前台期间：约 8 秒后首次检查，之后每 6 小时复查；失败后 15 分钟再试。 */
class UpdateScheduler(
    private val controller: UpdateController,
    private val initialDelayMillis: Long = DEFAULT_INITIAL_DELAY_MILLIS,
    private val intervalMillis: Long = DEFAULT_INTERVAL_MILLIS,
    private val retryDelayMillis: Long = DEFAULT_RETRY_DELAY_MILLIS,
) {
    suspend fun run() {
        delay(initialDelayMillis)
        while (true) {
            val ok = controller.checkIfDue()
            delay(if (ok) intervalMillis else retryDelayMillis)
        }
    }

    companion object {
        const val DEFAULT_INITIAL_DELAY_MILLIS = 8_000L
        const val DEFAULT_INTERVAL_MILLIS = 6 * 60 * 60 * 1000L
        const val DEFAULT_RETRY_DELAY_MILLIS = 15 * 60 * 1000L
    }
}
