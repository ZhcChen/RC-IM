package com.redcode.im.androidapp.network

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.Serializable
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Test

class APIClientTest {
    @Test
    fun authenticated401_replaysSameRequestOnceWithRefreshedToken() = runTest {
        val requests = mutableListOf<HttpRequest>()
        var refreshCalls = 0
        val transport = object : HttpTransport {
            override suspend fun execute(request: HttpRequest): HttpResponse {
                requests += request
                return if (requests.size == 1) HttpResponse(401, "expired") else HttpResponse(200, """{"value":"ok"}""")
            }
        }
        val client = APIClient(RedCodeEnvironment.localEmulator(), transport, refreshAccessToken = { stale, deletedHint ->
            assertEquals("old", stale)
            assertEquals(false, deletedHint)
            ++refreshCalls
            "new"
        })
        assertEquals("ok", client.post<TestRequest, TestResponse>(APIEndpoint(HTTPMethod.POST, "/messages"), TestRequest("body"), "old").value)
        assertEquals(1, refreshCalls)
        assertEquals(2, requests.size)
        assertEquals(requests[0].copy(headers = requests[0].headers + ("Authorization" to "Bearer new")), requests[1])
    }

    @Test
    fun repeated401_stopsAfterOneReplay() = runTest {
        var requests = 0
        var refreshCalls = 0
        val client = APIClient(RedCodeEnvironment.localEmulator(), object : HttpTransport {
            override suspend fun execute(request: HttpRequest): HttpResponse {
                ++requests
                return HttpResponse(401, "expired")
            }
        }, refreshAccessToken = { _, _ -> ++refreshCalls; "new" })
        val error = runCatching { client.get<TestResponse>(APIEndpoint(HTTPMethod.GET, "/rooms"), "old") }.exceptionOrNull()
        assertEquals(401, (error as NetworkFailure).statusCode)
        assertEquals(2, requests)
        assertEquals(1, refreshCalls)
    }

    @Test
    fun anonymousAndNon401_doNotRefresh() = runTest {
        for ((status, token) in listOf(401 to null, 403 to "old", 503 to "old")) {
            var requests = 0
            val client = APIClient(RedCodeEnvironment.localEmulator(), object : HttpTransport {
                override suspend fun execute(request: HttpRequest): HttpResponse {
                    ++requests
                    return HttpResponse(status, "rejected")
                }
            }, refreshAccessToken = { _, _ -> error("must not refresh") })
            assertEquals(status, (runCatching { client.get<TestResponse>(APIEndpoint(HTTPMethod.GET, "/rooms"), token) }.exceptionOrNull() as NetworkFailure).statusCode)
            assertEquals(1, requests)
        }
    }

    @Test
    fun invalidatedSession_doesNotReplayWithAnotherAccount() = runTest {
        var requests = 0
        val client = APIClient(RedCodeEnvironment.localEmulator(), object : HttpTransport {
            override suspend fun execute(request: HttpRequest): HttpResponse {
                ++requests
                return HttpResponse(401, "expired")
            }
        }, refreshAccessToken = { _, _ -> null })
        assertEquals(401, (runCatching { client.get<TestResponse>(APIEndpoint(HTTPMethod.GET, "/rooms"), "old") }.exceptionOrNull() as NetworkFailure).statusCode)
        assertEquals(1, requests)
    }

    /** 011 T044（对齐 T091）：只有令牌类 401（无业务码或 40001/40002/40003）才刷新；40004 等业务 401 直接抛出。 */
    @Test
    fun only401WithTokenErrorCodes_refresh() = runTest {
        val cases =
            listOf(
                """{"code":40001,"message":"x"}""" to true,
                """{"code":40002,"message":"x"}""" to true,
                """{"code":40003,"message":"x"}""" to true,
                "" to true,
                """{"code":40004,"message":"wrong password"}""" to false,
                """{"code":40101,"message":"x"}""" to false,
            )
        for ((body, refreshes) in cases) {
            var requests = 0
            var refreshCalls = 0
            val client = APIClient(RedCodeEnvironment.localEmulator(), object : HttpTransport {
                override suspend fun execute(request: HttpRequest): HttpResponse {
                    ++requests
                    return if (requests == 1) HttpResponse(401, body) else HttpResponse(200, """{"value":"ok"}""")
                }
            }, refreshAccessToken = { _, _ -> ++refreshCalls; "new" })
            val result = runCatching { client.get<TestResponse>(APIEndpoint(HTTPMethod.GET, "/rooms"), "old") }
            assertEquals(body, if (refreshes) 1 else 0, refreshCalls)
            assertEquals(body, if (refreshes) 2 else 1, requests)
            assertEquals(body, refreshes, result.isSuccess)
        }
    }

