package com.redcode.im.androidapp.data.translation

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class TranslationTextTest {
    @Test
    fun hasTranslatableText_requiresRealLetters() {
        assertTrue(hasTranslatableText("你好"))
        assertTrue(hasTranslatableText("hello 👍"))
        assertTrue(hasTranslatableText("Hola, ¿qué tal?"))
        assertTrue(hasTranslatableText("今天 meeting 见 😀"))
    }

    @Test
    fun hasTranslatableText_rejectsEmojiDigitsAndPunctuationOnly() {
        assertFalse(hasTranslatableText(""))
        assertFalse(hasTranslatableText("   "))
        assertFalse(hasTranslatableText("👍"))
        assertFalse(hasTranslatableText("😀😀 🎉"))
        assertFalse(hasTranslatableText("12345"))
        assertFalse(hasTranslatableText("...!?"))
        assertFalse(hasTranslatableText("2026-11-03 12:30"))
        // ℹ 既是 emoji 又是 Unicode 字母，单独出现不算可翻译文字。
        assertFalse(hasTranslatableText("ℹ️"))
    }

    @Test
    fun isOnlyProtectedSpans_detectsLinkMentionAndEmailOnlyMessages() {
        assertTrue(isOnlyProtectedSpans("https://example.com/a?b=1"))
        assertTrue(isOnlyProtectedSpans("@john.doe"))
        assertTrue(isOnlyProtectedSpans("@小王 https://example.com"))
        assertTrue(isOnlyProtectedSpans("a.b@example.com"))
        assertFalse(isOnlyProtectedSpans("请看 https://example.com"))
        assertFalse(isOnlyProtectedSpans("hello"))
        assertFalse(isOnlyProtectedSpans(""))
    }

    @Test
    fun urlMatchingStopsAtCjkSoFollowingTextStaysTranslatable() {
        // 链接后紧跟汉字：汉字不属于链接，整条仍有可翻译文字。
        assertFalse(isOnlyProtectedSpans("https://example.com/路径很长的说明"))
    }

    @Test
    fun guessTranslationLanguage_usesHanThenSpanishMarksThenEnglish() {
        assertEquals(TranslationLanguage.Zh, guessTranslationLanguage("你好 world"))
        assertEquals(TranslationLanguage.Zh, guessTranslationLanguage("𠀋 扩展区汉字"))
        assertEquals(TranslationLanguage.Es, guessTranslationLanguage("¿Cómo estás?"))
        assertEquals(TranslationLanguage.Es, guessTranslationLanguage("mañana"))
        assertEquals(TranslationLanguage.En, guessTranslationLanguage("See you tomorrow"))
        assertEquals(TranslationLanguage.Es, guessTranslationLanguage("Hola amigo, que tal estas hoy? Quiero probar la traduccion."))
        assertEquals(TranslationLanguage.Es, guessTranslationLanguage("hola amigo"))
        // 只命中一个西语词，或词与英语重合时仍按英语处理（界面里允许用户改原文语言）。
        assertEquals(TranslationLanguage.En, guessTranslationLanguage("hola"))
        assertEquals(TranslationLanguage.En, guessTranslationLanguage("No, me too. See you at the hotel"))
        assertEquals(TranslationLanguage.En, guessTranslationLanguage("I want to go for a walk with my friend"))
    }

    @Test
    fun defaultTranslationTarget_followsUiLanguageAndAvoidsSourceLanguage() {
        assertEquals(TranslationLanguage.En, defaultTranslationTarget("zh-CN", TranslationLanguage.Es))
        assertEquals(TranslationLanguage.Es, defaultTranslationTarget("en", TranslationLanguage.En))
        assertEquals(TranslationLanguage.Es, defaultTranslationTarget("es", TranslationLanguage.En))
        assertEquals(TranslationLanguage.En, defaultTranslationTarget("en", TranslationLanguage.Zh))
        // 其余界面语言没有对应译文，默认英文。
        assertEquals(TranslationLanguage.En, defaultTranslationTarget("ja", TranslationLanguage.Zh))
        assertEquals(TranslationLanguage.En, defaultTranslationTarget("hi", TranslationLanguage.Es))
        // 默认目标与原文语言相同时改选另一种，避免默认就是“不用翻译”。
        assertEquals(TranslationLanguage.En, defaultTranslationTarget("zh-CN", TranslationLanguage.Zh))
        assertEquals(TranslationLanguage.Es, defaultTranslationTarget("en", TranslationLanguage.En))
        assertEquals(TranslationLanguage.En, defaultTranslationTarget("es", TranslationLanguage.Es))
    }

    @Test
    fun defaultTranslationTarget_usesChineseTargetForEntitledChineseUi() {
        assertEquals(TranslationLanguage.Zh, defaultTranslationTarget("zh-CN", TranslationLanguage.Es, canTargetZh = true))
        assertEquals(TranslationLanguage.Zh, defaultTranslationTarget("zh-Hans", TranslationLanguage.En, canTargetZh = true))
        // 原文已是中文时不翻成中文（即使有权益），回落英文。
        assertEquals(TranslationLanguage.En, defaultTranslationTarget("zh-CN", TranslationLanguage.Zh, canTargetZh = true))
        // 界面西语时仍跟随西语，与中文权益无关。
        assertEquals(TranslationLanguage.Es, defaultTranslationTarget("es-MX", TranslationLanguage.En, canTargetZh = true))
        // 没有权益时中文界面维持英文默认（旧行为）。
        assertEquals(TranslationLanguage.En, defaultTranslationTarget("zh-CN", TranslationLanguage.Es, canTargetZh = false))
    }
}
