package com.redcode.im.androidapp.ui.i18n

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.network.toDisplayError
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.ui.i18n.ServerErrorText.Resolution
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.Serializable
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** T051：服务端错误语言——`X-App-Lang` 随界面语言、业务码映射全覆盖、未映射错误的分类提示与原文附注。 */
class ServerErrorTextTest {
    @After
    fun tearDown() {
        AppText.languageOverride = null
    }

    // region 请求头

    @Test
    fun headerFollowsUiLanguageAndFallsBackToSpanish() {
        assertEquals("未安装资源时与此前固定值一致", "es", AppText.serverLanguageHeader())
        AppLanguage.selectable.forEach { language ->
            AppText.languageOverride = language
            assertEquals(language.name, if (language.isChinese) "zh" else "es", AppText.serverLanguageHeader())
        }
    }

    @Serializable
    private data class Empty(val ok: Boolean = true)

    private class RecordingTransport : HttpTransport {
        val requests = mutableListOf<HttpRequest>()
        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return HttpResponse(200, """{"ok":true}""")
        }
    }

    @Test
    fun apiClientSendsHeaderForCurrentLanguageOnEveryRequest() =
        runTest {
            val transport = RecordingTransport()
            val client = APIClient(RedCodeEnvironment.localEmulator(), transport, upgradeSignal = null)
            AppText.languageOverride = AppLanguage.TraditionalChinese
            client.get<Empty>(APIEndpoint(HTTPMethod.GET, "/users/me"))
            AppText.languageOverride = AppLanguage.French
            client.get<Empty>(APIEndpoint(HTTPMethod.GET, "/users/me"))
            assertEquals(listOf("zh", "es"), transport.requests.map { it.headers["X-App-Lang"] })
        }

    // endregion

    // region 映射表覆盖（反向验证）

    /** 服务端全部业务码（`api/src/error.rs` `AppError::error_code`，2026-12-01 v4）。新增码时这里与映射表同步。 */
    private val allServerCodes = setOf(
        40001, 40002, 40003, 40004,
        40301, 40302, 40303, 40304, 40305, 40306,
        40401, 40410, 40411,
        40901, 40902, 40903,
        41001, 41002, 41003, 41004,
        42201, 42202, 42601, 42901, 42902,
        50001, 50101, 50201, 50301, 50302,
    )

    @Test
    fun everyServerCodeIsMappedExactlyOnce() {
        val dedicated = ServerErrorText.dedicatedRes.keys
        val category = ServerErrorText.categoryRes.keys
        assertTrue("同一个码不能既是专用又是分类", dedicated.intersect(category).isEmpty())
        val covered = dedicated + category
        assertEquals("未覆盖：${allServerCodes - covered}", allServerCodes, covered)
    }

    @Test
    fun dedicatedCodesIgnoreServerTextInEveryLanguage() {
        AppLanguage.selectable.forEach { language ->
            ServerErrorText.dedicatedRes.forEach { (code, res) ->
                listOf("El enlace de invitación ha caducado", "邀请链接已过期", "HTTP 410").forEach { raw ->
                    assertEquals("$language $code", Resolution.Localized(res), ServerErrorText.resolve(410, code, raw, language))
                }
            }
        }
    }

    // endregion

    // region 未映射错误

    private val spanish = "No se puede eliminar a este miembro"
    private val chinese = "不能移除该成员"

    @Test
    fun rawShownOnlyWhenItMatchesUiLanguage() {
        assertEquals(Resolution.Raw(spanish), ServerErrorText.resolve(403, 40301, spanish, AppLanguage.Spanish))
        assertEquals(Resolution.Raw(chinese), ServerErrorText.resolve(403, 40301, chinese, AppLanguage.SimplifiedChinese))
        assertEquals(
            "英文界面：分类提示 + 西语原文",
            Resolution.Localized(R.string.server_error_forbidden, spanish),
            ServerErrorText.resolve(403, 40301, spanish, AppLanguage.English),
        )
        assertEquals(
            "英文界面不附中文原文",
            Resolution.Localized(R.string.server_error_forbidden),
            ServerErrorText.resolve(403, 40301, chinese, AppLanguage.English),
        )
        assertEquals(
            "繁中界面：分类提示 + 简体原文",
            Resolution.Localized(R.string.server_error_not_found, chinese),
            ServerErrorText.resolve(404, 40401, chinese, AppLanguage.TraditionalChinese),
        )
        assertEquals(
            Resolution.Localized(R.string.server_error_invalid_request, spanish),
            ServerErrorText.resolve(400, 42201, spanish, AppLanguage.Japanese),
        )
    }

    @Test
    fun categoryFallsBackToStatusThenNull() {
        assertEquals(Resolution.Localized(R.string.server_error_conflict), ServerErrorText.resolve(409, null, "HTTP 409", AppLanguage.German))
        assertEquals(Resolution.Localized(R.string.service_unavailable), ServerErrorText.resolve(503, null, "", AppLanguage.German))
        assertNull("认不出的状态码交给调用方兜底", ServerErrorText.resolve(418, null, "HTTP 418", AppLanguage.German))
    }

    @Test
    fun knownChineseMessagesStillWinOverCategory() {
        assertEquals(
            "zh 请求头下中文文案表重新生效",
            Resolution.Localized(R.string.server_msg_group_member_limit),
            ServerErrorText.resolve(403, 40301, "群成员已达到上限", AppLanguage.English),
        )
    }

    @Test
    fun localizeServerErrorRendersDetailFormat() {
        AppText.languageOverride = AppLanguage.English
        // 单测资源按简体中文解析，渲染出中文模板，验证括号格式与原文代入。
        assertEquals(
            "没有权限执行此操作（$spanish）",
            localizeServerError(NetworkFailure(statusCode = 403, message = spanish, code = 40301)),
        )
        assertEquals(
            "邀请链接已过期",
            localizeServerError(NetworkFailure(statusCode = 410, message = spanish, code = 41001)),
        )
        // 非服务端错误（无状态码）沿用旧规则。
        assertEquals("plain", localizeServerError(IllegalStateException("plain")))
        // DisplayError 也带上业务码。
        val display = NetworkFailure(statusCode = 410, message = spanish, code = 41004).toDisplayError("fallback")
        assertEquals(41004, display.code)
        assertEquals("该群已解散", display.localizedMessage())
    }

    // endregion

    // region 审查修复（F1 英文原文、F2 内部细节、F3 认不出交给调用方、F4 客户端已本地化、F8 标点）

    @Test
    fun rawLanguageHeuristic() {
        listOf(
            "Invalid user ID in token", "Room not found", "User is not a member of this room",
            "You are not a member of this room", "Invalid user ID", "Group settings not found",
            "Join request not found or already reviewed", "Room is not joinable", "Invalid pagination bounds",
            "Status is required", "User is not muted", "Room has no members",
        ).forEach { assertEquals(it, ServerErrorText.RawLanguage.English, ServerErrorText.rawLanguage(it)) }
        listOf(
            "Ya son amigos, no se puede añadir de nuevo", "No se puede eliminar a este miembro",
            "El grupo no existe", "Solo el propietario puede disolver el grupo", "¿Seguro?",
        ).forEach { assertEquals(it, ServerErrorText.RawLanguage.Spanish, ServerErrorText.rawLanguage(it)) }
        assertEquals(ServerErrorText.RawLanguage.Chinese, ServerErrorText.rawLanguage(chinese))
        assertEquals(ServerErrorText.RawLanguage.Unknown, ServerErrorText.rawLanguage("Usuario bloqueado"))
    }

    /** F1：西语界面（含西语固定版）不直出、也不附英文原文，只给西语分类提示。 */
    @Test
    fun englishRawNeverShownOnSpanishUi() {
        listOf(
            Triple("Room not found", 40401, R.string.server_error_not_found) to 404,
            Triple("You are not a member of this room", 40301, R.string.server_error_forbidden) to 403,
            Triple("Invalid user ID", 42201, R.string.server_error_invalid_request) to 422,
            Triple("Invalid user ID in token", 40002, R.string.g3_session_expired) to 401,
        ).forEach { (case, status) ->
            val (raw, code, res) = case
            assertEquals(raw, Resolution.Localized(res), ServerErrorText.resolve(status, code, raw, AppLanguage.Spanish))
        }
        assertEquals(Resolution.Raw("Room not found"), ServerErrorText.resolve(404, 40401, "Room not found", AppLanguage.English))
        assertEquals(
            Resolution.Localized(R.string.server_error_not_found, "Room not found"),
            ServerErrorText.resolve(404, 40401, "Room not found", AppLanguage.French),
        )
        assertEquals(
            Resolution.Raw("Usuario bloqueado"),
            ServerErrorText.resolve(403, 40301, "Usuario bloqueado", AppLanguage.Spanish),
        )
    }

    /** F2：5xx / 5xxxx 一律不直出也不附原文（S3、Redis 等内部错误）。 */
    @Test
    fun serverFaultsNeverShowRaw() {
        val samples = listOf(
            Triple("上传文件到 S3 兼容对象存储 失败: dispatch failure", 50001, 500),
            Triple("Error al subir el archivo al almacenamiento", 50001, 500),
            Triple("Connection reset by peer", 50301, 503),
            Triple("缓存服务不可用", null, 502),
        )
        AppLanguage.selectable.forEach { language ->
            samples.forEach { (raw, code, status) ->
                val expected = if (code == 50001) R.string.error_unexpected_generic else R.string.service_unavailable
                assertEquals("$language $raw", Resolution.Localized(expected), ServerErrorText.resolve(status, code, raw, language))
            }
        }
    }

    /** F2：4xx 也可能带响应体或内部细节：XML、HTML、JSON、堆栈、路径、超长文本都不展示。 */
    @Test
    fun leakyRawNeverShownInAnyLanguage() {
        val leaks = listOf(
            """<?xml version="1.0"?><Error><Code>AccessDenied</Code><Message>Request has expired</Message></Error>""",
            "<html><body><h1>413 Request Entity Too Large</h1></body></html>",
            """{"error":"bad request","trace_id":"abc"}""",
            "thread 'tokio-runtime-worker' panicked at src/handlers/chat.rs:42:5",
            "Error: NoSuchKey\n    at S3Client.send (/app/node_modules/sdk/index.js:10:5)",
            "No se pudo leer /var/lib/redcode/uploads/a.png",
            "sqlx::Error: RowNotFound",
            "java.lang.IllegalStateException: boom",
            "No se puede " + "procesar ".repeat(20),
        )
        AppLanguage.selectable.forEach { language ->
            leaks.forEach { raw ->
                assertEquals("$language $raw", Resolution.Localized(R.string.server_error_not_found), ServerErrorText.resolve(404, 40401, raw, language))
            }
        }
    }

    /** F2：直传 / 下载失败只保留状态码，响应体不进入 message。 */
    @Test
    fun directUploadAndDownloadFailuresDoNotCarryResponseBody() =
        runTest {
            val xml = """<?xml version="1.0"?><Error><Code>AccessDenied</Code><Resource>/bucket/a.png</Resource></Error>"""
            val transport = object : HttpTransport {
                override suspend fun execute(request: HttpRequest): HttpResponse = HttpResponse(403, xml)
            }
            val client = APIClient(RedCodeEnvironment.localEmulator(), transport, upgradeSignal = null)
            val upload = runCatching { client.uploadBytes("http://storage.local/a.png", HTTPMethod.PUT, emptyMap(), byteArrayOf(1)) }
            assertEquals("HTTP 403", upload.exceptionOrNull()?.message)
            val download = runCatching { client.downloadBytes("http://storage.local/a.png") }
            assertEquals("HTTP 403", download.exceptionOrNull()?.message)
            val api = runCatching { client.get<Empty>(APIEndpoint(HTTPMethod.GET, "/users/me")) }
            assertEquals("非 JSON 错误体不当原文", "HTTP 403", api.exceptionOrNull()?.message)
        }

    /** F3：认不出的状态码（405 / 413 等）交给调用方兜底，不再退回旧逻辑直出原文或 HTML。 */
    @Test
    fun unknownStatusFallsBackToCallerInsteadOfRaw() {
        AppText.languageOverride = AppLanguage.Japanese
        assertNull(localizeServerError(NetworkFailure(statusCode = 413, message = "<html>413 Request Entity Too Large</html>")))
        assertNull(localizeServerError(NetworkFailure(statusCode = 405, message = spanish)))
        val display = NetworkFailure(statusCode = 413, message = spanish).toDisplayError("场景兜底")
        assertEquals("场景兜底", display.localizedMessage())
        assertEquals(
            "无兜底时用通用失败文案",
            AppText.string(R.string.error_unexpected_generic),
            localizeServerFailure(405, null, spanish),
        )
    }

    /** F4：客户端已本地化的失败原样显示，不被替换成分类提示。 */
    @Test
    fun clientLocalizedFailuresAreShownAsIs() {
        AppText.languageOverride = AppLanguage.Japanese
        val failure = NetworkFailure(statusCode = 404, message = "ユーザーが見つかりません", clientLocalized = true)
        assertEquals("ユーザーが見つかりません", localizeServerError(failure))
        assertEquals("ユーザーが見つかりません", failure.toDisplayError("fallback").localizedMessage())
        AppText.languageOverride = AppLanguage.English
        val english = NetworkFailure(statusCode = 401, message = "Signed in with a different account", clientLocalized = true)
        assertEquals("Signed in with a different account", localizeServerError(english))
    }

    /** F8：分类提示末尾的句号在拼接括号原文前去掉。 */
    @Test
    fun detailJoinDropsTerminalPunctuation() {
        assertEquals("没有权限执行此操作", ServerErrorText.trimTerminalPunctuation("没有权限执行此操作。"))
        assertEquals("Try again", ServerErrorText.trimTerminalPunctuation("Try again."))
        assertEquals("कृपया पुनः प्रयास करें", ServerErrorText.trimTerminalPunctuation("कृपया पुनः प्रयास करें।"))
        AppText.languageOverride = AppLanguage.German
        val text = localizeServerError(NetworkFailure(statusCode = 409, message = "Ya son amigos", code = 40901)).orEmpty()
        assertFalse(text, text.contains("。（") || text.contains(". ("))
        assertTrue(text, text.contains("Ya son amigos"))
    }

    // endregion
}