    /** 删号后旧令牌被拦截（401 / 40001“用户不存在或已被删除”，西语改写后同样识别）：恢复入口收到删号线索。 */
    @Test
    fun deletedAccountMessage_passesHintToRecovery() = runTest {
        for (message in listOf("用户不存在或已被删除", "El usuario no existe o ha sido eliminado", "token expired")) {
            val hints = mutableListOf<Boolean>()
            val client = APIClient(RedCodeEnvironment.localEmulator(), object : HttpTransport {
                override suspend fun execute(request: HttpRequest): HttpResponse =
                    HttpResponse(401, """{"code":40001,"message":"$message"}""")
            }, refreshAccessToken = { _, hint -> hints += hint; null })
            runCatching { client.get<TestResponse>(APIEndpoint(HTTPMethod.GET, "/rooms"), "old") }
            assertEquals(listOf(message != "token expired"), hints)
        }
    }

    @Test
    fun endpoint_buildsUrlFromEnvironment() {
        val environment = RedCodeEnvironment("http://127.0.0.1:8010/", "ws://127.0.0.1:8010/ws")

        assertEquals(
            "http://127.0.0.1:8010/auth/login",
            APIEndpoint(HTTPMethod.POST, "/auth/login").url(environment),
        )
        assertThrows(IllegalArgumentException::class.java) {
            APIEndpoint(HTTPMethod.GET, "auth/me")
        }
    }

    @Test
    fun endpoint_appendsAndEncodesQueryParams() {
        val environment = RedCodeEnvironment("http://127.0.0.1:8010/", "ws://127.0.0.1:8010/ws")

        val url =
            APIEndpoint(
                HTTPMethod.GET,
                "/versions/latest",
                queryParams =
                    mapOf(
                        "platform" to "android",
                        "channel" to "stable",
                        "current_version" to "2.0.0+build.1",
                    ),
            ).url(environment)

        assertEquals(
            "http://127.0.0.1:8010/versions/latest?platform=android&channel=stable&current_version=2.0.0%2Bbuild.1",
            url,
        )
    }

