package com.redcode.im.androidapp.core.config

import android.content.res.Resources
import androidx.annotation.VisibleForTesting
import java.util.Locale

/**
 * 设备真实的系统语言（“跟随系统”的依据）。
 *
 * [AppLocaleContext] 会把进程级 `Locale.getDefault()` 改成解析后的界面语言，之后不能再用它判断系统语言；
 * 这里优先读 `Resources.getSystem()`（系统资源不受应用 context 覆盖影响，系统语言变化时由框架更新），
 * 读不到时（JVM 单测等）回落到首次访问本对象时记下的进程默认 Locale。
 */
object SystemLocale {
    /** 首次访问时（早于 AppLocaleContext 覆盖进程默认 Locale）记下的默认值。 */
    private val processDefaultAtStart: Locale = Locale.getDefault()

    @Volatile
    private var override: Locale? = null

    fun current(): Locale =
        override
            ?: runCatching { Resources.getSystem().configuration.locales.get(0) }.getOrNull()
            ?: processDefaultAtStart

    /** 仅测试使用：覆盖系统语言，传 null 恢复真实值。 */
    @VisibleForTesting
    fun debugOverride(locale: Locale?) {
        override = locale
    }
}
