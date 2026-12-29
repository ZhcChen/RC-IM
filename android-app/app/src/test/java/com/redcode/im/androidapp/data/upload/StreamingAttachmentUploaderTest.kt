package com.redcode.im.androidapp.data.upload

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.chat.HttpChatRemoteDataSource
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import java.io.File
import java.nio.file.Files
import java.util.concurrent.CopyOnWriteArrayList
import kotlinx.coroutines.test.runTest
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

/** 以脚本化传输层模拟后端 + 对象存储，覆盖真实的 HTTP 数据源（JSON 契约、ETag 响应头、文件区间请求体）。 */
class ScriptedUploadTransport : HttpTransport {
    val requests = CopyOnWriteArrayList<HttpRequest>()

    override suspend fun execute(request: HttpRequest): HttpResponse {
        requests += request
        val url = request.url
        return when {
            url.startsWith("https://cos.example/") -> {
                request.onBytesWritten?.invoke(request.bodyFileLength.coerceAtLeast(0L))
                val part = url.substringAfter("partNumber=", "0")
                HttpResponse(200, "", headers = mapOf("etag" to "\"etag-$part\""))
            }
            url.endsWith("/attachments/signature") ->
                json("""{"success":true,"key":"messages/r/files_1/a.bin","signature":{"url":"https://cos.example/put","method":"PUT","headers":{"x-test":"1"},"key":"messages/r/files_1/a.bin"}}""")
            url.endsWith("/attachments/multipart/initiate") -> {
                val size = Regex("\"file_size\":(\\d+)").find(request.body.orEmpty())!!.groupValues[1].toLong()
                val parts = (size + 8388608L - 1) / 8388608L
                json("""{"success":true,"key":"messages/r/files_1/big.bin","session_id":"sess-9","part_size":8388608,"total_parts":$parts}""")
            }
            url.endsWith("/parts/signature") -> {
                val n = Regex("\"part_number\":(\\d+)").find(request.body.orEmpty())!!.groupValues[1]
                json("""{"success":true,"signature":{"url":"https://cos.example/part?partNumber=$n","method":"PUT","headers":{},"key":"k"}}""")
            }
            url.endsWith("/parts/commit") -> json("""{"success":true,"message":"ok"}""")
            url.endsWith("/attachments/commit") -> json("""{"success":true,"message":"committed"}""")
            request.method.name == "POST" && url.endsWith("/rooms/room-1/messages") ->
                json("""{"message":{"id":"m-1","room_id":"room-1","sender_id":"user-me","sender_nickname":"Me","content":"","status":"sent","created_at":"2026-11-07T00:00:00Z","parts":[{"position":0,"part_type":"file","attachment":{"key":"messages/r/files_1/big.bin","name":"a.zip","mime":"application/zip","size":1}}]}}""")
            request.method.name == "GET" && url.contains("/rooms/room-1/messages") -> json("[]")
            request.method.name == "GET" && url.endsWith("/chats") -> json("[]")
            url.endsWith("/complete") -> json("""{"success":true,"message":"ok"}""")
            url.endsWith("/abort") -> json("""{"success":true,"message":"ok"}""")
            url.contains("/uploads/multipart/sessions/") -> json("""{"success":true,"session":{"session_id":"sess-9","object_key":"messages/r/files_1/big.bin","part_size":8388608,"total_parts":2,"status":0,"uploaded_parts":{"1":"\"etag-1\""}}}""")
            else -> HttpResponse(404, """{"message":"not found: ${request.method} $url"}""")
        }
    }

    private fun json(body: String) = HttpResponse(200, body)
}

class StreamingAttachmentUploaderTest {
    private val mib = 1024L * 1024L
    private lateinit var dir: File
    private lateinit var transport: ScriptedUploadTransport
    private lateinit var uploader: StreamingAttachmentUploader