    @Test
    fun post_setsJsonHeadersAuthorizationAndDecodesResponse() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, """{"value":"ok","ignored":1}"""))
            val client = APIClient(RedCodeEnvironment.localEmulator(), transport)

            val response =
                client.post<TestRequest, TestResponse>(
                    APIEndpoint(HTTPMethod.POST, "/auth/login"),
                    TestRequest("tester"),
                    bearerToken = "token-1",
                )

            assertEquals("ok", response.value)
            assertEquals(HTTPMethod.POST, transport.lastRequest.method)
            assertEquals("http://10.0.2.2:8010/auth/login", transport.lastRequest.url)
            assertEquals("application/json", transport.lastRequest.headers["Accept"])
            assertEquals("application/json", transport.lastRequest.headers["Content-Type"])
            assertEquals("Bearer token-1", transport.lastRequest.headers["Authorization"])
            assertEquals("es", transport.lastRequest.headers["X-App-Lang"])
            assertEquals("""{"name":"tester"}""", transport.lastRequest.body)
        }

    @Test
    fun get_omitsBodyAndContentType() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, """{"value":"me"}"""))
            val client = APIClient(RedCodeEnvironment.localEmulator(), transport)

            val response: TestResponse = client.get(APIEndpoint(HTTPMethod.GET, "/auth/me"))

            assertEquals("me", response.value)
            assertEquals(null, transport.lastRequest.body)
            assertEquals(false, transport.lastRequest.headers.containsKey("Content-Type"))
        }

    @Test
    fun httpError_extractsBackendMessage() =
        runTest {
            val client =
                APIClient(
                    RedCodeEnvironment.localEmulator(),
                    RecordingTransport(HttpResponse(401, """{"message":"账号或密码错误"}""")),
                )

            val error = runCatching { client.get<TestResponse>(APIEndpoint(HTTPMethod.GET, "/auth/me")) }.exceptionOrNull()
            assertEquals(true, error is NetworkFailure)
            error as NetworkFailure
            assertEquals(401, error.statusCode)
            assertEquals("账号或密码错误", error.message)
        }

    @Test
    fun invalidJson_throwsDecodingFailure() =
        runTest {
            val client =
                APIClient(
                    RedCodeEnvironment.localEmulator(),
                    RecordingTransport(HttpResponse(200, """{"unexpected":true}""")),
                )

            val error = runCatching { client.get<TestResponse>(APIEndpoint(HTTPMethod.GET, "/auth/me")) }.exceptionOrNull()
            assertEquals(true, error is NetworkFailure)
            error as NetworkFailure
            assertEquals("响应解析失败", error.message)
        }

    @Test
    fun sendNoResponse_acceptsEmptySuccessBody() =
        runTest {
            val transport = RecordingTransport(HttpResponse(204, ""))
            val client = APIClient(RedCodeEnvironment.localEmulator(), transport)

            client.sendNoResponse(APIEndpoint(HTTPMethod.DELETE, "/rooms/room-1/rules/rule-1"), bearerToken = "token-1")

            assertEquals(HTTPMethod.DELETE, transport.lastRequest.method)
            assertEquals("Bearer token-1", transport.lastRequest.headers["Authorization"])
        }

    @Test
    fun uploadBytes_sendsRawBodyToAbsoluteUrl() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, "ok"))
            val client = APIClient(RedCodeEnvironment.localEmulator(), transport)
            val bytes = "image-bytes".encodeToByteArray()

            client.uploadBytes(
                url = "http://127.0.0.1:19080/mock-bucket/messages/r1/a.png",
                method = HTTPMethod.PUT,
                headers = mapOf("X-Test" to "1"),
                bytes = bytes,
                contentType = "image/png",
            )

            assertEquals(HTTPMethod.PUT, transport.lastRequest.method)
            assertEquals("http://127.0.0.1:19080/mock-bucket/messages/r1/a.png", transport.lastRequest.url)
            assertEquals("1", transport.lastRequest.headers["X-Test"])
            assertEquals("image/png", transport.lastRequest.headers["Content-Type"])
            assertEquals(null, transport.lastRequest.body)
            assertEquals(bytes.toList(), transport.lastRequest.bodyBytes?.toList())
        }

    @Test
    fun downloadBytes_returnsRawBodyFromAbsoluteUrl() =
        runTest {
            val bytes = byteArrayOf(0, 1, 2, 3)
            val transport = RecordingTransport(HttpResponse(statusCode = 200, body = "", bodyBytes = bytes))
            val client = APIClient(RedCodeEnvironment.localEmulator(), transport)

            val downloaded = client.downloadBytes("http://127.0.0.1:19080/mock-bucket/a.bin")

            assertEquals(HTTPMethod.GET, transport.lastRequest.method)
            assertEquals("http://127.0.0.1:19080/mock-bucket/a.bin", transport.lastRequest.url)
            assertEquals(bytes.toList(), downloaded.toList())
        }

    @Test
    fun downloadBytes_passesMaxResponseBytesToTransport() =
        runTest {
            val bytes = byteArrayOf(0, 1, 2, 3)
            val transport = RecordingTransport(HttpResponse(statusCode = 200, body = "", bodyBytes = bytes))
            val client = APIClient(RedCodeEnvironment.localEmulator(), transport)

            client.downloadBytes("http://127.0.0.1:19080/mock-bucket/a.bin", maxBytes = 1024)

            assertEquals(1024L, transport.lastRequest.maxResponseBytes)
        }

    @Serializable
    private data class TestRequest(val name: String)

    @Serializable
    private data class TestResponse(val value: String)
}

class RecordingTransport(
    private val response: HttpResponse,
) : HttpTransport {
    lateinit var lastRequest: HttpRequest
        private set

    override suspend fun execute(request: HttpRequest): HttpResponse {
        lastRequest = request
        return response
    }
}
