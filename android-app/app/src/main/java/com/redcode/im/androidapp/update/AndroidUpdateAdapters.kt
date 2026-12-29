package com.redcode.im.androidapp.update

import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.provider.Settings
import androidx.core.content.FileProvider
import java.io.File
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

/**
 * Android 薄适配层：Intent / FileProvider / “安装未知应用”权限。
 *
 * 安装方式选 `ACTION_VIEW` + `application/vnd.android.package-archive` 而不是 PackageInstaller：
 * 前者由系统安装器负责确认界面与结果，不需要自建 session、提交 IntentSender 与结果广播；
 * 本应用只需把已校验的 APK 交出去，成功后进程被系统替换，取消则回到前台（见 [UpdateController.onForeground]）。
 *
 * API 24–25 没有 per-app 的“未知应用”授权（`canRequestPackageInstalls` 与
 * `ACTION_MANAGE_UNKNOWN_APP_SOURCES` 均为 API 26+）：那里依赖全局“未知来源”开关，系统安装器在未开启时
 * 会自己弹出引导，因此 [canInstallPackages] 恒为 true、不预先引导。
 */
class AndroidApkInstaller(
    context: Context,
) : ApkInstaller {
    private val appContext = context.applicationContext

    override fun canInstallPackages(): Boolean =
        Build.VERSION.SDK_INT < Build.VERSION_CODES.O || appContext.packageManager.canRequestPackageInstalls()

    override fun openInstallPermissionSettings(): Boolean {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) return false
        val intent =
            Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:${appContext.packageName}"))
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        return try {
            appContext.startActivity(intent)
            true
        } catch (_: ActivityNotFoundException) {
            false
        } catch (_: SecurityException) {
            false
        }
    }

    override fun install(apk: File): InstallLaunchResult {
        val uri =
            try {
                FileProvider.getUriForFile(appContext, "${appContext.packageName}.fileprovider", apk)
            } catch (error: IllegalArgumentException) {
                return InstallLaunchResult.Failed(error.message)
            }
        val intent =
            Intent(Intent.ACTION_VIEW)
                .setDataAndType(uri, APK_MIME_TYPE)
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_ACTIVITY_NEW_TASK)
        return try {
            appContext.startActivity(intent)
            InstallLaunchResult.Launched
        } catch (error: ActivityNotFoundException) {
            InstallLaunchResult.Failed(error.message)
        } catch (error: SecurityException) {
            InstallLaunchResult.Failed(error.message)
        }
    }

    private companion object {
        const val APK_MIME_TYPE = "application/vnd.android.package-archive"
    }
}

/**
 * Google Play 商品页跳转：先 `market://details?id=…`（由 Play 商店或其它商店应用处理），
 * 没有可处理的应用时回落到 `https://play.google.com/store/apps/details?id=…`。
 */
class AndroidPlayStoreLauncher(
    context: Context,
    private val packageName: String = context.applicationContext.packageName,
) : StoreLauncher {
    private val appContext = context.applicationContext

    override fun openStorePage(): Boolean =
        listOf(PlayStoreLinks.marketUri(packageName), PlayStoreLinks.webUri(packageName)).any { uri ->
            val intent = Intent(Intent.ACTION_VIEW, Uri.parse(uri)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            try {
                appContext.startActivity(intent)
                true
            } catch (_: ActivityNotFoundException) {
                false
            } catch (_: SecurityException) {
                false
            }
        }
}

/** 商店渠道不安装 APK：占位安装器，控制器在该渠道下从不调用。 */
internal object StoreDistributionApkInstaller : ApkInstaller {
    override fun canInstallPackages(): Boolean = false

    override fun openInstallPermissionSettings(): Boolean = false

    override fun install(apk: File): InstallLaunchResult = InstallLaunchResult.Failed("store distribution")
}

/** “自动下载更新”偏好，存本地 SharedPreferences，默认开。 */
class SharedPreferencesUpdatePreferences(
    context: Context,
) : UpdatePreferences {
    private val prefs = context.applicationContext.getSharedPreferences(FILE_NAME, Context.MODE_PRIVATE)
    private val value = MutableStateFlow(prefs.getBoolean(KEY_AUTO_DOWNLOAD, true))
    override val autoDownload: StateFlow<Boolean> = value.asStateFlow()

    override fun setAutoDownload(enabled: Boolean) {
        prefs.edit().putBoolean(KEY_AUTO_DOWNLOAD, enabled).apply()
        value.value = enabled
    }

    private companion object {
        const val FILE_NAME = "redcode_update_prefs"
        const val KEY_AUTO_DOWNLOAD = "auto_download"
    }
}

/** 装配真实运行时依赖（下载器、安装器、偏好、缓存目录、当前版本）。 */
class UpdateRuntime(
    val downloader: UpdateDownloader,
    val installer: ApkInstaller,
    val preferences: UpdatePreferences,
    val files: UpdateFiles,
    val versionCode: Long,
    val versionName: String,
    val distribution: UpdateDistribution = UpdateDistribution.Direct,
    val storeLauncher: StoreLauncher? = null,
) {
    companion object {
        fun android(
            context: Context,
            versionCode: Long,
            versionName: String,
            distribution: UpdateDistribution = UpdateDistribution.Direct,
        ): UpdateRuntime =
            UpdateRuntime(
                downloader = OkHttpUpdateDownloader(),
                installer = if (distribution.selfUpdates) AndroidApkInstaller(context) else StoreDistributionApkInstaller,
                preferences = SharedPreferencesUpdatePreferences(context),
                files = UpdateFiles(File(context.applicationContext.cacheDir, "updates")),
                versionCode = versionCode,
                versionName = versionName,
                distribution = distribution,
                storeLauncher = if (distribution.selfUpdates) null else AndroidPlayStoreLauncher(context),
            )
    }
}
