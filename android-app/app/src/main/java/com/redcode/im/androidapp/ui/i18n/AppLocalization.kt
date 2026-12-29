package com.redcode.im.androidapp.ui.i18n

import android.content.res.Configuration
import android.content.res.Resources
import androidx.annotation.StringRes
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.remember
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import com.redcode.im.androidapp.core.config.AppEdition
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.R
import java.util.Locale

private val LocalAppResources = staticCompositionLocalOf<Resources> {
    error("App localization has not been provided")
}

/** 实际生效的具体界面语言（“跟随系统”已解析）。 */
val LocalAppLanguage = staticCompositionLocalOf { AppLanguage.Default }

/** 用户的语言选择（可能是 [AppLanguage.FollowSystem]），语言列表打勾用。 */
val LocalAppLanguageChoice = staticCompositionLocalOf { AppLanguage.FollowSystem }

@Composable
fun AppLocalization(
    language: AppLanguage,
    content: @Composable () -> Unit,
) {
    // 西语固定版：无论偏好如何都按西语渲染；“跟随系统”按设备系统语言解析（011 FR-030）。
    val context = LocalContext.current
    val baseConfiguration = LocalConfiguration.current
    // 系统语言变化会触发配置变更（Activity 重建 / LocalConfiguration 更新），这里随之重新解析。
    val effectiveLanguage = remember(language, baseConfiguration) { AppLanguage.effective(language) }
    val resources =
        remember(context, baseConfiguration, effectiveLanguage) {
            val configuration = Configuration(baseConfiguration).apply {
                setLocale(Locale.forLanguageTag(effectiveLanguage.languageTag))
            }
            context.createConfigurationContext(configuration).resources
        }
    SideEffect { AppText.useLanguage(context, effectiveLanguage) }
    CompositionLocalProvider(
        LocalAppResources provides resources,
        LocalAppLanguage provides effectiveLanguage,
        LocalAppLanguageChoice provides (AppEdition.current.fixedLanguage ?: language),
        content = content,
    )
}

@Composable
fun appString(
    @StringRes id: Int,
    vararg formatArgs: Any,
): String = LocalAppResources.current.getString(id, *formatArgs)

/** 011 T052（L2）：Composable 内取复数词形（随界面语言），对应非 Composable 的 [AppText.plural]。 */
@Composable
fun appPlural(
    @androidx.annotation.PluralsRes id: Int,
    count: Int,
    vararg formatArgs: Any,
): String = LocalAppResources.current.getQuantityString(id, count, *formatArgs)

/** 语言列表 / 摘要里的名称：具体语言用原语写法；“跟随系统”随界面语言翻译。 */
@Composable
fun appLanguageName(language: AppLanguage): String =
    if (language == AppLanguage.FollowSystem) appString(R.string.language_follow_system) else language.nativeName
