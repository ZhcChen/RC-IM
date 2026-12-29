package com.redcode.im.androidapp.data.upload

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.chat.HttpChatRemoteDataSource
import com.redcode.im.androidapp.data.chat.PendingAcceptanceResult
import com.redcode.im.androidapp.data.chat.RemoteChatRepository
import com.redcode.im.androidapp.data.uploads.UploadPolicy
import com.redcode.im.androidapp.e2ee.AttachmentMessageRouter
import com.redcode.im.androidapp.e2ee.E2eeAttachmentPart
import com.redcode.im.androidapp.e2ee.E2eePreparedAttachment
import com.redcode.im.androidapp.network.APIClient
import java.io.File
import java.io.RandomAccessFile
import java.nio.file.Files
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.runTest
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

class StreamingRepositoryUploadTest {
    private val mib = 1024L * 1024L
    private lateinit var dir: File
    private lateinit var transport: ScriptedUploadTransport
    private lateinit var hub: UploadProgressHub

    @Before
    fun setUp() {
        dir = Files.createTempDirectory("repo-upload").toFile()
        transport = ScriptedUploadTransport()
        hub = UploadProgressHub()
    }

    @After
    fun tearDown() {
        dir.deleteRecursively()
    }

    private fun repository(router: AttachmentMessageRouter? = null): RemoteChatRepository {
        val source = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))
        return RemoteChatRepository(
            remoteDataSource = source,
            session = MutableStateFlow(AuthSession(AuthUser("user-me", "me", "Me"), TokenPair("access", "refresh"))),
            attachmentRouter = router,
            streamingUploader =
                StreamingAttachmentUploader(
                    chat = source,
                    multipart = source,
                    engine = MultipartUploadEngine(source, backoff = {}, throttleIntervalMs = 0L),
                    backoff = {},
                    throttleIntervalMs = 0L,
                ),
            uploadProgressHub = hub,
        )
    }

    private suspend fun send(repo: RemoteChatRepository, payload: AttachmentUploadPayload, order: MutableList<String> = mutableListOf()) =
        repo.uploadAndSendAttachmentWithAcceptance(
            roomId = "room-1",
            senderId = "user-me",
            senderName = "Me",
            file = payload,
            type = MessagePartType.File,
            text = null,
            quotedMessageId = null,
            onProgress = { _, _ -> },
            onPendingAcceptance = { if (it is PendingAcceptanceResult.Accepted) order += "accepted" },
        )

    @Test
    fun fileBackedPayloadUploadsViaMultipartWithoutEverHoldingBytes() = runTest {
        val file = createPatternFile(dir, "a.zip", 20 * mib)
        val payload = AttachmentUploadPayload(fileName = "a.zip", mime = "application/zip", localPath = file.absolutePath, sourceFile = file)
        assertEquals(0, payload.bytes.size)
        assertEquals(20 * mib, payload.size)
        val seen = mutableListOf<Long>()
        val collector = hub.all
        val order = mutableListOf<String>()

        val sent = send(repository(), payload, order)

        assertEquals("m-1", sent.id)
        assertEquals(listOf("accepted"), order)
        val puts = transport.requests.filter { it.url.startsWith("https://cos.example/") }
        assertEquals(3, puts.size)
        assertTrue(puts.all { it.bodyBytes == null && it.bodyFile == file && it.bodyFileLength <= 8 * mib })
        assertEquals(20 * mib, puts.sumOf { it.bodyFileLength })
        // 分片会话 complete 之后才提交 attachments/commit，且带真实大小
        val completeIdx = transport.requests.indexOfFirst { it.url.endsWith("/complete") }
        val commit = transport.requests.single { it.url.endsWith("/attachments/commit") }
        assertTrue(transport.requests.indexOf(commit) > completeIdx)
        assertTrue(commit.body!!.contains("\"file_size\":${20 * mib}"))
        // 发送完成后进度项被清理，不残留
        assertNull(collector.value["m-1"])
        assertTrue(collector.value.isEmpty())
        assertTrue(seen.isEmpty())
    }

    @Test
    fun hubReportsPerMessageProgressWhileUploading() = runTest {
        val file = createPatternFile(dir, "b.zip", 20 * mib)
        val payload = AttachmentUploadPayload(fileName = "b.zip", mime = "application/zip", localPath = file.absolutePath, sourceFile = file)
        val observed = mutableListOf<UploadProgress>()
        val wrapped = object : com.redcode.im.androidapp.network.HttpTransport {
            override suspend fun execute(request: com.redcode.im.androidapp.network.HttpRequest): com.redcode.im.androidapp.network.HttpResponse {
                hub.all.value.values.forEach { observed += it }
                return transport.execute(request)
            }
        }
        val source = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), wrapped))
        val repo =
            RemoteChatRepository(
                remoteDataSource = source,
                session = MutableStateFlow(AuthSession(AuthUser("user-me", "me", "Me"), TokenPair("access", "refresh"))),
                streamingUploader = StreamingAttachmentUploader(source, source, MultipartUploadEngine(source, backoff = {}, throttleIntervalMs = 0L), backoff = {}, throttleIntervalMs = 0L),
                uploadProgressHub = hub,
            )

        send(repo, payload)

        assertTrue(observed.isNotEmpty())
        assertTrue(observed.all { it.totalBytes == 20 * mib })
        assertTrue(observed.map { it.sentBytes }.zipWithNext().all { (a, b) -> b >= a })
        assertTrue("some intermediate progress observed", observed.any { it.sentBytes in 1 until 20 * mib })
    }

    @Test
    fun e2eeAttachmentOverLimitFailsWithExplicitMessageAndNeverReadsOrUploads() = runTest {
        val file = File(dir, "huge.zip")
        RandomAccessFile(file, "rw").use { it.setLength(UploadPolicy.MAX_E2EE_ATTACHMENT_BYTES + 1) }
        val payload = AttachmentUploadPayload(fileName = "huge.zip", mime = "application/zip", localPath = file.absolutePath, sourceFile = file)

        val failure = runCatching { send(repository(FakeE2eeRouter()), payload) }.exceptionOrNull()

        assertNotNull(failure)
        assertTrue(failure is IllegalArgumentException)
        assertTrue(failure!!.message!!.contains("100"))
        assertTrue("不得向对象存储发送任何内容", transport.requests.none { it.url.startsWith("https://cos.example/") })
    }

    @Test
    fun e2eeSmallFileStillEncryptsWholeInMemoryAndUploadsCiphertext() = runTest {
        val file = createPatternFile(dir, "small.bin", 200_000)
        val router = FakeE2eeRouter()
        val payload = AttachmentUploadPayload(fileName = "small.bin", mime = "application/zip", localPath = file.absolutePath, sourceFile = file)

        send(repository(router), payload)

        assertEquals(file.readBytes().toList(), router.lastPlaintext!!.toList())
        val put = transport.requests.single { it.url.startsWith("https://cos.example/") }
        assertEquals(router.ciphertext.toList(), put.bodyBytes!!.toList())
        assertNull(put.bodyFile)
        assertTrue(transport.requests.none { it.url.contains("multipart") })
    }

    @Test
    fun plaintextSmallFileUsesStreamedSinglePut() = runTest {
        val file = createPatternFile(dir, "tiny.bin", 300_000)
        val payload = AttachmentUploadPayload(fileName = "tiny.bin", mime = "application/zip", localPath = file.absolutePath, sourceFile = file)

        send(repository(), payload)

        val put = transport.requests.single { it.url.startsWith("https://cos.example/") }
        assertEquals(file, put.bodyFile)
        assertNull(put.bodyBytes)
    }

    private class FakeE2eeRouter : AttachmentMessageRouter {
        val ciphertext = ByteArray(1234) { it.toByte() }
        var lastPlaintext: ByteArray? = null

        override fun encryptsUploads(): Boolean = true

        override suspend fun prepareUpload(roomId: String, objectKey: String, name: String, mimeType: String, size: Long, partPosition: Int, plaintext: ByteArray): E2eePreparedAttachment? {
            lastPlaintext = plaintext
            return E2eePreparedAttachment(ciphertext, E2eeAttachmentPart("00000000-0000-4000-8000-000000000001", objectKey, name, mimeType, size, partPosition, ByteArray(12), ByteArray(32)))
        }

        override suspend fun send(roomId: String, peerUserId: String?, parts: List<E2eeAttachmentPart>, text: String?, retry: Boolean, quotedMessageId: String?, retryObjectKeys: List<String>): String? = "enc-1"

        override suspend fun decryptDownload(roomId: String, messageId: String, objectKey: String, ciphertext: ByteArray): ByteArray? = null
    }
}
