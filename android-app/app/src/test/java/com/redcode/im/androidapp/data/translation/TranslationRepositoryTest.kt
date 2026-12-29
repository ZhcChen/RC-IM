package com.redcode.im.androidapp.data.translation

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import java.io.IOException
import java.net.SocketTimeoutException
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 按顺序返回响应或抛出异常，并记录所有请求。 */
private class ScriptedTransport(vararg steps: Any) : HttpTransport {
    private val queue = ArrayDeque(steps.toList())
    val requests = mutableListOf<HttpRequest>()

    override suspend fun execute(request: HttpRequest): HttpResponse {
        requests += request
        return when (val step = queue.removeFirst()) {
            is HttpResponse -> step
            is Throwable -> throw step
            else -> error("未知脚本步骤")
        }
    }
}

private fun ok(text: String, source: String = "zh", target: String = "en", cached: Boolean = false) =
    HttpResponse(
        200,
        """{"text":"$text","source":"$source","target":"$target","provider":"deepl","cached":$cached}""",
    )

private fun error(status: Int, message: String) =
    HttpResponse(status, """{"code":1,"message":"$message"}""")

class TranslationRepositoryTest {
    private val session =
        MutableStateFlow<AuthSession?>(AuthSession(AuthUser("user-me", "me", "Me"), TokenPair("access-token", "refresh-token")))

