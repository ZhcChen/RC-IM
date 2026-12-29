package com.redcode.im.androidapp.live

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.crash.CrashLog
import com.redcode.im.androidapp.crash.InMemoryLogBuffer
import com.redcode.im.androidapp.data.auth.HttpAuthRemoteDataSource
import com.redcode.im.androidapp.data.chat.DirectUploadSignature
import com.redcode.im.androidapp.data.chat.HttpChatRemoteDataSource
import com.redcode.im.androidapp.data.upload.MemoryResumeStore
import com.redcode.im.androidapp.data.upload.MultipartPlan
import com.redcode.im.androidapp.data.upload.MultipartSessionState
import com.redcode.im.androidapp.data.upload.MultipartUploadEngine
import com.redcode.im.androidapp.data.upload.MultipartUploadRemote
import com.redcode.im.androidapp.data.upload.MultipartUploadRequest
import com.redcode.im.androidapp.data.upload.StreamingAttachmentUploader
import com.redcode.im.androidapp.data.upload.createPatternFile
import com.redcode.im.androidapp.data.uploads.HttpUploadPolicyRemoteDataSource
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.JavaNetHttpTransport
import com.redcode.im.androidapp.network.NetworkDiagnostics
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.nio.file.Files
import java.security.MessageDigest
import java.util.concurrent.atomic.AtomicInteger
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test

/**
 * 生产环境2 真实后端 + 真实 COS 的上传端到端验收（默认跳过）。
 *
 * 启用：RED_CODE_ANDROID_PROD2_UPLOAD_E2E=1，账号文件 ANDROID_E2E_ACCOUNT_FILE（一行：用户名 密码，不入仓库），
 * API 基址 ANDROID_E2E_API_BASE_URL（默认 https://redcode-im-api.imchatly.com）。
 * 用例会把文件作为 file 类型发送到测试账号的 Grupo QA/Favoritos 后立刻撤回，并回读 COS 对象校验 SHA-256。
 */
class AndroidUploadProd2E2eTest {
    private val mib = 1024L * 1024L

    private class ConcurrencyProbe(private val inner: MultipartUploadRemote) : MultipartUploadRemote by inner {
        private val inflight = AtomicInteger()
        @Volatile var peak = 0
        val parts = AtomicInteger()
        val completed = AtomicInteger()
        @Volatile var failFromPart: Int? = null
        val putParts = java.util.Collections.synchronizedList(mutableListOf<Int>())
        @Volatile var initiateCalls = 0

        override suspend fun initiateMultipart(roomId: String, partType: String, filename: String?, contentType: String?, fileSize: Long, token: String): MultipartPlan {
            initiateCalls++
            return inner.initiateMultipart(roomId, partType, filename, contentType, fileSize, token)
        }

        override suspend fun putFileRange(signature: DirectUploadSignature, file: File, offset: Long, length: Long, contentType: String?, onProgress: (Long) -> Unit): String? {
            val partNumber = Regex("partNumber=(\\d+)").find(signature.url)?.groupValues?.get(1)?.toInt() ?: 0
            if (failFromPart != null && partNumber >= failFromPart!!) {
                // 模拟进程在前几片完成并登记之后被杀：等前面的分片完成后再失败。
                while (completed.get() < failFromPart!! - 1) kotlinx.coroutines.delay(50)
                throw IllegalStateException("simulated process death at part $partNumber")
            }
            val now = inflight.incrementAndGet()
            peak = maxOf(peak, now)
            parts.incrementAndGet()
            putParts += partNumber
            try {
                return inner.putFileRange(signature, file, offset, length, contentType, onProgress).also { completed.incrementAndGet() }
            } finally {
                inflight.decrementAndGet()
            }
        }
    }

