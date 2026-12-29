package com.redcode.im.androidapp.core.config

/**
 * 产品层面的功能开关。
 *
 * [languageSwitcherVisible] 决定登录页与设置页的“语言”入口是否显示。v4 起正常版恢复入口
 * （[normalEditionLanguageSwitcherVisible] = true）：可选语言见 [com.redcode.im.androidapp.core.model.AppLanguage.selectable]
 * （9 种，含简体与繁体中文），默认西班牙语。改回 false 即隐藏入口并把界面语言固定为默认语言。
 * 西语固定版（[AppEdition.SpanishFixed]）无论该常量如何都不显示入口。
 */
object AppFeatureFlags {
    /** 正常版是否提供语言切换入口（编译期常量；v4 起恢复显示）。 */
    const val normalEditionLanguageSwitcherVisible: Boolean = true

    val languageSwitcherVisible: Boolean
        get() = languageSwitcherVisible(AppEdition.current)

    fun languageSwitcherVisible(edition: AppEdition): Boolean =
        edition.fixedLanguage == null && normalEditionLanguageSwitcherVisible
}
