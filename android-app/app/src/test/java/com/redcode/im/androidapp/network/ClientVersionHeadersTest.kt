package com.redcode.im.androidapp.network

import com.redcode.im.androidapp.BuildConfig
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.crash.CrashRecord
import com.redcode.im.androidapp.crash.RemoteCrashReportDataSource
import com.redcode.im.androidapp.realtime.buildHandshakeRequest
import com.redcode.im.androidapp.realtime.mapHandshakeFailure
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.Serializable
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.IOException

/** 011 FR-052：版本上报头与“版本过低”错误识别。 */
class ClientVersionHeadersTest {
    @Test
    fun headers_useAndroidPlatformAndBuildConfigVersion() {
        val headers = ClientVersionHeaders.headers()
        assertEquals("android", headers["X-Client-Platform"])
        assertEquals(BuildConfig.VERSION_NAME, headers["X-Client-Version"])
        assertEquals(BuildConfig.VERSION_CODE.toString(), headers["X-Client-Build"])
        assertTrue(BuildConfig.VERSION_NAME.isNotBlank())
        assertTrue(BuildConfig.VERSION_CODE > 0)
    }

    @Test
    fun apiRequests_carryVersionHeaders_withAndWithoutToken() =
        runTest {
            for (token in listOf(null, "token-1")) {
                val transport = RecordingTransport(HttpResponse(200, """{"value":"ok"}"""))
                APIClient(RedCodeEnvironment.localEmulator(), transport)
                    .get<Reply>(APIEndpoint(HTTPMethod.GET, "/auth/me"), token)
                val headers = transport.lastRequest.headers
                assertEquals("android", headers["X-Client-Platform"])
                assertEquals(BuildConfig.VERSION_NAME, headers["X-Client-Version"])
                assertEquals(BuildConfig.VERSION_CODE.toString(), headers["X-Client-Build"])
                // 既有头不受影响。
                assertEquals("es", headers["X-App-Lang"])
            }
        }

    @Test
    fun objectStorageUploads_doNotCarryVersionHeaders() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, ""))
            APIClient(RedCodeEnvironment.localEmulator(), transport)
                .uploadBytes("https://cos.example/obj?sig=1", HTTPMethod.PUT, mapOf("x-cos-meta" to "1"), byteArrayOf(1))
            assertFalse(transport.lastRequest.headers.containsKey("X-Client-Platform"))
        }

    @Test
    fun crashReport_carriesVersionHeaders() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, "{}"))
            RemoteCrashReportDataSource(transport = transport, endpointUrl = "http://127.0.0.1/api/client/crash-report")
                .postCrashReport(CrashRecord(app_version = "2.4.8 (122)", exception_class = "E", stack = "s"))
            assertEquals("android", transport.lastRequest.headers["X-Client-Platform"])
            assertEquals(BuildConfig.VERSION_CODE.toString(), transport.lastRequest.headers["X-Client-Build"])
        }

    @Test
    fun http426_mapsToClientUpgradeRequired() =
        runTest {
            val transport = RecordingTransport(HttpResponse(426, """{"code":42601,"message":"Cliente desactualizado"}"""))
            val error =
                runCatching {
                    APIClient(RedCodeEnvironment.localEmulator(), transport).get<Reply>(APIEndpoint(HTTPMethod.GET, "/rooms"), "t")
                }.exceptionOrNull()
            assertTrue(error is ClientUpgradeRequiredException)
            assertEquals(426, (error as NetworkFailure).statusCode)
            assertEquals("Cliente desactualizado", error.message)
        }

    @Test
    fun errorCode42601_mapsToClientUpgradeRequiredEvenWithoutStatus426() =
        runTest {
            val transport = RecordingTransport(HttpResponse(400, """{"code":42601,"message":"old"}"""))
            val error =
                runCatching {
                    APIClient(RedCodeEnvironment.localEmulator(), transport).get<Reply>(APIEndpoint(HTTPMethod.GET, "/rooms"))
                }.exceptionOrNull()
            assertTrue(error is ClientUpgradeRequiredException)
            assertEquals(400, (error as NetworkFailure).statusCode)
        }

    @Test
    fun otherErrors_stayPlainNetworkFailure() =
        runTest {
            for (response in listOf(HttpResponse(400, """{"code":42201,"message":"bad"}"""), HttpResponse(500, "oops"))) {
                val error =
                    runCatching {
                        APIClient(RedCodeEnvironment.localEmulator(), RecordingTransport(response))
                            .get<Reply>(APIEndpoint(HTTPMethod.GET, "/rooms"))
                    }.exceptionOrNull()
                assertTrue(error is NetworkFailure)
                assertFalse(error is ClientUpgradeRequiredException)
            }
        }

    @Test
    fun webSocketHandshake_carriesVersionHeaders() {
        val request = buildHandshakeRequest("ws://127.0.0.1:8010/ws?format=proto", ClientVersionHeaders.headers())
        assertEquals("android", request.header("X-Client-Platform"))
        assertEquals(BuildConfig.VERSION_NAME, request.header("X-Client-Version"))
        assertEquals(BuildConfig.VERSION_CODE.toString(), request.header("X-Client-Build"))
        assertNull(request.header("Authorization"))
    }

    @Test
    fun webSocketHandshake426_mapsToClientUpgradeRequired() {
        val original = IOException("Expected HTTP 101 response but was '426 Upgrade Required'")
        val mapped = mapHandshakeFailure(original, 426)
        assertTrue(mapped is ClientUpgradeRequiredException)
        assertSame(original, mapped.cause)
        assertSame(original, mapHandshakeFailure(original, 503))
        assertSame(original, mapHandshakeFailure(original, null))
    }

    @Serializable
    private data class Reply(val value: String)
}