    @Test
    fun uploadFiveThirtyAndHundredMbToRealCosAndRecall() {
        assumeTrue("Set RED_CODE_ANDROID_PROD2_UPLOAD_E2E=1 to run against production-2", System.getenv("RED_CODE_ANDROID_PROD2_UPLOAD_E2E") == "1")
        val accountFile = File(System.getenv("ANDROID_E2E_ACCOUNT_FILE") ?: "/tmp/and-test-account")
        val (username, password) = accountFile.readText().trim().split(Regex("\\s+"), limit = 2)
        val base = System.getenv("ANDROID_E2E_API_BASE_URL") ?: "https://redcode-im-api.imchatly.com"
        val env = RedCodeEnvironment(base, base.replaceFirst("http", "ws") + "/ws")
        val transport = JavaNetHttpTransport(crashLog = CrashLog(buffer = InMemoryLogBuffer(), logcatWriter = { _, _ -> }), diagnostics = NetworkDiagnostics())
        val api = APIClient(env, transport)
        val dir = Files.createTempDirectory("prod2-upload-e2e").toFile()
        try {
            runBlocking {
                val session = HttpAuthRemoteDataSource(api).login(username, password).toDomain()
                val token = session.tokens.accessToken
                val policy = HttpUploadPolicyRemoteDataSource(api) { token }.getUploadPolicy()
                println("E2E policy: version=${policy.version} fileMaxMb=${policy.maxSizeMbByPartType["file"]} videoMaxMb=${policy.maxSizeMbByPartType["video"]} totalMaxMb=${policy.maxTotalSizeMb}")
                val chat = HttpChatRemoteDataSource(api)
                val chats = chat.fetchChats(token)
                println("E2E chats: " + chats.joinToString { "${it.name ?: "?"}(${it.roomType ?: "?"})" })
                val target =
                    chats.firstOrNull { it.name.equals("Grupo QA", ignoreCase = true) }
                        ?: chats.firstOrNull { it.name?.contains("Favorit", ignoreCase = true) == true }
                        ?: chats.firstOrNull { it.roomType == "favorite" }
                        ?: error("no Grupo QA / Favoritos room for the test account")
                val roomId = target.roomId
                println("E2E target room: ${target.name} (${target.roomType})")

                val probe = ConcurrencyProbe(chat)
                val uploader = StreamingAttachmentUploader(chat = chat, multipart = probe, engine = MultipartUploadEngine(probe))

                for (sizeMb in listOf(5L, 30L, 100L)) {
                    val limitMb = policy.maxSizeMbByPartType["file"] ?: 0
                    if (sizeMb > limitMb) {
                        println("E2E ${sizeMb}MB skipped: server file limit is ${limitMb}MB")
                        continue
                    }
                    val size = sizeMb * mib
                    val file = createPatternFile(dir, "e2e-${sizeMb}mb.zip", size)
                    val localSha = sha256(file)
                    val progress = java.util.Collections.synchronizedList(mutableListOf<Long>())
                    probe.parts.set(0)
                    probe.putParts.clear()
                    val t0 = System.nanoTime()
                    val key = uploader.upload(roomId, token, "file", file.name, "application/zip", file) { sent, _ -> progress += sent }
                    val uploadSec = (System.nanoTime() - t0) / 1e9
                    val commit = chat.commitAttachmentUpload(roomId, key, size, token)
                    assertTrue("commit: ${commit.message}", commit.success)
                    val totalSec = (System.nanoTime() - t0) / 1e9
                    println(
                        "E2E ${sizeMb}MB upload: ${"%.2f".format(uploadSec)}s (+commit ${"%.2f".format(totalSec)}s) = ${"%.2f".format(sizeMb / uploadSec)} MB/s, " +
                            "parts=${probe.putParts.size} peakConcurrency=${probe.peak} progressEvents=${progress.size} monotonic=${progress.zipWithNext().all { (a, b) -> b >= a }} last=${progress.lastOrNull()}",
                    )
                    assertTrue(progress.zipWithNext().all { (a, b) -> b >= a })
                    assertEquals(size, progress.last())
                    if (sizeMb > 8) assertTrue("expected multipart concurrency >1", probe.peak > 1)

                    // 发送到房间并立刻撤回，同时用下载链接回读 COS 对象校验完整性。
                    val sent =
                        chat.sendRichMessage(
                            roomId = roomId,
                            content = null,
                            parts = listOf(MessagePart(0, MessagePartType.File, attachment = MessageAttachment(key = key, name = file.name, mime = "application/zip", size = size))),
                            token = token,
                        )
                    try {
                        val url = chat.fetchAttachmentDownloadUrl(roomId, key, token) ?: error("no download url")
                        val remoteSha = sha256Of(url)
                        assertEquals("COS object content must match the local file", localSha, remoteSha)
                        println("E2E ${sizeMb}MB integrity: sha256 match (${localSha.take(12)}…)")
                    } finally {
                        chat.deleteMessage(roomId, sent.id, token)
                        println("E2E ${sizeMb}MB message ${sent.id} recalled")
                    }
                    file.delete()
                }

                // 续传：模拟“上传到一半进程被杀”，再用同一份本地记录继续，只补传缺失分片。
                val resumeLimit = policy.maxSizeMbByPartType["file"] ?: 0
                if (resumeLimit >= 30) {
                    val size = 30 * mib
                    val file = createPatternFile(dir, "e2e-resume-30mb.zip", size)
                    val store = MemoryResumeStore()
                    val request = MultipartUploadRequest(roomId, "file", file.name, "application/zip", file, token)
                    val killed = ConcurrencyProbe(chat).also { it.failFromPart = 4 }
                    val firstRun = runCatching { MultipartUploadEngine(killed, maxRetries = 0).upload(request, store) }
                    assertTrue("first run must fail (simulated kill)", firstRun.isFailure)
                    println("E2E resume: first run uploaded parts=${killed.putParts.sorted()} sessionSaved=${store.state != null}")
                    val resumed = ConcurrencyProbe(chat)
                    val t0 = System.nanoTime()
                    val key = MultipartUploadEngine(resumed).upload(request, store)
                    println("E2E resume: second run initiate=${resumed.initiateCalls} uploaded parts=${resumed.putParts.sorted()} in ${"%.2f".format((System.nanoTime() - t0) / 1e9)}s")
                    assertEquals("resume must not re-initiate", 0, resumed.initiateCalls)
                    assertEquals("only the missing part is re-sent", listOf(4), resumed.putParts.sorted())
                    val commit = chat.commitAttachmentUpload(roomId, key, size, token)
                    assertTrue(commit.success)
                    val remoteSha = sha256Of(chat.fetchAttachmentDownloadUrl(roomId, key, token)!!)
                    assertEquals(sha256(file), remoteSha)
                    println("E2E resume: object integrity sha256 match")
                    file.delete()
                }
            }
        } finally {
            dir.deleteRecursively()
        }
    }

    private fun sha256(file: File): String {
        val digest = MessageDigest.getInstance("SHA-256")
        file.inputStream().use { input ->
            val buffer = ByteArray(1 shl 16)
            while (true) {
                val n = input.read(buffer)
                if (n < 0) break
                digest.update(buffer, 0, n)
            }
        }
        return digest.digest().joinToString("") { "%02x".format(it) }
    }

    private fun sha256Of(url: String): String {
        val digest = MessageDigest.getInstance("SHA-256")
        val connection = URL(url).openConnection() as HttpURLConnection
        connection.connectTimeout = 20_000
        connection.readTimeout = 120_000
        connection.inputStream.use { input ->
            val buffer = ByteArray(1 shl 16)
            while (true) {
                val n = input.read(buffer)
                if (n < 0) break
                digest.update(buffer, 0, n)
            }
        }
        return digest.digest().joinToString("") { "%02x".format(it) }
    }
}
