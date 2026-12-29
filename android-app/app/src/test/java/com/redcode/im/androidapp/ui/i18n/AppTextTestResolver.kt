package com.redcode.im.androidapp.ui.i18n

import java.io.File
import java.util.Locale
import javax.xml.parsers.DocumentBuilderFactory

/** 单元测试里 [AppText] 的解析器：按 R.string 字段名读取简体中文资源，保持既有中文断言有效。 */
object AppTextTestResolver {
    private val namesById: Map<Int, String> by lazy {
        Class.forName("com.redcode.im.androidapp.R\$string").fields
            .filter { it.type == Int::class.javaPrimitiveType }
            .associate { it.getInt(null) to it.name }
    }

    private val zh: Map<String, String> by lazy {
        val root = listOf(File("src/main/res"), File("app/src/main/res")).first { it.isDirectory }
        // strings.xml 与按模块拆分的 strings_*.xml（如 v4 账号 / 系统页文案）都读。
        val files = File(root, "values-zh-rCN").listFiles { file -> file.name.startsWith("strings") && file.name.endsWith(".xml") }.orEmpty().sortedBy { it.name }
        files.flatMap { file ->
            val nodes = DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(file).getElementsByTagName("string")
            (0 until nodes.length).map {
                val node = nodes.item(it)
                node.attributes.getNamedItem("name").nodeValue to unescape(node.textContent)
            }
        }.toMap()
    }

    private val pluralNamesById: Map<Int, String> by lazy {
        runCatching {
            Class.forName("com.redcode.im.androidapp.R\$plurals").fields
                .filter { it.type == Int::class.javaPrimitiveType }
                .associate { it.getInt(null) to it.name }
        }.getOrDefault(emptyMap())
    }

    /** 简体中文复数只有 other：取 `<plurals>` 的 other 项。 */
    private val zhPlurals: Map<String, String> by lazy {
        val root = listOf(File("src/main/res"), File("app/src/main/res")).first { it.isDirectory }
        val files = File(root, "values-zh-rCN").listFiles { file -> file.name.startsWith("strings") && file.name.endsWith(".xml") }.orEmpty().sortedBy { it.name }
        files.flatMap { file ->
            val nodes = DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(file).getElementsByTagName("plurals")
            (0 until nodes.length).mapNotNull {
                val node = nodes.item(it) as org.w3c.dom.Element
                val items = node.getElementsByTagName("item")
                val other = (0 until items.length).map { i -> items.item(i) as org.w3c.dom.Element }.firstOrNull { item -> item.getAttribute("quantity") == "other" }
                other?.let { o -> node.getAttribute("name") to unescape(o.textContent) }
            }
        }.toMap()
    }

    @JvmStatic
    fun resolvePlural(id: Int, count: Int, args: Array<Any>): String {
        val name = pluralNamesById[id] ?: return "plurals#$id"
        val text = zhPlurals[name] ?: return name
        return String.format(Locale.ROOT, text, *args)
    }

    @JvmStatic
    fun resolve(id: Int, args: Array<Any>): String {
        val name = namesById[id] ?: return "string#$id"
        val text = zh[name] ?: return name
        return if (args.isEmpty()) text.replace("%%", "%") else String.format(Locale.ROOT, text, *args)
    }

    private fun unescape(value: String): String =
        value.replace("\\'", "'").replace("\\\"", "\"").replace("\\n", "\n").replace("\\@", "@")
}