    private fun repository(transport: ScriptedTransport, signedIn: Boolean = true) =
        RemoteTranslationRepository(
            remoteDataSource = HttpTranslationRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)),
            session = if (signedIn) session else MutableStateFlow(null),
        )

    @Test
    fun translate_postsToTranslateWithBearerTokenAndMapsResponse() = runTest {
        val transport = ScriptedTransport(ok("Hello"))

        val result = repository(transport).translate("你好", TranslationLanguage.Zh, TranslationLanguage.En)

        assertEquals("Hello", result.text)
        assertEquals(TranslationLanguage.Zh, result.source)
        assertEquals(TranslationLanguage.En, result.target)
        val request = transport.requests.single()
        assertEquals(HTTPMethod.POST, request.method)
        assertEquals("http://10.0.2.2:8010/translate", request.url)
        assertEquals("Bearer access-token", request.headers["Authorization"])
        assertEquals("""{"text":"你好","source":"zh","target":"en"}""", request.body)
    }

    @Test
    fun translate_spanishUsesEsCode() = runTest {
        val transport = ScriptedTransport(ok("你好", source = "es", target = "zh"))

        repository(transport).translate("Hola", TranslationLanguage.Es, TranslationLanguage.Zh)

        assertTrue(transport.requests.single().body!!.contains(""""source":"es""""))
    }

    @Test
    fun translate_reusesSessionCacheForSamePairAndText() = runTest {
        val transport = ScriptedTransport(ok("Hello"), ok("Hola", target = "es"))
        val repository = repository(transport)

        val first = repository.translate("你好", TranslationLanguage.Zh, TranslationLanguage.En)
        val second = repository.translate("你好", TranslationLanguage.Zh, TranslationLanguage.En)
        val otherTarget = repository.translate("你好", TranslationLanguage.Zh, TranslationLanguage.Es)

        assertEquals("Hello", first.text)
        assertEquals("Hello", second.text)
        assertEquals("Hola", otherTarget.text)
        assertEquals("相同语对与原文只请求一次，换目标语言要再请求", 2, transport.requests.size)
    }

    @Test
    fun translate_doesNotCacheFailures() = runTest {
        val transport = ScriptedTransport(error(503, "translation.upstream_failed"), ok("Hello"))
        val repository = repository(transport)

        assertTrue(
            runCatching { repository.translate("你好", TranslationLanguage.Zh, TranslationLanguage.En) }
                .exceptionOrNull() is TranslationFailure,
        )
        val retried = repository.translate("你好", TranslationLanguage.Zh, TranslationLanguage.En)

        assertEquals("Hello", retried.text)
        assertEquals(2, transport.requests.size)
    }

    @Test
    fun translate_sameLanguageReturnsOriginalWithoutRequest() = runTest {
        val transport = ScriptedTransport()

        val result = repository(transport).translate("你好", TranslationLanguage.Zh, TranslationLanguage.Zh)

        assertEquals("你好", result.text)
        assertTrue(transport.requests.isEmpty())
    }

    @Test
    fun translate_rejectsBlankAndOversizedTextBeforeSending() = runTest {
        val transport = ScriptedTransport()
        val repository = repository(transport)

        val blank = runCatching { repository.translate("   ", TranslationLanguage.Zh, TranslationLanguage.En) }
            .exceptionOrNull() as TranslationFailure
        val tooLong = runCatching {
            repository.translate("字".repeat(MAX_TRANSLATION_CHARS + 1), TranslationLanguage.Zh, TranslationLanguage.En)
        }.exceptionOrNull() as TranslationFailure

        assertEquals(TranslationFailureKind.InvalidRequest, blank.kind)
        assertEquals(TranslationFailureKind.TextTooLong, tooLong.kind)
        assertTrue(transport.requests.isEmpty())
    }

    @Test
    fun translate_countsSupplementaryCodePointsOnceForTheLimit() = runTest {
        val transport = ScriptedTransport(ok("x"))

        // 5000 个代理对字符 = 10000 个 UTF-16 单元，但只有 5000 个字符，不超限。
        repository(transport).translate("😀".repeat(MAX_TRANSLATION_CHARS), TranslationLanguage.En, TranslationLanguage.Zh)

        assertEquals(1, transport.requests.size)
    }

    @Test
    fun translate_mapsServerErrorsToStableFailureKinds() = runTest {
        val cases =
            listOf(
                error(429, "translation.rate_limited") to TranslationFailureKind.RateLimited,
                error(400, "待翻译文本不能为空") to TranslationFailureKind.InvalidRequest,
                error(409, "translation.e2ee_disabled") to TranslationFailureKind.E2eeDisabled,
                error(503, "translation.disabled") to TranslationFailureKind.Disabled,
                error(503, "translation.quota_exceeded") to TranslationFailureKind.Upstream,
                error(503, "translation.upstream_busy") to TranslationFailureKind.Upstream,
                error(503, "translation.upstream_auth_failed") to TranslationFailureKind.Upstream,
                error(503, "translation.upstream_failed") to TranslationFailureKind.Upstream,
                error(500, "internal") to TranslationFailureKind.Unknown,
            )
        cases.forEach { (response, expected) ->
            val failure =
                runCatching {
                    repository(ScriptedTransport(response)).translate("你好", TranslationLanguage.Zh, TranslationLanguage.En)
                }.exceptionOrNull() as TranslationFailure
            assertEquals(response.body, expected, failure.kind)
        }
    }

    @Test
    fun translate_keepsServerCodeForDiagnostics() = runTest {
        val failure =
            runCatching {
                repository(ScriptedTransport(error(503, "translation.quota_exceeded")))
                    .translate("你好", TranslationLanguage.Zh, TranslationLanguage.En)
            }.exceptionOrNull() as TranslationFailure

        assertEquals("translation.quota_exceeded", failure.code)
        assertEquals(503, failure.statusCode)
    }

    @Test
    fun translate_mapsTransportErrors() = runTest {
        val timeout =
            runCatching {
                repository(ScriptedTransport(SocketTimeoutException("timeout")))
                    .translate("你好", TranslationLanguage.Zh, TranslationLanguage.En)
            }.exceptionOrNull() as TranslationFailure
        val offline =
            runCatching {
                repository(ScriptedTransport(IOException("offline")))
                    .translate("你好", TranslationLanguage.Zh, TranslationLanguage.En)
            }.exceptionOrNull() as TranslationFailure

        assertEquals(TranslationFailureKind.Timeout, timeout.kind)
        assertEquals(TranslationFailureKind.Network, offline.kind)
    }

    @Test
    fun translate_requiresSession() = runTest {
        val transport = ScriptedTransport()

        val failure =
            runCatching {
                repository(transport, signedIn = false).translate("你好", TranslationLanguage.Zh, TranslationLanguage.En)
            }.exceptionOrNull() as TranslationFailure

        assertEquals(TranslationFailureKind.SignedOut, failure.kind)
        assertTrue(transport.requests.isEmpty())
    }

    @Test
    fun isAvailable_readsStatusEndpoint() = runTest {
        val transport = ScriptedTransport(HttpResponse(200, """{"available":true,"provider":"deepl"}"""))

        assertTrue(repository(transport).isAvailable())

        val request = transport.requests.single()
        assertEquals(HTTPMethod.GET, request.method)
        assertEquals("http://10.0.2.2:8010/translate/status", request.url)
        assertEquals("Bearer access-token", request.headers["Authorization"])
    }

    @Test
    fun isAvailable_falseWhenServerSaysUnavailable() = runTest {
        val transport = ScriptedTransport(HttpResponse(200, """{"available":false,"provider":"deepl"}"""))

        assertFalse(repository(transport).isAvailable())
    }

    @Test
    fun isAvailable_failureIsReportedNotSwallowed() = runTest {
        val failure =
            runCatching { repository(ScriptedTransport(IOException("offline"))).isAvailable() }
                .exceptionOrNull() as TranslationFailure

        assertEquals(TranslationFailureKind.Network, failure.kind)
    }

    @Test
    fun translate_forwardsContextAndIsolatesCacheByContext() = runTest {
        val transport = ScriptedTransport(ok("太好吃了"), ok("太棒了"))
        val repository = repository(transport)
        val food = listOf(TranslationContextMessage(role = "peer", text = "Qué rica sopa"))
        val event = listOf(TranslationContextMessage(role = "reply", text = "Sobres rojos"))

        val first = repository.translate("está muy buena", TranslationLanguage.Es, TranslationLanguage.Zh, food)
        val second = repository.translate("está muy buena", TranslationLanguage.Es, TranslationLanguage.Zh, food)
        val third = repository.translate("está muy buena", TranslationLanguage.Es, TranslationLanguage.Zh, event)

        assertEquals("太好吃了", first.text)
        assertEquals("太好吃了", second.text)
        assertTrue(second.cached)
        assertEquals("太棒了", third.text)
        assertEquals(2, transport.requests.size)
        assertEquals(
            """{"text":"está muy buena","source":"es","target":"zh","context":[{"role":"peer","text":"Qué rica sopa"}]}""",
            transport.requests[0].body,
        )
        assertEquals(
            """{"text":"está muy buena","source":"es","target":"zh","context":[{"role":"reply","text":"Sobres rojos"}]}""",
            transport.requests[1].body,
        )
    }
}
