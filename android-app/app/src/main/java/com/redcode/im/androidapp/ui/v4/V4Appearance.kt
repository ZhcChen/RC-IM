package com.redcode.im.androidapp.ui.v4

import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.theme.V4Tokens

/** v4 主题模式（对应原型“外观 → 主题”：浅色 / 深色 / 跟随系统）。 */
enum class V4ThemeMode(val persistedId: String, @param:StringRes val labelRes: Int) {
    Light("light", R.string.v4_theme_light),
    Dark("dark", R.string.v4_theme_dark),
    System("system", R.string.v4_theme_system),
    ;

    fun isDark(systemDark: Boolean): Boolean =
        when (this) {
            Light -> false
            Dark -> true
            System -> systemDark
        }

    companion object {
        /**
         * 默认跟随系统（011 T031）：全部页面都已有 v4 深色配色，没设置过偏好（或偏好值非法）的用户随系统浅色 / 深色；
         * 用户在外观页手动选的浅色 / 深色 / 跟随系统照常生效。T027～T030 移植期间曾固定浅色。
         */
        val Default = System

        fun fromPersisted(raw: String?): V4ThemeMode = entries.firstOrNull { it.persistedId == raw } ?: Default
    }
}

/**
 * v4 字号档位（对应原型“外观 → 聊天字号”）。原型是 12–22px 连续滑块、默认 15px；
 * 原生端收敛为 4 档，聊天正文分别为 13 / 15 / 17 / 19sp（标准档 = 原型默认 15px）。
 * 只缩放聊天正文类文字，时间、状态等辅助文字与界面框架文字保持令牌字号（见紧凑布局经验文档）。
 */
enum class V4FontScale(val persistedId: String, val messageSp: Int, @param:StringRes val labelRes: Int) {
    Small("small", 13, R.string.v4_font_small),
    Standard("standard", 15, R.string.v4_font_standard),
    Large("large", 17, R.string.v4_font_large),
    ExtraLarge("extra_large", 19, R.string.v4_font_extra_large),
    ;

    /** 相对标准档的缩放系数（聊天正文、行高按此系数换算）。 */
    val factor: Float get() = messageSp / Standard.messageSp.toFloat()

    /** 按档位缩放一个基准字号（sp），保留一位小数，避免浮点误差导致不同端取整不一致。 */
    fun scale(baseSp: Float): Float = Math.round(baseSp * factor * 10f) / 10f

    companion object {
        val Default = Standard

        fun fromPersisted(raw: String?): V4FontScale = entries.firstOrNull { it.persistedId == raw } ?: Default
    }
}

/** 9 种主色：id 与 `ui-v4/shared/accents.js` 一致；界面名称只走本地化资源（令牌里的中文名不直接显示）。 */
object V4Accents {
    /** 默认主色：天空蓝。 */
    const val DEFAULT_ID: String = "telegram"

    val ids: List<String> = V4Tokens.Accents.map { it.id }

    /** 未知或空的 id（旧版本写入、手工改坏）回落到默认主色。 */
    fun normalize(raw: String?): String = raw?.takeIf { it in ids } ?: DEFAULT_ID

    fun accent(id: String): V4Tokens.Accent = V4Tokens.accent(normalize(id))

    @StringRes
    fun nameRes(id: String): Int =
        when (normalize(id)) {
            "chatly" -> R.string.v4_accent_chatly
            "violet" -> R.string.v4_accent_violet
            "pink" -> R.string.v4_accent_pink
            "orange" -> R.string.v4_accent_orange
            "green" -> R.string.v4_accent_green
            "indigo" -> R.string.v4_accent_indigo
            "rose" -> R.string.v4_accent_rose
            "graphite" -> R.string.v4_accent_graphite
            else -> R.string.v4_accent_telegram
        }
}

/** v4 外观偏好（只存本机，FR-029）。 */
data class V4Appearance(
    val themeMode: V4ThemeMode = V4ThemeMode.Default,
    val accentId: String = V4Accents.DEFAULT_ID,
    val fontScale: V4FontScale = V4FontScale.Default,
    /** 大表情动效（原型“大表情动效”）：关闭时单发 1～3 个表情只放大显示静态图。默认开。 */
    val bigEmojiAnimation: Boolean = true,
    /** 链接预览显示（原型“显示链接预览”）：关闭时不请求预览、发送不带预览、收到的消息不显示卡片。默认开。 */
    val linkPreviewDisplay: Boolean = true,
    /** 聊天背景（011 T030，原型“外观 → 聊天背景”）：`classic / sky / mint / peach / violet / plain`，未知值回落经典。 */
    val wallpaperId: String = DEFAULT_WALLPAPER_ID,
) {
    fun normalized(): V4Appearance = copy(accentId = V4Accents.normalize(accentId))

    companion object {
        val Default = V4Appearance()

        /** 从持久化的原始字符串还原；任一字段缺失或非法时按字段回落默认值。 */
        fun fromPersisted(
            themeMode: String?,
            accentId: String?,
            fontScale: String?,
            bigEmojiAnimation: Boolean? = null,
            linkPreviewDisplay: Boolean? = null,
            wallpaperId: String? = null,
        ): V4Appearance =
            V4Appearance(
                themeMode = V4ThemeMode.fromPersisted(themeMode),
                accentId = V4Accents.normalize(accentId),
                fontScale = V4FontScale.fromPersisted(fontScale),
                bigEmojiAnimation = bigEmojiAnimation ?: true,
                linkPreviewDisplay = linkPreviewDisplay ?: true,
                wallpaperId = wallpaperId?.takeIf { it in WALLPAPER_IDS } ?: DEFAULT_WALLPAPER_ID,
            )

        const val DEFAULT_WALLPAPER_ID: String = "classic"

        val WALLPAPER_IDS: Set<String> = setOf("classic", "sky", "mint", "peach", "violet", "plain")
    }
}
