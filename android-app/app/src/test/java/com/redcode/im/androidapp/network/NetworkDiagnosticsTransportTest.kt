package com.redcode.im.androidapp.network

import com.redcode.im.androidapp.crash.CrashLog
import com.redcode.im.androidapp.crash.InMemoryLogBuffer
import java.io.IOException
import java.net.ServerSocket
import java.net.UnknownHostException
import kotlin.concurrent.thread
import kotlinx.coroutines.test.runTest
import okhttp3.Call
import okhttp3.OkHttpClient
import okhttp3.Request
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class NetworkDiagnosticsTransportTest {
    private fun crashLog() = CrashLog(buffer = InMemoryLogBuffer(), logcatWriter = { _, _ -> })

    @Test
    fun transportFailure_isRecordedWithCause() =
        runTest {
            val diagnostics = NetworkDiagnostics()
            val failing =
                object : OkHttpClient() {
                    override fun newCall(request: Request): Call = throw UnknownHostException("Unable to resolve host")
                }
            val transport = JavaNetHttpTransport(client = failing, crashLog = crashLog(), diagnostics = diagnostics)

            val error =
                runCatching {
                    transport.execute(HttpRequest(HTTPMethod.GET, "https://api.example.com/settings/user-agreement?x=1"))
                }.exceptionOrNull()

            assertTrue(error is UnknownHostException)
            val event = diagnostics.snapshot().single()
            assertEquals(NetworkFailureCause.Dns, event.cause)
            assertEquals("api.example.com", event.host)
            assertEquals("/settings/user-agreement", event.path)
            assertEquals("GET", event.method)
        }

    @Test
    fun successfulResponse_isRecordedWithStatus_evenForHttpErrors() =
        runTest {
            val server = ServerSocket(0)
            val port = server.localPort
            val worker =
                thread {
                    server.use {
                        it.accept().use { socket ->
                            socket.getInputStream().read(ByteArray(2048))
                            socket.getOutputStream().write(
                                "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 2\r\nConnection: close\r\n\r\nno".toByteArray(),
                            )
                            socket.getOutputStream().flush()
                        }
                    }
                }
            val diagnostics = NetworkDiagnostics()
            val transport = JavaNetHttpTransport(crashLog = crashLog(), diagnostics = diagnostics)

            val response = transport.execute(HttpRequest(HTTPMethod.GET, "http://127.0.0.1:$port/healthz?token=SECRET"))
            worker.join(5_000)

            assertEquals(503, response.statusCode)
            val event = diagnostics.snapshot().single()
            assertEquals(503, event.statusCode)
            assertNull(event.cause)
            assertEquals("/healthz", event.path)
            assertTrue(event.durationMs >= 0)
        }

    @Test
    fun cancellation_isNotRecordedAsFailure() =
        runTest {
            val diagnostics = NetworkDiagnostics()
            val cancelling =
                object : OkHttpClient() {
                    override fun newCall(request: Request): Call = throw kotlinx.coroutines.CancellationException("cancelled")
                }
            val transport = JavaNetHttpTransport(client = cancelling, crashLog = crashLog(), diagnostics = diagnostics)
            runCatching { transport.execute(HttpRequest(HTTPMethod.GET, "https://api.example.com/x")) }
            assertTrue(diagnostics.snapshot().isEmpty())
        }

    @Test
    fun ioFailure_isRecordedWithSanitizedDetail() =
        runTest {
            val diagnostics = NetworkDiagnostics()
            val failing =
                object : OkHttpClient() {
                    override fun newCall(request: Request): Call = throw IOException("boom Bearer abc.def https://a/b?token=SECRET")
                }
            val transport = JavaNetHttpTransport(client = failing, crashLog = crashLog(), diagnostics = diagnostics)
            runCatching { transport.execute(HttpRequest(HTTPMethod.POST, "https://api.example.com/auth/login")) }
            val detail = diagnostics.snapshot().single().detail!!
            assertTrue(!detail.contains("SECRET") && !detail.contains("abc.def"))
        }
}
