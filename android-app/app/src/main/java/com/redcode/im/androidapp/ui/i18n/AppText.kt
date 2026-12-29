package com.redcode.im.androidapp.ui.i18n

import android.content.Context
import android.content.res.Configuration
import android.content.res.Resources
import androidx.annotation.PluralsRes
import androidx.annotation.StringRes
import com.redcode.im.androidapp.core.model.AppLanguage
import java.util.Locale

/**
 * 非 Composable 代码（ViewModel、Repository、通知、Toast 等）取本地化文案的统一入口。
 *
 * Composable 内仍优先使用 [appString]；这里使用进程级资源，由 Application 在启动时安装，
 * 之后随界面语言变化（[useLanguage]）同步。单元测试没有 Android 资源，未安装时委托测试侧解析器
 * （`AppTextTestResolver`，按简体中文资源解析），因此既有中文断言保持不变。
 */
object AppText {
    @Volatile
    private var resources: Resources? = null

    /** 安装进程级资源；传入的 context 应已套用固定语言（见 AppLocaleContext）。 */
    fun install(context: Context) {
        resources = context.resources
    }

    /** 语言切换入口可见时，随界面语言同步进程级资源。 */
    fun useLanguage(context: Context, language: AppLanguage) {
        val configuration = Configuration(context.resources.configuration).apply {
            setLocale(Locale.forLanguageTag(language.languageTag))
        }
        resources = context.createConfigurationContext(configuration).resources
    }

    /** 仅测试用：强制指定当前界面语言（null 表示按真实资源判断）。 */
    @Volatile
    internal var languageOverride: AppLanguage? = null

    /**
     * 当前进程级资源对应的界面语言；未安装资源（单元测试按简体中文解析）视为简体中文。
     * 资源语言不在 9 种之内时（理论上不会出现）按默认语言西语处理。
     */
    fun currentLanguage(): AppLanguage {
        languageOverride?.let { return it }
        val locale = resources?.configuration?.locales?.get(0) ?: return AppLanguage.SimplifiedChinese
        return AppLanguage.fromLocale(locale) ?: AppLanguage.Default
    }

    /**
     * 请求头 `X-App-Lang` 的取值（T051）：服务端只认 `es` / `zh`（`api/src/i18n/mod.rs`），中文界面发 `zh`，
     * 其余界面回落 `es`。未安装资源（单元测试、进程刚启动）时发 `es`，与此前固定值一致。
     * 该头只影响 HTTP 错误响应的文案，不影响系统消息、推送与成功响应。
     */
    fun serverLanguageHeader(): String {
        val language = languageOverride ?: resources?.configuration?.locales?.get(0)?.let(AppLanguage::fromLocale)
        return if (language?.isChinese == true) "zh" else "es"
    }

    /** 仅测试用：强制指定当前界面是否为中日韩语言（null 表示按真实资源判断）。 */
    @Volatile
    internal var cjkUiOverride: Boolean? = null

    /**
     * 当前界面语言本身是否为中日韩文。是则客户端本地化文案含 CJK 属正常，不能当作"中文泄漏"；
     * 未安装资源（单元测试按简体中文解析）视为 true。
     */
    fun isCjkUiLanguage(): Boolean {
        cjkUiOverride?.let { return it }
        val current = resources ?: return true
        val language = current.configuration.locales.get(0)?.language
        return language == "zh" || language == "ja" || language == "ko"
    }

    fun string(@StringRes id: Int, vararg args: Any): String {
        val current = resources ?: return testFallback(id, args)
        return current.getString(id, *args)
    }

    /** 011 T052（L2）：带数量的句子按语言复数规则取词形（俄语 1 / 2–4 / 5+ 等），[count] 同时作为格式参数之外的选择依据。 */
    fun plural(@PluralsRes id: Int, count: Int, vararg args: Any): String {
        val current = resources ?: return testPluralFallback(id, count, args)
        return current.getQuantityString(id, count, *args)
    }

    private fun testPluralFallback(id: Int, count: Int, args: Array<out Any>): String =
        runCatching {
            val resolver = Class.forName("com.redcode.im.androidapp.ui.i18n.AppTextTestResolver")
            val instance = resolver.getField("INSTANCE").get(null)
            resolver.getMethod("resolvePlural", Int::class.javaPrimitiveType, Int::class.javaPrimitiveType, Array<Any>::class.java)
                .invoke(instance, id, count, args.map { it }.toTypedArray()) as String
        }.getOrElse { "plurals#$id" }

    private fun testFallback(id: Int, args: Array<out Any>): String =
        runCatching {
            val resolver = Class.forName("com.redcode.im.androidapp.ui.i18n.AppTextTestResolver")
            val instance = resolver.getField("INSTANCE").get(null)
            resolver.getMethod("resolve", Int::class.javaPrimitiveType, Array<Any>::class.java)
                .invoke(instance, id, args.map { it }.toTypedArray()) as String
        }.getOrElse { "string#$id" }
}