    @Before
    fun setUp() {
        dir = Files.createTempDirectory("uploader").toFile()
        transport = ScriptedUploadTransport()
        val source = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))
        uploader =
            StreamingAttachmentUploader(
                chat = source,
                multipart = source,
                engine = MultipartUploadEngine(source, backoff = {}, throttleIntervalMs = 0L),
                backoff = {},
                throttleIntervalMs = 0L,
            )
    }

    @After
    fun tearDown() {
        dir.deleteRecursively()
    }

    private suspend fun upload(size: Long, progress: MutableList<Pair<Long, Long>> = mutableListOf()): String {
        val file = createPatternFile(dir, "f-$size.bin", size)
        return uploader.upload("r", "tok", "file", "a.zip", "application/zip", file) { s, t -> progress += s to t }
    }

    @Test
    fun smallFileUsesSingleStreamedPutWithProgress() = runTest {
        val progress = mutableListOf<Pair<Long, Long>>()
        val key = upload(3 * mib, progress)

        assertEquals("messages/r/files_1/a.bin", key)
        val puts = transport.requests.filter { it.url.startsWith("https://cos.example/") }
        assertEquals(1, puts.size)
        val put = puts.single()
        assertNotNull("请求体是文件区间而不是内存字节", put.bodyFile)
        assertEquals(null, put.bodyBytes)
        assertEquals(0L, put.bodyFileOffset)
        assertEquals(3 * mib, put.bodyFileLength)
        assertEquals("1", put.headers["x-test"])
        assertTrue(transport.requests.none { it.url.contains("multipart") })
        assertEquals(3 * mib to 3 * mib, progress.last())
    }

    @Test
    fun exactlyAtThresholdStaysSinglePutAndOneByteMoreGoesMultipart() = runTest {
        upload(8 * mib)
        assertTrue(transport.requests.none { it.url.contains("multipart") })

        transport.requests.clear()
        val key = upload(8 * mib + 1)
        assertEquals("messages/r/files_1/big.bin", key)
        val initiate = transport.requests.single { it.url.endsWith("/multipart/initiate") }
        assertTrue(initiate.body!!.contains("\"file_size\":${8 * mib + 1}"))
        assertTrue(initiate.body!!.contains("\"part_type\":\"file\""))
        val partPuts = transport.requests.filter { it.url.startsWith("https://cos.example/part") }
        assertEquals(2, partPuts.size)
        // 区间：[0, 8MiB) 与 [8MiB, 8MiB+1)；每片 <= part_size
        assertEquals(setOf(0L to 8 * mib, 8 * mib to 1L), partPuts.map { it.bodyFileOffset to it.bodyFileLength }.toSet())
        val complete = transport.requests.single { it.url.endsWith("/complete") }
        assertTrue(complete.body!!.contains("\"part_number\":1") && complete.body!!.contains("\"part_number\":2"))
        assertTrue(complete.body!!.contains("etag-1") && complete.body!!.contains("etag-2"))
        // 每个分片 PUT 之后各自 commit，并且 commit 在 complete 之前
        val commitIdx = transport.requests.indexOfLast { it.url.endsWith("/parts/commit") }
        assertTrue(commitIdx < transport.requests.indexOf(complete))
    }

    @Test
    fun resumeReadsServerSessionViaGetAndSkipsUploadedPart() = runTest {
        val file = createPatternFile(dir, "resume.bin", 8 * mib + 5)
        val store = MemoryResumeStore(UploadResumeState("sess-9", "messages/r/files_1/big.bin", 8 * mib, 2, file.length(), file.lastModified()))
        val source = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))
        val engine = MultipartUploadEngine(source, backoff = {}, throttleIntervalMs = 0L)

        val key = engine.upload(MultipartUploadRequest("r", "file", "resume.bin", "application/zip", file, "t"), store)

        assertEquals("messages/r/files_1/big.bin", key)
        assertTrue(transport.requests.any { it.method.name == "GET" && it.url.endsWith("/uploads/multipart/sessions/sess-9") })
        assertTrue(transport.requests.none { it.url.endsWith("/multipart/initiate") })
        val partPuts = transport.requests.filter { it.url.startsWith("https://cos.example/part") }
        assertEquals("只补传第 2 片", listOf(2), partPuts.map { it.url.substringAfter("partNumber=").toInt() })
    }
}
