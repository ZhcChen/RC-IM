package com.redcode.im.androidapp.network

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.crash.CrashLog
import com.redcode.im.androidapp.crash.InMemoryLogBuffer
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.net.ServerSocket
import java.net.SocketTimeoutException
import java.util.concurrent.CompletableFuture
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.Serializable
import okhttp3.Call
import okhttp3.OkHttpClient
import okhttp3.Request
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * F15：网络错误路径的 CrashLog 写入测试（JVM，无 Robolectric）。
 * 每个用例注入独立的 CrashLog / InMemoryLogBuffer，避免单例跨用例污染。
 */
class NetworkErrorCrashLogTest {
    private fun newCrashLog(): CrashLog =
        CrashLog(buffer = InMemoryLogBuffer(), logcatWriter = { _, _ -> })

    @Test
    fun javaNetHttpTransport_transportFailure_writesNetLogLine() =
        runTest {
            val crashLog = newCrashLog()
            val failingClient =
                object : OkHttpClient() {
                    override fun newCall(request: Request): Call =
                        throw IOException("connection refused")
                }
            val transport = JavaNetHttpTransport(client = failingClient, crashLog = crashLog)
            val request = HttpRequest(method = HTTPMethod.GET, url = "http://127.0.0.1:1/")

            val error = runCatching { transport.execute(request) }.exceptionOrNull()

            assertTrue("应抛出传输异常", error is IOException)
            val lines = crashLog.buffer.snapshot()
            assertTrue(
                "应有 Net 失败日志行: $lines",
                lines.any { it.startsWith("[Net]") && it.contains("失败") && it.contains(request.url) },
            )
        }

    @Test
    fun javaNetHttpTransport_progressUploadFlushesSmallBody() =
        runTest {
            val bytes = ByteArray(123) { it.toByte() }
            val (received, progress) = uploadToLocalServer(bytes)

            assertTrue("请求体必须完整写入", bytes.contentEquals(received))
            assertTrue("进度必须到达请求体长度: $progress", progress.lastOrNull() == bytes.size.toLong())
        }

    @Test
    fun javaNetHttpTransport_progressUploadFlushesUnalignedBodyTail() =
        runTest {
            val bytes = ByteArray(8 * 1024 + 17) { (it % 251).toByte() }
            val (received, progress) = uploadToLocalServer(bytes)

            assertTrue("非分段对齐请求体必须完整写入", bytes.contentEquals(received))
            assertTrue("进度必须到达请求体长度: $progress", progress.lastOrNull() == bytes.size.toLong())
        }

    private suspend fun uploadToLocalServer(bytes: ByteArray): Pair<ByteArray, List<Long>> {
        val server = ServerSocket(0)
        val received = CompletableFuture<ByteArray>()
        val serverThread =
            thread(start = true, name = "http-upload-test") {
                try {
                    server.accept().use { socket ->
                        socket.soTimeout = 5_000
                        val input = socket.getInputStream()
                        val header = readHttpHeaders(input)
                        val contentLength =
                            Regex("(?im)^Content-Length:\\s*(\\d+)")
                                .find(header)
                                ?.groupValues
                                ?.get(1)
                                ?.toInt()
                                ?: error("缺少 Content-Length: $header")
                        val body = ByteArray(contentLength)
                        var offset = 0
                        while (offset < body.size) {
                            val count = input.read(body, offset, body.size - offset)
                            if (count < 0) error("请求体提前结束: $offset/$contentLength")
                            offset += count
                        }
                        received.complete(body)
                        socket.getOutputStream().apply {
                            write("HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n".toByteArray())
                            flush()
                        }
                    }
                } catch (error: Throwable) {
                    received.completeExceptionally(error)
                } finally {
                    server.close()
                }
            }
        try {
            val progress = mutableListOf<Long>()
            JavaNetHttpTransport().execute(
                HttpRequest(
                    method = HTTPMethod.PUT,
                    url = "http://127.0.0.1:${server.localPort}/upload",
                    bodyBytes = bytes,
                    contentType = "image/jpeg",
                    onBytesWritten = progress::add,
                ),
            )
            serverThread.join(5_000)
            check(!serverThread.isAlive) { "本地 HTTP 服务线程未结束" }
            return received.get(5, TimeUnit.SECONDS) to progress.toList()
        } finally {
            server.close()
            serverThread.join(5_000)
        }
    }

    private fun readHttpHeaders(input: java.io.InputStream): String {
        val output = ByteArrayOutputStream()
        var matched = 0
        while (true) {
            val value = input.read()
            if (value < 0) throw SocketTimeoutException("HTTP headers ended before terminator")
            output.write(value)
            matched =
                when {
                    matched == 0 && value == '\r'.code -> 1
                    matched == 1 && value == '\n'.code -> 2
                    matched == 2 && value == '\r'.code -> 3
                    matched == 3 && value == '\n'.code -> 4
                    else -> 0
                }
            if (matched == 4) return output.toString(Charsets.ISO_8859_1.name())
        }
    }

    @Test
    fun apiClient_non2xxResponse_writesReturnLogLine() =
        runTest {
            val crashLog = newCrashLog()
            val client =
                APIClient(
                    RedCodeEnvironment.localEmulator(),
                    RecordingTransport(HttpResponse(401, """{"message":"账号或密码错误"}""")),
                    crashLog = crashLog,
                )

            runCatching { client.get<TestResponse>(APIEndpoint(HTTPMethod.GET, "/auth/me")) }

            val lines = crashLog.buffer.snapshot()
            assertTrue(
                "应有返回日志行: $lines",
                lines.any { it.startsWith("[Net]") && it.contains("返回 401") && it.contains("/auth/me") },
            )
        }

    @Test
    fun apiClient_parseFailure_writesNetLogLine() =
        runTest {
            val crashLog = newCrashLog()
            val client =
                APIClient(
                    RedCodeEnvironment.localEmulator(),
                    RecordingTransport(HttpResponse(200, """{"unexpected":true}""")),
                    crashLog = crashLog,
                )

            runCatching { client.get<TestResponse>(APIEndpoint(HTTPMethod.GET, "/auth/me")) }

            val lines = crashLog.buffer.snapshot()
            assertTrue(
                "应有解析失败日志行: $lines",
                lines.any { it.startsWith("[Net]") && it.contains("响应解析失败") },
            )
        }

    @Serializable
    private data class TestResponse(val value: String)
}
