package com.redcode.im.androidapp.core.logging

import java.net.URI

/**
 * 日志脱敏：任何写进本地日志的自由文本都先经过这里（规则与桌面端 `log_redactor.dart` 相同）。
 *
 * 记录点本身只写 ID 与状态（不传正文、token、密码），这一层是兜底：异常信息、
 * 服务端错误文案、第三方库的报错里可能夹带 URL 签名、token、手机号或邮箱。
 *
 * - URL 去掉 query 与 fragment（签名下载地址的签名都在 query 里），路径里的 ID 段模板化；
 * - JWT、`Bearer xxx`、`token=`/`password=`/`code=` 一类键值对的值替换为 `<redacted>`；
 * - 邮箱替换为 `<email>`，手机号（中国大陆 11 位、`+` 开头的国际号码、拉美 10 位、带空格 / 横线分组）替换为 `<phone>`；
 * - 个人二维码链接 `redcode-im://u/{token}` 的令牌替换为 `<redacted>`；
 * - 单条消息超过 [MAX_MESSAGE_LENGTH] 截断。
 */
object LogRedactor {
    const val MAX_MESSAGE_LENGTH = 4000

    private val url = Regex("""\b(?:https?|wss?|file)://[^\s"'<>]+""", RegexOption.IGNORE_CASE)

    private val jwt = Regex("""\beyJ[A-Za-z0-9_-]{5,}\.[A-Za-z0-9_-]{5,}\.[A-Za-z0-9_-]+""")

    private val bearer = Regex("""\b(Bearer|Basic)\s+[A-Za-z0-9._~+/=-]+""", RegexOption.IGNORE_CASE)

    /**
     * `key=value`、`key: value`、`"key":"value"`；键名不区分大小写。
     * 019 T045：带前缀的令牌 / 密钥键（`qr_token`、`fcm_token`、`pushToken`、`deviceToken`、`client_secret`、`api_key`…）
     * 同样替换；`code` 不加前缀匹配，避免误伤 `status_code`、`error_code` 等排查字段。
     */
    private val secretPair =
        Regex(
            """((?<![A-Za-z0-9_])"?(?:[A-Za-z0-9_-]{0,40}?(?:token|password|passwd|secret|api_?key|private_?key|session_?key|ticket)|pwd|authorization|cookie|set-cookie|signature|sign|q-signature|captcha|verification_?code|verify_?code|sms_?code|otp|code)"?\s*[:=]\s*)("[^"]*"|'[^']*'|[^\s,&;}\]]+)""",
            RegexOption.IGNORE_CASE,
        )

    /** 019 FR-023：个人二维码链接 `redcode-im://u/{token}`（及旧版 `redcode-im://user/{id}`）：令牌整段替换。 */
    private val appLink = Regex("""\bredcode-im://(u|user)/[^\s"'<>]+""", RegexOption.IGNORE_CASE)

    private val email = Regex("""[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)*\.[A-Za-z]{2,}""")

    /** 中国大陆手机号（可带 +86 / 86 前缀）与 `+` 开头的 E.164 号码；不按任意长数字匹配，避免误伤耗时、字节数、构建号。 */
    private val phone = Regex("""(?<![\w.\-])(?:(?:\+?86[\s-]?)?1[3-9]\d{9}|\+\d{8,15})(?![\w.\-])""")

    /**
     * 019 T045：带空格 / 横线分组的号码：`+52 55 1234 5678`、`+86 138-0013-8000`、`138 0013 8000`、`55-1234-5678`、
     * `555 123 4567`。`+` 开头时总位数 8～15 才替换（见 [redact]）。
     */
    private val groupedPhone =
        Regex(
            """(?<![\w.\-+])(?:\+\d{1,3}(?:[\s-]\d{1,4}){2,5}|1[3-9]\d[\s-]\d{4}[\s-]\d{4}|[2-9]\d[\s-]\d{4}[\s-]\d{4}|[2-9]\d{2}[\s-]\d{3}[\s-]\d{4})(?![\w.\-])""",
        )

    /**
     * 019 T045：拉美 10 位本地号码（墨西哥、哥伦比亚、阿根廷等，首位 2～9）。紧跟 `=` / `:` 的数值字段（字节数、耗时）
     * 不按号码处理；手机号类键名的值在 [redactForUpload] 里整段替换。
     */
    private val latamPhone = Regex("""(?<![\w.\-+=:])[2-9]\d{9}(?![\w.\-])""")

    private val uuid = Regex("""^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$""")
    private val digits = Regex("""^\d+$""")
    private val longToken = Regex("""^[A-Za-z0-9_\-]{20,}$""")
    private val queryOrFragment = Regex("[?#]")

