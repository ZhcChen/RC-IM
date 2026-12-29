package com.redcode.im.androidapp.core.config

import android.content.Context
import android.content.res.Configuration
import com.redcode.im.androidapp.core.model.AppLanguage
import java.util.Locale

/**
 * 给 Activity / Application / Service 的 base context 套上 [AppLanguage.startupLanguage]。
 *
 * Compose 里的文案走 `appString`（按语言取资源）；`context.getString(...)`、通知、Service 等处用 base context 的资源。
 * 这里把 base context 固定为启动语言，让它们与界面规则一致：
 * - 西语固定版、以及语言入口隐藏时：恒为西语；
 * - 正常版：按“从未选过 = 跟随系统”解析设备系统语言（不支持的语言回落西语）。用户手动选过语言时，
 *   Application 启动后读取偏好、界面渲染后 `AppLocalization` 都会通过 `AppText.useLanguage` 把进程级资源切到该语言。
 */
object AppLocaleContext {
    fun wrap(base: Context): Context {
        val configuration = Configuration(base.resources.configuration)
        // 先读系统语言（SystemLocale 首次访问时记下覆盖前的默认 Locale），再覆盖进程默认值。
        val locale = Locale.forLanguageTag(AppLanguage.startupLanguage(systemLocale = SystemLocale.current()).languageTag)
        Locale.setDefault(locale)
        configuration.setLocale(locale)
        return base.createConfigurationContext(configuration)
    }
}
