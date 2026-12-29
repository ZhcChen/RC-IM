package com.redcode.im.androidapp.ui.i18n

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.feature.chat.attachmentCacheStatusLabelRes
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.network.toDisplayError
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.After
import org.junit.Before
import org.junit.Test

/** 单元测试里 AppText 按简体中文资源解析，所以用「与资源解析结果比较」而非字面量来断言。 */
class ChineseLeakGuardTest {
    @Before
    fun nonCjkUi() {
        AppText.cjkUiOverride = false
    }

    @After
    fun reset() {
        AppText.cjkUiOverride = null
    }

    @Test
    fun cjkUiLanguage_keepsLocalizedChineseMessages() {
        AppText.cjkUiOverride = true
        assertEquals("附件上传期间 runtime 已变化", localizeServerMessage("附件上传期间 runtime 已变化"))
    }

    private val generic get() = AppText.string(R.string.error_unexpected_generic)

    @Test
    fun localize_mappedChinese_usesResource() {
        assertEquals(AppText.string(R.string.cache_error_size_mismatch), localizeServerMessage("缓存文件大小不匹配"))
        assertEquals(AppText.string(R.string.cache_error_write_failed), localizeServerMessage("写入缓存文件失败"))
        assertEquals(AppText.string(R.string.server_msg_room_not_found), localizeServerMessage("房间不存在"))
    }

    @Test
    fun localize_unmappedChinese_fallsBackToGeneric() {
        assertEquals(generic, localizeServerMessage("附件上传期间 runtime 已变化"))
        assertEquals(generic, localizeServerMessage("上传签名响应缺少 key"))
        assertEquals(generic, localizeServerMessage("E2EE 发送失败：xxx"))
    }

    @Test
    fun localize_nonCjkAndNull_keepBehavior() {
        assertEquals("Something happened", localizeServerMessage("Something happened"))
        assertEquals("", localizeServerMessage(""))
        assertNull(localizeServerMessage(null))
    }

    @Test
    fun containsCjk_detectsChineseAndFullwidth() {
        assertTrue(containsCjk("失败"))
        assertTrue(containsCjk("abc，def"))
        assertTrue(containsCjk("エラー"))
        assertFalse(containsCjk("plain ascii 123"))
        assertFalse(containsCjk("Error de red: ñ é"))
        assertFalse(containsCjk(null))
    }

    @Test
    fun displayError_chineseBusinessMessage_degradesToCategory() {
        // T051：服务端错误（带状态码）按界面语言判定；英文界面下未映射的中文原文不外露，只显示分类提示。
        AppText.languageOverride = com.redcode.im.androidapp.core.model.AppLanguage.English
        try {
            val invalid = AppText.string(R.string.server_error_invalid_request)
            val unmapped = NetworkFailure(400, "内部自定义中文异常").toDisplayError("fallback")
            assertEquals(invalid, unmapped.localizedMessage())
            val mapped = NetworkFailure(409, "房间不存在").toDisplayError("fallback")
            assertEquals(AppText.string(R.string.server_msg_room_not_found), mapped.localizedMessage())
            // T051 审查 F1：英文界面收到英文原文 -> 同语言直出；西语原文 -> 分类提示 + 原文（去掉提示末尾句号）。
            val english = NetworkFailure(400, "Bad request").toDisplayError("fallback")
            assertEquals("Bad request", english.localizedMessage())
            val spanish = NetworkFailure(400, "Ya son amigos").toDisplayError("fallback")
            assertEquals(
                AppText.string(R.string.server_error_with_detail, ServerErrorText.trimTerminalPunctuation(invalid), "Ya son amigos"),
                spanish.localizedMessage(),
            )
            // 非服务端错误（无状态码）仍按旧规则：未映射中文降级为通用文案。
            val local = IllegalStateException("内部自定义中文异常").toDisplayError("fallback")
            assertEquals(generic, local.localizedMessage())
        } finally {
            AppText.languageOverride = null
        }
    }

    @Test
    fun cacheStatusSentinel_mapsToResources() {
        assertEquals(R.string.caching, attachmentCacheStatusLabelRes("缓存中"))
        assertEquals(R.string.cache_failed, attachmentCacheStatusLabelRes("缓存失败"))
        assertNull(attachmentCacheStatusLabelRes("已缓存"))
        assertNull(attachmentCacheStatusLabelRes("/data/cache/a.jpg"))
        assertNull(attachmentCacheStatusLabelRes(null))
    }

    @Test
    fun chatPreview_placeholdersMapToResources() {
        assertEquals(AppText.string(R.string.g3_preview_image), localizeChatPreview("[图片]"))
        assertEquals(AppText.string(R.string.g3_preview_video), localizeChatPreview("[视频]"))
        assertEquals(AppText.string(R.string.g3_preview_audio), localizeChatPreview("[语音]"))
        assertEquals(AppText.string(R.string.g3_preview_file), localizeChatPreview("[文件]"))
        assertEquals(AppText.string(R.string.g3_preview_message), localizeChatPreview("[消息]"))
        assertEquals(AppText.string(R.string.g4_e2ee_encrypted_message_preview), localizeChatPreview("[加密消息]"))
        assertEquals("hola", localizeChatPreview("hola"))
        // 图文混合消息摘要：占位夹在文字里也要替换
        assertEquals(
            "mira esto " + AppText.string(R.string.g3_preview_image),
            localizeChatPreview("mira esto [图片]"),
        )
        assertEquals(
            AppText.string(R.string.g3_preview_video) + " y " + AppText.string(R.string.g3_preview_file),
            localizeChatPreview("[视频] y [文件]"),
        )
        assertEquals("[VIP] precio", localizeChatPreview("[VIP] precio"))
        assertNull(localizeChatPreview(null))
        assertNotEquals("[图片]", "[Imagen]")
    }
}
