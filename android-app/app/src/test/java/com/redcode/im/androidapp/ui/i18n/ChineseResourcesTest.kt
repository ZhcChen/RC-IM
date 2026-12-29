package com.redcode.im.androidapp.ui.i18n

import java.io.File
import javax.xml.parsers.DocumentBuilderFactory
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class ChineseResourcesTest {
    private val resourceRoot = listOf(File("src/main/res"), File("app/src/main/res"))
        .first { it.isDirectory }

    @Test
    fun simplifiedChineseResources_haveNoKeysOrUntranslatedCopy() {
        val values = readStrings("values-zh-rCN")
        assertEquals("Chinese consent uses no suffix", "", values.getValue("auth_consent_suffix"))
        val untranslated = values.filter { (name, value) ->
            name !in languageIndependentKeys && name != "auth_consent_suffix" &&
                (value == name || !chinese.containsMatchIn(value) ||
                    englishWord.findAll(withoutFormats(value)).any { it.value !in permittedTerms })
        }
        assertTrue("Untranslated Simplified Chinese resources: $untranslated", untranslated.isEmpty())
        assertEquals("Chatly", values.getValue("app_name"))
        assertEquals("%1\$d/%2\$d", values.getValue("friend_request_message_count"))
    }

    @Test
    fun simplifiedChineseResources_preserveAllKeysAndFormatArguments() {
        val defaults = readStrings("values")
        val translated = readStrings("values-zh-rCN")
        assertEquals("Simplified Chinese resource keys differ", defaults.keys, translated.keys)
        defaults.forEach { (key, value) ->
            assertEquals("Format arguments differ for $key", signature(value), signature(translated.getValue(key)))
        }
    }

    @Test
    fun deliveryPages_haveReadableChineseLabelsAndFormattedCounts() {
        val values = readStrings("values-zh-rCN")
        val expectedLabels = mapOf(
            "group_settings" to "群设置",
            "invite_members" to "邀请成员",
            "chat_information" to "聊天信息",
            "chat_forward_title" to "转发消息",
            "chat_search_title" to "搜索消息",
            "account_info" to "账号信息",
            "feedback_category" to "反馈分类",
            "version_update" to "版本更新",
            "chat_display_media" to "显示与媒体",
        )
        expectedLabels.forEach { (key, value) -> assertEquals(key, value, values.getValue(key)) }
        assertEquals("3 位成员", String.format(values.getValue("group_member_count"), 3))
        assertEquals("创建 2 个邀请", String.format(values.getValue("create_invitations"), 2))
        assertEquals("首次使用需下载约 48 MB… 25%", String.format(values.getValue("first_voice_download"), 25))
    }

    @Test
    fun traditionalChineseResources_matchSimplifiedKeysAndFormatArgumentsInEveryFile() {
        val simplifiedFiles = stringFiles("values-zh-rCN")
        assertEquals(simplifiedFiles, stringFiles("values-zh-rTW"))
        assertTrue(simplifiedFiles.isNotEmpty())
        simplifiedFiles.forEach { file ->
            val simplified = readStrings("values-zh-rCN", file)
            val traditional = readStrings("values-zh-rTW", file)
            assertEquals("Traditional Chinese keys differ in $file", simplified.keys, traditional.keys)
            simplified.forEach { (key, value) ->
                val converted = traditional.getValue(key)
                assertEquals("Format arguments differ for $file/$key", signature(value), signature(converted))
                assertEquals("Apostrophes differ for $file/$key", value.count { it == '\'' }, converted.count { it == '\'' })
                if (chinese.containsMatchIn(value)) {
                    assertTrue("Traditional $file/$key lost Chinese text: $converted", chinese.containsMatchIn(converted))
                }
                val leaked = simplifiedOnly.findAll(converted).map { it.value }.toSet()
                assertTrue("Traditional $file/$key keeps simplified characters $leaked: $converted", leaked.isEmpty())
            }
        }
    }

    @Test
    fun traditionalChineseResources_useTaiwanImTerms() {
        val values = stringFiles("values-zh-rTW").fold(emptyMap<String, String>()) { acc, file -> acc + readStrings("values-zh-rTW", file) }
        val expected = mapOf(
            "settings" to "設定",
            "language" to "語言",
            "log_out" to "登出",
            "login" to "登入",
            "password" to "密碼",
            "account" to "帳號",
            "my_stickers" to "我的貼圖",
            "nav_contacts" to "聯絡人",
            "search_messages" to "搜尋訊息",
            "create_group" to "建立群組",
            "chat_forward_title" to "轉寄訊息",
            "chat_information" to "聊天資訊",
            "undo" to "復原",
            "my_qr_code" to "我的 QR 碼",
            "request_status_accepted" to "已通過",
        )
        expected.forEach { (key, value) -> assertEquals(key, value, values.getValue(key)) }
        val all = values.values.joinToString("\n")
        // OpenCC s2twp 之外的人工修正不得回退。
        listOf("許可權", "稽核", "郵箱", "審核透過", "退出群組", "退出登入", "二維碼", "隻影響", "多隻能").forEach { term ->
            assertTrue("Traditional resources still contain $term", term !in all)
        }
        assertEquals("3 位成員", String.format(values.getValue("group_member_count"), 3))
    }

    private fun stringFiles(directory: String): List<String> =
        File(resourceRoot, directory).listFiles { file -> file.name.startsWith("strings") && file.name.endsWith(".xml") }
            .orEmpty().map { it.name }.sorted()

    private fun readStrings(directory: String, file: String = "strings.xml"): Map<String, String> {
        val factory = DocumentBuilderFactory.newInstance().apply {
            setFeature("http://apache.org/xml/features/disallow-doctype-decl", true)
        }
        val nodes = factory.newDocumentBuilder().parse(File(resourceRoot, "$directory/$file"))
            .getElementsByTagName("string")
        val values = linkedMapOf<String, String>()
        for (index in 0 until nodes.length) {
            val node = nodes.item(index)
            val key = node.attributes.getNamedItem("name").nodeValue
            assertTrue("Duplicate resource: $key", key !in values)
            values[key] = node.textContent
        }
        fun resolve(key: String, visited: Set<String> = emptySet()): String {
            check(key !in visited) { "Cyclic string resource: $key" }
            val value = values.getValue(key)
            return if (value.startsWith("@string/")) {
                resolve(value.removePrefix("@string/"), visited + key)
            } else value
        }
        return values.mapValues { (key, _) -> resolve(key) }
    }

    // 对比参数编号、类型及字面百分号，允许翻译调整语序。
    private fun signature(value: String): List<String> = formats.findAll(value).map { it.value }.sorted().toList()

    private fun withoutFormats(value: String): String = formats.replace(value, "")

    private val formats = Regex("%(?:[1-9][0-9]*\\\$)?[sd]|%%")
    private val chinese = Regex("[\\u3400-\\u9fff]")
    // 常见的简体专用字（繁体资源里不应出现）。
    private val simplifiedOnly = Regex("[们这个发说对时会来为后么开关览认让录码务讯账户删编辑设网络图标读语质级择许页试]")
    private val englishWord = Regex("[A-Za-z]+")
    // 语言本名（简体中文/English/Español）在所有界面语言里都按本名显示，不翻译。
    private val languageIndependentKeys =
        setOf("app_name", "friend_request_message_count", "translation_language_zh", "translation_language_en", "translation_language_es", "g1_notification_sender_text")
    private val permittedTerms = setOf(
        "RedCode", "Chatly", "IM", "MB", "OPPO", "Sans", "AI", "HTTP", "Word", "PPT", "Excel", "Android", "iOS", "ID",
        "E2EE", "E", "EE", "Ready", "ready", "UTC", "key", "zh", "en", "es", "auto", "Keystore", "IP", "KeyPackage", "Welcome", "Commit", "epoch", "MLS", "URL", "Base64",
        "UUID", "DNS", "TLS", "SSL", "WebSocket", "APK", "PDF", "JSON", "API", "FCM", "Token", "QR", "VPN", "TCP",
    )
}
