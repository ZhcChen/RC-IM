package com.redcode.im.androidapp.core.config

import androidx.annotation.VisibleForTesting
import com.redcode.im.androidapp.BuildConfig
import com.redcode.im.androidapp.core.model.AppLanguage

/**
 * 移动端的版本形态（011 FR-030），由 Gradle 属性 `-Predcode.edition=normal|es` 在编译期选定，
 * 写入 `BuildConfig.REDCODE_EDITION`；不传为正常版。中文特供版只在桌面端提供。
 *
 * - [Normal] 正常版：显示语言切换入口（由 [AppFeatureFlags.normalEditionLanguageSwitcherVisible] 决定，v4 起为 true），可选 9 种语言（含简体与繁体中文），默认西语。
 * - [SpanishFixed] 西语固定版：不显示语言切换入口，界面语言恒为西语，不受系统语言与已保存偏好影响。
 */
enum class AppEdition(val buildValue: String) {
    Normal("normal"),
    SpanishFixed("es"),
    ;

    /** 固定的界面语言；null 表示由用户偏好决定。 */
    val fixedLanguage: AppLanguage?
        get() = if (this == SpanishFixed) AppLanguage.Spanish else null

    companion object {
        /** 解析编译期取值；未知值回到正常版（Gradle 侧已拒绝非法值）。 */
        fun parse(value: String?): AppEdition = entries.firstOrNull { it.buildValue == value?.trim() } ?: Normal

        @Volatile
        private var override: AppEdition? = null

        /** 当前版本：测试覆盖优先，否则取 `BuildConfig.REDCODE_EDITION`。 */
        val current: AppEdition
            get() = override ?: parse(BuildConfig.REDCODE_EDITION)

        /** 仅测试使用：覆盖当前版本，传 null 恢复编译期值。 */
        @VisibleForTesting
        fun debugOverride(edition: AppEdition?) {
            override = edition
        }
    }
}
