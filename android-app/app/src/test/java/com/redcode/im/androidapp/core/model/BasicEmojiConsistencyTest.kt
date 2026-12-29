package com.redcode.im.androidapp.core.model

import java.io.File
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Test

/** 基础表情与三端统一清单 `config/client/basic-emoji.json` 完全一致（含顺序）。 */
class BasicEmojiConsistencyTest {
    @Test
    fun builtInEmoji_matchesSharedList() {
        var dir: File? = File(System.getProperty("user.dir")).absoluteFile
        var file: File? = null
        while (dir != null) {
            val candidate = File(dir, "config/client/basic-emoji.json")
            if (candidate.isFile) {
                file = candidate
                break
            }
            dir = dir.parentFile
        }
        val shared =
            Json.parseToJsonElement(requireNotNull(file) { "未找到 config/client/basic-emoji.json" }.readText())
                .jsonObject.getValue("emoji").jsonArray.map { it.jsonPrimitive.content }
        assertEquals(shared, redCodeBuiltInEmoji)
        assertEquals(redCodeBuiltInEmoji.size, redCodeBuiltInEmoji.toSet().size)
    }
}
