package com.redcode.im.androidapp

import android.graphics.Bitmap
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.pollId
import com.redcode.im.androidapp.data.auth.HttpAuthRemoteDataSource
import com.redcode.im.androidapp.data.chat.HttpChatRemoteDataSource
import com.redcode.im.androidapp.data.chat.RemoteChatRepository
import com.redcode.im.androidapp.data.media.FileResourceCache
import com.redcode.im.androidapp.data.media.ImageThumbnailExtractor
import com.redcode.im.androidapp.data.media.VideoThumbnailExtractor
import com.redcode.im.androidapp.data.polls.HttpPollRepository
import com.redcode.im.androidapp.data.rooms.HttpRoomRemoteDataSource
import com.redcode.im.androidapp.data.settings.RemoteSettingsRepository
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.network.JavaNetHttpTransport
import java.io.ByteArrayOutputStream
import java.io.File
import java.util.UUID
import java.net.URI
import java.util.concurrent.TimeUnit
import okhttp3.OkHttpClient
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith

/** 真机上的生产 Repository + HTTP 链路；不启动 Activity、不读写设备现有登录或偏好。 */
@RunWith(AndroidJUnit4::class)
class CrossFeatureBackendLiveTest {
    @Test
    fun isolatedMembersUploadMediaAndExercisePollLifecycle(): Unit = runBlocking {
        val args = InstrumentationRegistry.getArguments()
        assumeTrue("真实后端写入须显式启用", args.getString("allowFeatureWrites") == "true")
        val expectedApi = requireNotNull(args.getString("expectedApiBaseUrl"))
        require(BuildConfig.REDCODE_API_BASE_URL.trimEnd('/') == expectedApi.trimEnd('/')) {
            "APK API 与本轮后端不一致"
        }
        val runId = requireNotNull(args.getString("runId"))
        require(runId.matches(Regex("[A-Za-z0-9_-]{8,64}"))) { "需要本轮独立 runId" }
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val directory = File(instrumentation.targetContext.cacheDir, "cross-feature-$runId")
        check(directory.mkdir()) { "本轮缓存目录已存在，请使用新 runId" }
        val backendUri = URI(expectedApi)
        val realTransport = JavaNetHttpTransport(OkHttpClient.Builder()
            .connectTimeout(15, TimeUnit.SECONDS)
            .readTimeout(30, TimeUnit.SECONDS)
            .writeTimeout(30, TimeUnit.SECONDS)
            .callTimeout(45, TimeUnit.SECONDS)
            .followRedirects(false)
            .followSslRedirects(false)
            .build())
        val guardedTransport = object : HttpTransport {
            override suspend fun execute(request: HttpRequest): HttpResponse {
                val uri = URI(request.url)
                require(uri.scheme == backendUri.scheme && uri.host == backendUri.host &&
                    uri.port in setOf(backendUri.port, 19080)) { "专项请求越过指定本机 API/对象存储边界" }
                return realTransport.execute(request)
            }
        }
        val api = APIClient(RedCodeEnvironment(BuildConfig.REDCODE_API_BASE_URL, BuildConfig.REDCODE_WS_URL),
            transport = guardedTransport)
        val auth = HttpAuthRemoteDataSource(api, deviceName = "cross-feature-$runId", platform = "android")
        val rooms = HttpRoomRemoteDataSource(api)
        val settings = RemoteSettingsRepository(api)
        val createdSessions = mutableListOf<AuthSession>()
        var roomId: String? = null
        var primaryFailure: Throwable? = null
        try {
            withTimeout(180_000) {
                suspend fun plaintextMode(): Boolean {
                    val mode = settings.refreshGeneralSettings().messageRuntime
                    return mode.serverStorageMode == "persist" && mode.contentAuditMode == "plaintext"
                }
                check(plaintextMode()) { "本专项要求 persist/plaintext；不自动切换全局设置" }
                suspend fun fixtureAccount(): AuthSession {
                    val username = "cpmedia${UUID.randomUUID().toString().replace("-", "").take(12)}"
                    val password = "Cp9${UUID.randomUUID()}"
                    auth.register(username, password, "媒体专项 $runId")
                    return auth.login(username, password).toDomain().also { createdSessions += it }
                }
                val owner = fixtureAccount()
                val member = fixtureAccount()
                val room = rooms.createGroup("媒体与投票 $runId", "独立设备专项", listOf(member.user.id), owner.tokens.accessToken)
                roomId = room.id
                val source = HttpChatRemoteDataSource(api)
                val sender = RemoteChatRepository(source, MutableStateFlow<AuthSession?>(owner),
                    FileResourceCache(File(directory, "sender")), plaintextThumbnailMode = ::plaintextMode)
                val receiver = RemoteChatRepository(source, MutableStateFlow<AuthSession?>(member),
                    FileResourceCache(File(directory, "receiver")), plaintextThumbnailMode = ::plaintextMode)
                val imageBytes = Bitmap.createBitmap(1200, 800, Bitmap.Config.ARGB_8888).let { bitmap ->
                    try {
                        bitmap.eraseColor(android.graphics.Color.rgb(40, 120, 200))
                        ByteArrayOutputStream().use { stream ->
                            check(bitmap.compress(Bitmap.CompressFormat.PNG, 100, stream))
                            stream.toByteArray()
                        }
                    } finally { bitmap.recycle() }
                }
                val imageFile = File(directory, "image.png").apply { writeBytes(imageBytes) }
                val imagePreview = requireNotNull(ImageThumbnailExtractor.extract(imageBytes, File(directory, "generated")))
                val videoFile = File(directory, "sample-video.mp4")
                instrumentation.context.assets.open("media-thumbnail/sample-video.mp4").use { input ->
                    videoFile.outputStream().use { output -> input.copyTo(output) }
                }
                val videoBytes = videoFile.readBytes()
                val videoPreview = requireNotNull(VideoThumbnailExtractor.extract(instrumentation.targetContext,
                    videoFile.absolutePath, File(directory, "generated")))
                val payloads = listOf(
                    MessagePartType.Image to AttachmentUploadPayload(imageBytes, "image.png", "image/png",
                        width = 1200, height = 800, localPath = imageFile.absolutePath, videoThumbnail = imagePreview),
                    MessagePartType.Video to AttachmentUploadPayload(videoBytes, "video.mp4", "video/mp4",
                        localPath = videoFile.absolutePath, videoThumbnail = videoPreview),
                )
                for ((type, payload) in payloads) {
                    val sent = sender.uploadAndSendAttachment(room.id, owner.user.id, owner.user.displayName,
                        payload, type, "$runId-$type", null) { _, _ -> }
                    assertEquals(MessageStatus.Sent, sent.status)
                    receiver.refreshMessages(room.id, 50)
                    val received = receiver.messages(room.id).first().single { it.id == sent.id }
                    val attachment = requireNotNull(received.parts.single { it.type == type }.attachment)
                    val thumbnailKey = requireNotNull(attachment.thumbnailKey)
                    assertTrue("服务端必须保留缩略图独立用途", thumbnailKey.startsWith("messages/${room.id}/thumbnails_"))
                    assertNotEquals(attachment.key, thumbnailKey)
                    for (key in listOf(attachment.key, thumbnailKey)) {
                        val url = requireNotNull(source.fetchAttachmentDownloadUrl(room.id, key, member.tokens.accessToken))
                        assertEquals("下载必须使用本轮 LAN 对象存储", backendUri.host, URI(url).host)
                        assertEquals(19080, URI(url).port)
                    }
                    val thumbnailReference = MessageAttachment(key = thumbnailKey, thumbnailKey = thumbnailKey, mime = "image/jpeg")
                    val cachedPreview = receiver.downloadAndCacheAttachment(room.id, thumbnailReference, false)
                    val previewPath = requireNotNull(cachedPreview.localPath)
                    val previewBytes = requireNotNull(payload.videoThumbnail).bytes
                    assertArrayEquals(previewBytes, File(previewPath).readBytes())
                    // 在真实设备破坏本轮隔离缓存，验证自动清除并从真实对象端点恢复。
                    File(previewPath).writeText("invalid-thumbnail")
                    val repaired = receiver.downloadAndCacheAttachment(room.id, thumbnailReference, false)
                    assertArrayEquals(previewBytes, File(requireNotNull(repaired.localPath)).readBytes())
                    val forced = receiver.downloadAndCacheAttachment(room.id, thumbnailReference, true)
                    assertArrayEquals(previewBytes, File(requireNotNull(forced.localPath)).readBytes())
                    val original = receiver.downloadAndCacheAttachment(room.id, attachment, false)
                    assertNotEquals(previewPath, original.localPath)
                    assertArrayEquals(payload.bytes, File(requireNotNull(original.localPath)).readBytes())
                }
                val ownerPolls = HttpPollRepository(api, MutableStateFlow<AuthSession?>(owner))
                val memberPolls = HttpPollRepository(api, MutableStateFlow<AuthSession?>(member))
                val poll = ownerPolls.create(room.id, "$runId 投票", listOf("选项一", "选项二"), false)
                receiver.refreshMessages(room.id, 50)
                assertEquals("创建投票必须生成一条正式消息", 1,
                    receiver.messages(room.id).first().count { it.pollId == poll.poll.id })
                val option = poll.options.first().id
                memberPolls.vote(poll.poll.id, listOf(option))
                assertEquals(listOf(option), memberPolls.get(poll.poll.id).myOptionIds)
                assertEquals(1L, ownerPolls.get(poll.poll.id).options.single { it.id == option }.voteCount)
                memberPolls.clear(poll.poll.id)
                assertTrue(memberPolls.get(poll.poll.id).myOptionIds.isEmpty())
                assertEquals(0L, ownerPolls.get(poll.poll.id).options.single { it.id == option }.voteCount)
                expectHttpFailure(403) { memberPolls.close(poll.poll.id) }
                assertNotNull(memberPolls.get(poll.poll.id))
                ownerPolls.close(poll.poll.id)
                assertNotNull(memberPolls.get(poll.poll.id).poll.closedAt)
                expectHttpFailure(400) { memberPolls.vote(poll.poll.id, listOf(option)) }
                android.util.Log.i("CrossFeatureLive", "PASS runId=$runId media=2 cacheRecovery=2 polls=1")
            }
        } catch (error: Throwable) {
            primaryFailure = error
            throw error
        } finally {
            val cleanupFailures = mutableListOf<Throwable>()
            withContext(NonCancellable) {
                roomId?.let { id ->
                    runCatching { rooms.dissolveRoom(id, createdSessions.first().tokens.accessToken) }
                        .onFailure { cleanupFailures += it }
                }
                for (session in createdSessions.asReversed()) {
                    runCatching { auth.deactivate(session.tokens.accessToken) }.onFailure { cleanupFailures += it }
                }
            }
            if (!directory.deleteRecursively()) cleanupFailures += AssertionError("本轮缓存清理失败")
            if (cleanupFailures.isNotEmpty()) {
                val error = AssertionError("本轮专项数据清理失败，共 ${cleanupFailures.size} 项")
                cleanupFailures.forEach(error::addSuppressed)
                primaryFailure?.addSuppressed(error) ?: throw error
            }
        }
    }

    private suspend fun expectHttpFailure(status: Int, operation: suspend () -> Unit) {
        val failure = runCatching { operation() }.exceptionOrNull()
        assertTrue("预期明确 HTTP $status 错误", failure is NetworkFailure)
        assertEquals(status, (failure as NetworkFailure).statusCode)
    }
}
