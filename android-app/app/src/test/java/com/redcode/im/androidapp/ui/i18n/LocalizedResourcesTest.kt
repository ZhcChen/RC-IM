package com.redcode.im.androidapp.ui.i18n

import java.io.File
import javax.xml.parsers.DocumentBuilderFactory
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class LocalizedResourcesTest {
    private val resourceRoot = listOf(File("src/main/res"), File("app/src/main/res"))
        .first { it.isDirectory }

    @Test
    fun everyLocale_hasNoResourceKeyShownAsCopy() {
        val defaults = readStrings("values")
        val broken = localeDirectories().associateWith { directory ->
            readStrings(directory).filter { (key, value) ->
                value.trim() == key && defaults[key]?.trim() != key
            }.keys
        }.filterValues { it.isNotEmpty() }
        assertTrue("Locales showing resource keys as copy: $broken", broken.isEmpty())
    }

    @Test
    fun everyLocale_preservesKeysAndFormatArguments() {
        val defaults = readStrings("values")
        localeDirectories().forEach { directory ->
            val localized = readStrings(directory)
            assertEquals("$directory resource keys differ", defaults.keys, localized.keys)
            defaults.forEach { (key, value) ->
                assertEquals("$directory format arguments differ for $key", signature(value), signature(localized.getValue(key)))
            }
        }
    }

    @Test
    fun resourceFiles_haveNoStrayTextBetweenEntries() {
        val directories = listOf("values") + localeDirectories()
        val stray = directories.filter { directory ->
            File(resourceRoot, "$directory/strings.xml").readLines().any { it.startsWith("+") }
        }
        assertTrue("Stray leading '+' in: $stray", stray.isEmpty())
    }

    @Test
    fun groupInvitationNotificationStrings_existInAllLocales() {
        val keys = listOf("group_invitation_notify_title", "group_invitation_notify_body", "group_invitation_notify_body_no_inviter")
        (listOf("values") + localeDirectories()).forEach { directory ->
            val strings = readStrings(directory)
            keys.forEach { key -> assertTrue("$directory missing $key", !strings[key].isNullOrBlank()) }
            assertTrue("$directory body needs two placeholders", strings.getValue("group_invitation_notify_body").let { "%1\$s" in it && "%2\$s" in it })
        }
        // 默认 values + 8 个语言目录（es/de/fr/ja/ru/hi/zh-rCN/zh-rTW）。
        assertEquals(9, (listOf("values") + localeDirectories()).size)
    }

    private fun localeDirectories(): List<String> =
        resourceRoot.listFiles { file -> file.isDirectory && file.name.startsWith("values-") }
            .orEmpty()
            .filter { File(it, "strings.xml").isFile }
            .map { it.name }
            .sorted()
            .also { assertTrue("No localized string resources found", it.isNotEmpty()) }

    private fun readStrings(directory: String): Map<String, String> {
        val factory = DocumentBuilderFactory.newInstance().apply {
            setFeature("http://apache.org/xml/features/disallow-doctype-decl", true)
        }
        val nodes = factory.newDocumentBuilder().parse(File(resourceRoot, "$directory/strings.xml"))
            .getElementsByTagName("string")
        val values = linkedMapOf<String, String>()
        for (index in 0 until nodes.length) {
            val node = nodes.item(index)
            val key = node.attributes.getNamedItem("name").nodeValue
            assertTrue("Duplicate resource in $directory: $key", key !in values)
            values[key] = node.textContent
        }
        return values
    }

    private fun signature(value: String): List<String> = formats.findAll(value).map { it.value }.sorted().toList()

    private val formats = Regex("%(?:[1-9][0-9]*\\\$)?[sd]|%%")
}
