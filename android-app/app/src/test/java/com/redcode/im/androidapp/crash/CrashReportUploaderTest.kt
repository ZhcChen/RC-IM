package com.redcode.im.androidapp.crash

import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import java.io.File
import java.io.IOException
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.decodeFromString
import kotlinx.serialization.encodeToString
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class CrashReportUploaderTest {
    @get:Rule
    val temporaryFolder = TemporaryFolder()

    private val endpointUrl = "http://test.local/api/client/crash-report"

    private class FakeCrashTransport(
        var response: HttpResponse = HttpResponse(200, """{"ok":true}"""),
        var error: Throwable? = null,
    ) : HttpTransport {
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            error?.let { throw it }
            return response
        }
    }

    private fun newUploader(
        dir: File,
        transport: FakeCrashTransport,
    ): CrashReportUploader =
        CrashReportUploader(
            crashPendingDirectory = dir,
            dataSource = RemoteCrashReportDataSource(transport = transport, endpointUrl = endpointUrl),
        )

    private fun writeCrashFile(dir: File, name: String, record: CrashRecord): File {
        val file = File(dir, name)
        file.writeText(CrashReportJson.json.encodeToString(record), Charsets.UTF_8)
        return file
    }

    private fun sampleRecord(): CrashRecord =
        CrashRecord(
            occurred_at = "2026-08-17T01:02:03.456Z",
            app_version = "2.0.15 (16)",
            device_model = "Xiaomi Mi MIX 2S",
            android_sdk = 33,
            thread_name = "main",
            exception_class = "RuntimeException",
            exception_message = "boom",
            stack = "java.lang.RuntimeException: boom\n\tat com.example.Main.main(Main.kt:1)",
            log_lines = "line-1\nline-2",
            current_page = "chat:room-1",
            media_message_key = "messages/r1/att-42",
        )

    @Test
    fun uploadSuccess_deletesFileAndPostsCorrectEndpoint() =
        runTest {
            val dir = temporaryFolder.newFolder("pending")
            val transport = FakeCrashTransport(response = HttpResponse(200, """{"ok":true}"""))
            val file = writeCrashFile(dir, "20260817-010203-004-abcdef01.json", sampleRecord())
            val uploader = newUploader(dir, transport)

            uploader.uploadPending()

            assertFalse(file.exists())
            assertEquals(1, transport.requests.size)
            val request = transport.requests.single()
            assertEquals(HTTPMethod.POST, request.method)
            assertEquals(endpointUrl, request.url)
            assertEquals("application/json", request.headers["Content-Type"])
        }

    @Test
    fun upload_sendsCrashRecordJsonBody() =
        runTest {
            val dir = temporaryFolder.newFolder("pending")
            val transport = FakeCrashTransport(response = HttpResponse(200, "ok"))
            writeCrashFile(dir, "a.json", sampleRecord())
            val uploader = newUploader(dir, transport)

            uploader.uploadPending()

            val body = transport.requests.single().body!!
            val sent = CrashReportJson.json.decodeFromString<CrashRecord>(body)
            assertEquals("2.0.15 (16)", sent.app_version)
            assertEquals("RuntimeException", sent.exception_class)
            assertEquals("messages/r1/att-42", sent.media_message_key)
        }

    @Test
    fun networkFailure_keepsFile() =
        runTest {
            val dir = temporaryFolder.newFolder("pending")
            val transport = FakeCrashTransport(error = IOException("connection refused"))
            val file = writeCrashFile(dir, "a.json", sampleRecord())
            val uploader = newUploader(dir, transport)

            uploader.uploadPending()

            assertTrue(file.exists())
        }

    @Test
    fun http4xx_keepsFile() =
        runTest {
            val dir = temporaryFolder.newFolder("pending")
            val transport = FakeCrashTransport(response = HttpResponse(400, "bad request"))
            val file = writeCrashFile(dir, "a.json", sampleRecord())
            val uploader = newUploader(dir, transport)

            uploader.uploadPending()

            assertTrue(file.exists())
        }

    @Test
    fun http5xx_keepsFile() =
        runTest {
            val dir = temporaryFolder.newFolder("pending")
            val transport = FakeCrashTransport(response = HttpResponse(500, "server error"))
            val file = writeCrashFile(dir, "a.json", sampleRecord())
            val uploader = newUploader(dir, transport)

            uploader.uploadPending()

            assertTrue(file.exists())
        }

    @Test
    fun invalidJson_deletesFileWithoutUploading() =
        runTest {
            val dir = temporaryFolder.newFolder("pending")
            val transport = FakeCrashTransport()
            val file = File(dir, "broken.json").apply { writeText("not-json{", Charsets.UTF_8) }
            val uploader = newUploader(dir, transport)

            uploader.uploadPending()

            assertFalse(file.exists())
            assertTrue(transport.requests.isEmpty())
        }

    @Test
    fun over20Files_evictsOldestByMtime() =
        runTest {
            val dir = temporaryFolder.newFolder("pending")
            val transport = FakeCrashTransport(response = HttpResponse(500, "boom"))
            val base = 1_700_000_000_000L
            val files =
                (0 until 25).map { index ->
                    writeCrashFile(dir, "crash-%02d.json".format(index), sampleRecord()).apply {
                        setLastModified(base + index * 1000L)
                    }
                }
            val uploader = newUploader(dir, transport)

            uploader.uploadPending()

            val remaining = dir.listFiles().orEmpty().filter { it.name.endsWith(".json") }
            assertEquals(20, remaining.size)
            files.take(5).forEach { assertFalse("最旧文件应被淘汰: ${it.name}", it.exists()) }
            files.drop(5).forEach { assertTrue("较新文件应保留: ${it.name}", it.exists()) }
        }

    @Test
    fun upload_redactsBearerTokenAndTokenQueryParamFromLogLines() =
        runTest {
            val dir = temporaryFolder.newFolder("pending")
            val transport = FakeCrashTransport(response = HttpResponse(200, "ok"))
            val record =
                sampleRecord().copy(
                    log_lines =
                        "Authorization: Bearer eyJsecret123\n" +
                            "GET /api/x?token=abc123&page=1\n" +
                            "GET /api/y?access_token=def456\n" +
                            "normal line",
                )
            writeCrashFile(dir, "a.json", record)
            val uploader = newUploader(dir, transport)

            uploader.uploadPending()

            val body = transport.requests.single().body!!
            val sent = CrashReportJson.json.decodeFromString<CrashRecord>(body)
            val lines = sent.log_lines!!
            assertTrue("应保留 Bearer 前缀并脱敏: $lines", lines.contains("Bearer [redacted]"))
            assertTrue("应脱敏 token= 值: $lines", lines.contains("token=[redacted]"))
            assertTrue("应脱敏 access_token= 值: $lines", lines.contains("access_token=[redacted]"))
            assertFalse(lines.contains("eyJsecret123"))
            assertFalse(lines.contains("abc123"))
            assertFalse(lines.contains("def456"))
            assertTrue(lines.contains("normal line"))
        }

    @Test
    fun redactText_stripsCredentials() {
        val redacted =
            CrashReportUploader.redactText(
                "Authorization: Bearer abc123def456 https://api.example.com/x?token=secret999&page=1",
            )!!
        assertTrue(redacted.contains("Bearer [redacted]"))
        assertTrue(redacted.contains("token=[redacted]"))
        assertFalse(redacted.contains("abc123def456"))
        assertFalse(redacted.contains("secret999"))
    }

    @Test
    fun redactText_redactsAmzSignedUrlQueryParams() {
        val redacted =
            CrashReportUploader.redactText(
                "GET https://bucket.s3.example.com/file.bin?" +
                    "X-Amz-Algorithm=AWS4-HMAC-SHA256&X-Amz-Credential=AKIA123%2F20260817" +
                    "&X-Amz-Date=20260817T010203Z&X-Amz-Expires=3600" +
                    "&X-Amz-Security-Token=super-secret-token&X-Amz-Signature=deadbeef123456&page=1",
            )!!
        assertTrue("应脱敏 X-Amz-Algorithm: $redacted", redacted.contains("X-Amz-Algorithm=[redacted]"))
        assertTrue("应脱敏 X-Amz-Credential: $redacted", redacted.contains("X-Amz-Credential=[redacted]"))
        assertTrue("应脱敏 X-Amz-Date: $redacted", redacted.contains("X-Amz-Date=[redacted]"))
        assertTrue("应脱敏 X-Amz-Expires: $redacted", redacted.contains("X-Amz-Expires=[redacted]"))
        assertTrue("应脱敏 X-Amz-Security-Token: $redacted", redacted.contains("X-Amz-Security-Token=[redacted]"))
        assertTrue("应脱敏 X-Amz-Signature: $redacted", redacted.contains("X-Amz-Signature=[redacted]"))
        assertFalse(redacted.contains("AKIA123"))
        assertFalse(redacted.contains("super-secret-token"))
        assertFalse(redacted.contains("deadbeef123456"))
        assertTrue("普通参数应保留: $redacted", redacted.contains("page=1"))
    }

    @Test
    fun redactText_redactsBasicAuthHeaderValue() {
        val redacted =
            CrashReportUploader.redactText(
                "Authorization: Basic dXNlcjpwYXNzMTIz\nGET /api/x",
            )!!
        assertTrue("应脱敏 Basic 值: $redacted", redacted.contains("Basic [redacted]"))
        assertFalse(redacted.contains("dXNlcjpwYXNzMTIz"))
    }

    @Test
    fun redactText_redactsApiKeyAndOtherCredentialQueryParams() {
        val redacted =
            CrashReportUploader.redactText(
                "GET https://api.example.com/v1/search?api_key=sk-abc123&q=hello\n" +
                    "GET https://api.example.com/v2?apikey=zzz&signature=sig1&secret=sec2&password=pw3",
            )!!
        assertTrue("应脱敏 api_key: $redacted", redacted.contains("api_key=[redacted]"))
        assertTrue("应脱敏 apikey: $redacted", redacted.contains("apikey=[redacted]"))
        assertTrue("应脱敏 signature: $redacted", redacted.contains("signature=[redacted]"))
        assertTrue("应脱敏 secret: $redacted", redacted.contains("secret=[redacted]"))
        assertTrue("应脱敏 password: $redacted", redacted.contains("password=[redacted]"))
        assertFalse(redacted.contains("sk-abc123"))
        assertFalse(redacted.contains("zzz"))
        assertFalse(redacted.contains("sig1"))
        assertFalse(redacted.contains("sec2"))
        assertFalse(redacted.contains("pw3"))
        assertTrue("非凭证参数应保留: $redacted", redacted.contains("q=hello"))
    }

    @Test
    fun upload_redactsCredentialInsideStackAndExceptionMessage() =
        runTest {
            val dir = temporaryFolder.newFolder("pending")
            val transport = FakeCrashTransport(response = HttpResponse(200, "ok"))
            val record =
                sampleRecord().copy(
                    stack =
                        "java.lang.RuntimeException: boom\n" +
                            "\tat com.example.Uploader.upload(Uploader.kt:12)\n" +
                            "\tCaused by: java.io.IOException: HTTP GET https://bucket.s3.example.com/f.bin?X-Amz-Signature=secretSig123 failed\n" +
                            "Authorization: Basic dXNlcjpwYXNzMTIz",
                    exception_message = "upload failed: https://api.example.com/upload?token=leakToken456",
                )
            writeCrashFile(dir, "a.json", record)
            val uploader = newUploader(dir, transport)

            uploader.uploadPending()

            val body = transport.requests.single().body!!
            val sent = CrashReportJson.json.decodeFromString<CrashRecord>(body)
            assertTrue("堆栈应脱敏 X-Amz-Signature", sent.stack!!.contains("X-Amz-Signature=[redacted]"))
            assertFalse("堆栈不应含 X-Amz 签名值", sent.stack!!.contains("secretSig123"))
            assertTrue("堆栈应脱敏 Basic", sent.stack!!.contains("Basic [redacted]"))
            assertFalse("堆栈不应含 Basic base64", sent.stack!!.contains("dXNlcjpwYXNzMTIz"))
            assertTrue("异常消息应脱敏 token=", sent.exception_message!!.contains("token=[redacted]"))
            assertFalse("异常消息不应含 token 值", sent.exception_message!!.contains("leakToken456"))
        }

    @Test
    fun readFailure_keepsFileForNextLaunchRetry() =
        runTest {
            val dir = temporaryFolder.newFolder("pending")
            val transport = FakeCrashTransport(response = HttpResponse(200, "ok"))
            val file = writeCrashFile(dir, "a.json", sampleRecord())
            val uploader =
                CrashReportUploader(
                    crashPendingDirectory = dir,
                    dataSource = RemoteCrashReportDataSource(transport = transport, endpointUrl = endpointUrl),
                    fileReader = { f ->
                        if (f == file) throw IOException("模拟瞬态读失败") else f.readText(Charsets.UTF_8)
                    },
                )

            uploader.uploadPending()

            assertTrue("瞬态读失败不应删除文件", file.exists())
            assertTrue("瞬态读失败不应发起上传", transport.requests.isEmpty())
        }
}
