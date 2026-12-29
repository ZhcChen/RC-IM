package com.redcode.im.androidapp.crash

import java.net.URI

/** 聊天实时渲染与附件缓存的脱敏诊断入口。 */
object RedCodeChatTrace {
    fun append(message: String) {
        CrashLog.instance.append("RedCodeChatTrace", message)
    }

    fun endpoint(url: String): String =
        runCatching {
            URI(url).let { uri ->
                buildString {
                    append(uri.scheme ?: "https")
                    append("://")
                    append(uri.host ?: "?")
                    append(uri.path ?: "")
                }
            }
        }.getOrDefault("<invalid-url>")
}
