package com.redcode.im.androidapp.ui.v4

import com.redcode.im.androidapp.ui.theme.V4Tokens
import java.io.File
import javax.xml.parsers.DocumentBuilderFactory
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 主色名称本地化：9 种语言都有；只有 zh（简/繁）资源出现中文，且简体与令牌里的中文名一致。 */
class V4LocalizationTest {
    private val resourceRoot = listOf(File("src/main/res"), File("app/src/main/res")).first { it.isDirectory }
    private val locales = listOf("values", "values-es", "values-fr", "values-de", "values-ja", "values-ru", "values-hi", "values-zh-rCN", "values-zh-rTW")
    private val han = Regex("[\\u4E00-\\u9FFF]")
    private val accentKeys = V4Tokens.Accents.map { "v4_accent_${it.id}" }

    /** 聊天模块（011 T027）：会话列表、新建聊天、聊天页。 */
    private val chatKeys = listOf(
        "v4_chat_edit", "v4_chat_done", "v4_chat_selected_count",
        "v4_chat_folder_all", "v4_chat_folder_unread", "v4_chat_folder_private", "v4_chat_folder_group",
        "v4_chat_folder_empty_title", "v4_chat_folder_empty_text", "v4_chat_empty_title", "v4_chat_empty_text", "v4_chat_start_chat",
        "v4_chat_load_failed", "v4_chat_archived", "v4_chat_archived_tip", "v4_chat_archive_empty_title", "v4_chat_archive_empty_text",
        "v4_chat_back_to_chats", "v4_chat_pin", "v4_chat_unpin", "v4_chat_mute", "v4_chat_unmute", "v4_chat_mark_read", "v4_chat_mark_unread",
        "v4_chat_read_all", "v4_chat_archive", "v4_chat_unarchive", "v4_chat_delete", "v4_chat_delete_leave", "v4_chat_leave",
        "v4_chat_delete_title", "v4_chat_delete_text", "v4_chat_delete_leave_title", "v4_chat_delete_leave_text",
        "v4_chat_delete_many_title", "v4_chat_delete_many_text", "v4_chat_delete_failed",
        "v4_chat_toast_pinned", "v4_chat_toast_unpinned", "v4_chat_toast_muted", "v4_chat_toast_unmuted", "v4_chat_toast_marked_read",
        "v4_chat_toast_marked_unread", "v4_chat_toast_all_read", "v4_chat_toast_archived", "v4_chat_toast_unarchived", "v4_chat_toast_deleted",
        "v4_chat_server_unsupported", "v4_chat_row_sent", "v4_chat_row_mention", "v4_chat_next_unread_mention",
        "v4_new_chat_search_hint", "v4_new_chat_empty_title", "v4_new_chat_empty_text", "v4_new_chat_no_match_title", "v4_new_chat_no_match_text",
        "v4_chat_members", "v4_chat_unread_separator", "v4_chat_forwarded_from", "v4_chat_composer_hint", "v4_chat_open_info",
        "v4_chat_empty_title", "v4_chat_empty_text",
    )
    private val v4Keys = accentKeys + listOf(
        "v4_font_small", "v4_font_standard", "v4_font_large", "v4_font_extra_large",
        "v4_theme_light", "v4_theme_dark", "v4_theme_system",
        "v4_action_back", "v4_action_retry", "v4_action_cancel", "v4_action_clear", "v4_loading", "v4_search_hint",
        // 导航外壳与外观页（011 T026）
        "v4_nav_new_chat", "v4_nav_new_group", "v4_nav_new",
        "v4_appearance", "v4_appearance_theme", "v4_appearance_accent", "v4_appearance_font", "v4_appearance_font_sample",
    ) + chatKeys

    @Test
    fun chatStrings_keepFormatArgumentsInEveryLocale() {
        val base = read("values")
        val placeholder = Regex("%\\d\\$[sd]")
        locales.forEach { dir ->
            val values = read(dir)
            chatKeys.forEach { key ->
                assertEquals("$dir/$key placeholders", placeholder.findAll(base.getValue(key)).map { it.value }.sorted().toList(), placeholder.findAll(values.getValue(key)).map { it.value }.sorted().toList())
            }
        }
    }

    private fun read(dir: String): Map<String, String> {
        val nodes = DocumentBuilderFactory.newInstance().newDocumentBuilder()
            .parse(File(resourceRoot, "$dir/strings.xml")).getElementsByTagName("string")
        return (0 until nodes.length).associate {
            val n = nodes.item(it)
            n.attributes.getNamedItem("name").nodeValue to n.textContent
        }
    }

    @Test
    fun everyLocale_hasAllV4Strings() {
        locales.forEach { dir ->
            val values = read(dir)
            v4Keys.forEach { key -> assertFalse("$dir missing $key", values[key].isNullOrBlank()) }
        }
    }

    @Test
    fun accentNames_chineseOnlyInZhAndMatchTokens() {
        val zh = read("values-zh-rCN")
        V4Tokens.Accents.forEach { assertEquals(it.name, zh.getValue("v4_accent_${it.id}")) }
        val zhHant = read("values-zh-rTW")
        assertTrue(accentKeys.all { han.containsMatchIn(zhHant.getValue(it)) })
        assertEquals("values-zh-rTW accent names must be distinct", 9, accentKeys.map { zhHant.getValue(it) }.toSet().size)
        locales.filter { it != "values-zh-rCN" && it != "values-zh-rTW" }.forEach { dir ->
            val values = read(dir)
            v4Keys.filter { dir != "values-ja" || it in accentKeys }.forEach { key ->
                assertFalse("$dir/$key contains Chinese: ${values[key]}", han.containsMatchIn(values.getValue(key)))
            }
            assertEquals("$dir accent names must be distinct", 9, accentKeys.map { values.getValue(it) }.toSet().size)
        }
        assertTrue(accentKeys.all { han.containsMatchIn(zh.getValue(it)) })
    }
}
