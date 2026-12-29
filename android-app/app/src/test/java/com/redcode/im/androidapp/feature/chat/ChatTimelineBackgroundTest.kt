package com.redcode.im.androidapp.feature.chat

import androidx.compose.ui.graphics.Color
import com.redcode.im.androidapp.core.model.chatBackgroundOptions
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class ChatTimelineBackgroundTest {
    @Test
    fun defaultAndUnknownUseV4Wallpaper() {
        // 没有纯色时返回 null，聊天页画 v4 壁纸（不再回落到 v3 纯色画布）。
        assertNull(chatTimelineBackgroundColor(chatBackgroundOptions.first { it.key == "default" }))
        assertNull(chatTimelineBackgroundColor(null))
    }

    @Test
    fun customBackgroundsKeepTheirConfiguredColors() {
        val expected = mapOf(
            "warm" to Color(0xFFFFF3E0),
            "blue" to Color(0xFFE3F2FD),
            "mint" to Color(0xFFE0F2F1),
        )
        expected.forEach { (key, color) ->
            assertEquals(color, chatTimelineBackgroundColor(chatBackgroundOptions.first { it.key == key }))
        }
    }
}