    fun redact(input: String): String {
        if (input.isEmpty()) return input
        var text = input
        text = url.replace(text) { urlForLog(it.value) }
        text = appLink.replace(text) { "redcode-im://${it.groupValues[1]}/<redacted>" }
        text = jwt.replace(text, "<jwt>")
        text = bearer.replace(text) { "${it.groupValues[1]} <redacted>" }
        text = secretPair.replace(text) { "${it.groupValues[1]}<redacted>" }
        text = email.replace(text, "<email>")
        text = phone.replace(text, "<phone>")
        text =
            groupedPhone.replace(text) { match ->
                if (!match.value.startsWith("+") || match.value.count(Char::isDigit) in 8..15) "<phone>" else match.value
            }
        text = latamPhone.replace(text, "<phone>")
        if (text.length > MAX_MESSAGE_LENGTH) text = text.substring(0, MAX_MESSAGE_LENGTH) + "…(truncated)"
        return text
    }

    /**
     * 消息正文类键值（`content=`、`"text":"…"`、`body: …`）：上传反馈日志前整段替换。
     * 019 T045：不带引号的值（`content=hola mundo room=1`）一直替换到下一个 `键=` / `键:` 或行尾，不只到第一个空格。
     */
    private val contentPair =
        Regex(
            """((?<![A-Za-z0-9_])"?(?:content|text|body|plaintext|plain_text|caption|message_text|msg_text|preview|draft|transcript)"?\s*[:=]\s*)("(?:[^"\\]|\\.)*"|'[^']*'|[^\r\n]+?(?=[,;&]?\s+"?[A-Za-z_][A-Za-z0-9_.\-]*"?\s*[:=]|[,;&}\]]*\s*$))""",
            RegexOption.IGNORE_CASE,
        )

    /** 手机号类键值：值整段替换（不论格式）。 */
    private val phonePair =
        Regex(
            """((?<![A-Za-z0-9_])"?(?:phone|phone_?number|mobile|tel|telephone)"?\s*[:=]\s*)("[^"]*"|'[^']*'|[^\s,&;}\]]+)""",
            RegexOption.IGNORE_CASE,
        )

    /** 账号 / 用户名类键值：本项目账号常是手机号，纯数字（可带 +）6～15 位时替换。 */
    private val accountPair =
        Regex(
            """((?<![A-Za-z0-9_])"?(?:account|account_?name|username|user_?name|login)"?\s*[:=]\s*)("?\+?\d{6,15}"?)(?![\w.\-])""",
            RegexOption.IGNORE_CASE,
        )

    /** `rt_` / `at_` / `sk_` / `tok_` 前缀的不透明令牌（没有键名时也替换）。 */
    private val opaqueToken = Regex("""\b(?:rt|at|sk|tok)_[A-Za-z0-9_\-]{16,}\b""")

    /**
     * 反馈上传用的整段脱敏（019 FR-032）：逐行 [redact]，再去掉消息正文、手机号、纯数字账号与不透明令牌。
     * 本地日志写入时已脱敏，这里是上传前的第二道保险（旧版本写下的日志、第三方报错文本）。
     */
    fun redactForUpload(text: String): String {
        if (text.isEmpty()) return text
        return text.lineSequence().joinToString("\n") { line ->
            var value = redact(line)
            value = contentPair.replace(value) { "${it.groupValues[1]}<content>" }
            value = phonePair.replace(value) { "${it.groupValues[1]}<phone>" }
            value = accountPair.replace(value) { "${it.groupValues[1]}<phone>" }
            value = opaqueToken.replace(value, "<redacted>")
            value
        }
    }

    /** URL 只保留 scheme、主机、端口与模板化后的路径；有 query/fragment 时以 `?…` 标出。 */
    fun urlForLog(raw: String): String {
        val uri = runCatching { URI(raw) }.getOrNull()
        if (uri == null || uri.scheme == null || uri.host == null) {
            val cut = queryOrFragment.find(raw)?.range?.first ?: return raw
            return raw.substring(0, cut) + "?…"
        }
        val hadQuery = uri.rawQuery != null || uri.rawFragment != null
        val port = if (uri.port >= 0) ":${uri.port}" else ""
        return "${uri.scheme}://${uri.host}$port${pathTemplate(uri.rawPath.orEmpty())}${if (hadQuery) "?…" else ""}"
    }

    /** 接口路径模板：去掉 query，把 ID 段替换成 `:id`（`rooms/1f0e…/messages?before=…` → `rooms/:id/messages`）。 */
    fun pathTemplate(path: String): String {
        val cut = queryOrFragment.find(path)?.range?.first
        val value = if (cut == null) path else path.substring(0, cut)
        val segments = value.split('/')
        // 019 FR-023：二维码落地页 `/u/{token}` 的令牌不论长短一律模板化。
        return segments
            .mapIndexed { index, segment ->
                if (looksLikeId(segment) || (index > 0 && segments[index - 1] == "u" && segment.isNotEmpty())) ":id" else segment
            }.joinToString("/")
    }

    private fun looksLikeId(segment: String): Boolean {
        if (segment.isEmpty()) return false
        if (uuid.matches(segment) || digits.matches(segment)) return true
        // 长随机串（对象存储 key、哈希）：至少同时含字母和数字才算，避免把长单词当 ID。
        return longToken.matches(segment) && segment.any(Char::isDigit) && segment.any(Char::isLetter)
    }
}
