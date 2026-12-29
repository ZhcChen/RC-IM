package com.redcode.im.androidapp.ui.i18n

import java.io.File
import javax.xml.parsers.DocumentBuilderFactory
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Test

/**
 * 「账号与安全 → 删除账号」入口是永久删除（应用商店审核按“删除账号”核对），
 * 各语言入口名兼作需要逐字输入的确认短语，不能再出现“停用/Deactivate/Desactivar”语义
 * （对齐 v3 2.5.2 `d9eccf3b2`；v4 新增的繁體中文不能用“登出”——那是退出登录）。
 */
class DeleteAccountCopyTest {
    private val root = listOf(File("src/main/res"), File("app/src/main/res")).first { it.isDirectory }

    private val languages = listOf("values", "values-es", "values-zh-rCN", "values-zh-rTW", "values-de", "values-fr", "values-hi", "values-ja", "values-ru")

    private fun strings(dir: String): Map<String, String> {
        val nodes =
            DocumentBuilderFactory.newInstance().newDocumentBuilder()
                .parse(File(root, "$dir/strings.xml")).getElementsByTagName("string")
        return (0 until nodes.length).map { nodes.item(it) }
            .associate { it.attributes.getNamedItem("name").nodeValue to it.textContent }
    }

    private fun flowCopy(dir: String): Map<String, String> =
        strings(dir).filterKeys {
            it.startsWith("deactivate_account") || it.startsWith("g2_deactivat") || it == "g2_confirm_deactivate" || it.startsWith("g3_deactivate")
        }

    @Test
    fun entryAndConfirmationPhrase_useDeleteWording() {
        val expected =
            mapOf(
                "values" to "Delete account",
                "values-es" to "Eliminar cuenta",
                "values-zh-rCN" to "注销账号",
                "values-zh-rTW" to "註銷帳號",
                "values-de" to "Konto löschen",
                "values-fr" to "Supprimer le compte",
                "values-hi" to "खाता हटाएँ",
                "values-ja" to "アカウントを削除",
                "values-ru" to "Удалить аккаунт",
            )
        assertEquals(languages.toSet(), expected.keys)
        expected.forEach { (dir, phrase) ->
            assertEquals("$dir 入口/确认短语", phrase, strings(dir)["deactivate_account"])
        }
    }

    @Test
    fun deletionFlowCopy_hasNoDeactivateWording() {
        val banned = Regex("(?i)deactivat|desactiv|cancelaci|cancelar|cancelando|deaktiv|désactiv|kündigung|निष्क्रिय|退会|деактив|登出")
        languages.forEach { dir ->
            val copy = flowCopy(dir)
            assertEquals("$dir 删除流程 key 数量", 16, copy.size)
            copy.forEach { (key, text) -> assertFalse("$dir/$key 仍含停用语义：$text", banned.containsMatchIn(text)) }
        }
    }

    @Test
    fun spanishDeletionFlow_usesTu() {
        val usted = Regex("(?i)\\b(su|sus|usted|escriba|ingrese)\\b")
        flowCopy("values-es").forEach { (key, text) -> assertFalse("values-es/$key 应使用 tú：$text", usted.containsMatchIn(text)) }
    }
}
