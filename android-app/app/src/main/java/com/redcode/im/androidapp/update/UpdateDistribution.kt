package com.redcode.im.androidapp.update

/**
 * 分发渠道（构建期由 Gradle 属性 `redcode.distribution` 写入 `BuildConfig.REDCODE_DISTRIBUTION`）。
 *
 * - [Direct]：官网/后台分发，应用内下载 APK、校验后交给系统安装器；版本检查走 `stable` 渠道。
 * - [Play]：Google Play 渠道包，不下载、不安装 APK（清单也不含 REQUEST_INSTALL_PACKAGES），
 *   有新版本时只引导去 Play 商品页；版本检查走独立的 `google-play` 渠道，后台未登记即视为无更新。
 */
enum class UpdateDistribution(
    val buildValue: String,
    /** `/versions/latest` 的 channel 参数。 */
    val versionChannel: String,
) {
    Direct(buildValue = "direct", versionChannel = "stable"),
    Play(buildValue = "play", versionChannel = "google-play"),
    ;

    /** 是否由应用自己下载并安装 APK。 */
    val selfUpdates: Boolean get() = this == Direct

    companion object {
        fun fromBuildValue(value: String): UpdateDistribution {
            val normalized = value.trim().lowercase()
            return entries.firstOrNull { it.buildValue == normalized }
                ?: throw IllegalArgumentException("Unsupported distribution: $value")
        }
    }
}

/** 应用商店跳转端口：Android 适配层负责 `market://` 与网页回落。 */
fun interface StoreLauncher {
    /** 打开本应用的商店商品页；所有方式都失败返回 false。 */
    fun openStorePage(): Boolean
}

/** Google Play 商品页地址（`market://` 优先，失败回落网页）。 */
object PlayStoreLinks {
    fun marketUri(packageName: String): String = "market://details?id=$packageName"

    fun webUri(packageName: String): String = "https://play.google.com/store/apps/details?id=$packageName"
}
