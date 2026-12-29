package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.MessageLinkPreview
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.linkpreview.HttpLinkPreviewRepository
import com.redcode.im.androidapp.data.linkpreview.LinkPreviewEndpoints
import com.redcode.im.androidapp.data.linkpreview.LinkPreviewResolution
import com.redcode.im.androidapp.data.media.FileResourceCache
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import java.io.File
import java.io.IOException
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

/** 011 FR-022：resolve 成功 / 无预览 / v3 服务端 404 / 失败的静默降级，以及封面经服务端取图并缓存。 */
class LinkPreviewRepositoryTest {
    @get:Rule
    val temporaryFolder = TemporaryFolder()

    private val session = MutableStateFlow<AuthSession?>(
        AuthSession(AuthUser(id = "user-me", accountName = "me", displayName = "Me"), TokenPair("access", "refresh")),
    )
    private val imageKey = "link_previews/ab/" + "d".repeat(64) + ".jpg"

    private fun repository(transport: HttpTransport, cache: FileResourceCache? = null) =
        HttpLinkPreviewRepository(APIClient(RedCodeEnvironment.localEmulator(), transport), session, cache)

    @Test
    fun okResponseBecomesReadyWithTokenAndDraftCover() =
        runTest {
            val transport =
                Queue(
                    HttpResponse(
                        200,
                        """{"status":"ok","url":"https://a.mx/x","title":"Título","description":"Desc","site_name":"A",
                           "image_url":"https://cos.example/signed.jpg","image_width":800,"image_height":420,"preview_token":"h.1.sig","extra":"ignored"}""",
                    ),
                )
            val result = repository(transport).resolve("https://a.mx/x?utm_source=x")

            val ready = result as LinkPreviewResolution.Ready
            assertEquals("h.1.sig", ready.token)
            assertEquals(MessageLinkPreview("https://a.mx/x", "Título", "Desc", "A", null, 800, 420, "https://cos.example/signed.jpg"), ready.preview)
            val request = transport.requests.single()
            assertEquals(HTTPMethod.POST, request.method)
            assertTrue(request.url.endsWith("/link-previews/resolve"))
            assertEquals("Bearer access", request.headers["Authorization"])
            assertEquals("""{"url":"https://a.mx/x?utm_source=x"}""", request.body)
        }

    @Test
    fun nonOkStatusesAndMissingFieldsAreNoPreview() =
        runTest {
            val transport =
                Queue(
                    HttpResponse(200, """{"status":"no_preview","url":"https://a.mx","title":null,"preview_token":null}"""),
                    HttpResponse(200, """{"status":"blocked","url":"http://10.0.0.1"}"""),
                    HttpResponse(200, """{"status":"failed"}"""),
                    // ok 但没有 token 或没有标题与描述：不显示。
                    HttpResponse(200, """{"status":"ok","url":"https://a.mx","title":"T"}"""),
                    HttpResponse(200, """{"status":"ok","url":"https://a.mx","site_name":"A","preview_token":"t"}"""),
                    // 字段大面积缺省（只有 status 与 token + 描述）：url 回落到请求网址。
                    HttpResponse(200, """{"status":"ok","description":"D","preview_token":"t","image_url":"javascript:alert(1)"}"""),
                )
            val repo = repository(transport)
            repeat(5) { assertEquals(LinkPreviewResolution.NoPreview, repo.resolve("https://a.mx")) }
            val ready = repo.resolve("https://b.mx") as LinkPreviewResolution.Ready
            assertEquals("https://b.mx", ready.preview.url)
            assertEquals("D", ready.preview.description)
            assertNull(ready.preview.title)
            assertNull(ready.preview.draftImageUrl)
        }

    @Test
    fun missingRouteOnV3ServerMeansUnsupportedAndStopsRequesting() =
        runTest {
            val transport = Queue(HttpResponse(404, """{"error":"Not Found"}"""))
            val repo = repository(transport)
            assertEquals(LinkPreviewResolution.Unsupported, repo.resolve("https://a.mx"))
            assertEquals(LinkPreviewResolution.Unsupported, repo.resolve("https://b.mx"))
            assertEquals(1, transport.requests.size)

            // v3 把未知路径交给后台路由：空响应体的 403 同样视为接口不存在。
            val forbidden = Queue(HttpResponse(403, ""))
            assertEquals(LinkPreviewResolution.Unsupported, repository(forbidden).resolve("https://a.mx"))
        }

    @Test
    fun serverErrorsRateLimitAndNetworkFailuresAreSilentFailures() =
        runTest {
            val transport =
                Queue(
                    HttpResponse(500, """{"error":"boom"}"""),
                    HttpResponse(429, """{"code":42901,"message":"链接预览请求过于频繁，请稍后再试"}"""),
                    HttpResponse(400, """{"code":40001,"message":"链接不合法"}"""),
                    HttpResponse(200, "not json"),
                )
            val repo = repository(transport)
            repeat(4) { assertEquals(LinkPreviewResolution.Failed, repo.resolve("https://a.mx")) }
            assertEquals(LinkPreviewResolution.Failed, repository(Throwing).resolve("https://a.mx"))
            // 业务错误不会被当成“服务端不支持”：之后还能请求。
            assertEquals(4, transport.requests.size)
        }

    @Test
    fun noSessionDoesNotRequest() =
        runTest {
            val transport = Queue()
            val repo = HttpLinkPreviewRepository(APIClient(RedCodeEnvironment.localEmulator(), transport), MutableStateFlow(null), null)
            assertEquals(LinkPreviewResolution.Failed, repo.resolve("https://a.mx"))
            assertTrue(transport.requests.isEmpty())
        }

    @Test
    fun snapshotCoverGoesThroughImageEndpointAndIsCached() =
        runTest {
            val cache = FileResourceCache(temporaryFolder.newFolder("lp"))
            val transport = Queue(HttpResponse(200, "", bodyBytes = byteArrayOf(1, 2, 3)))
            val repo = repository(transport, cache)
            val preview = MessageLinkPreview(url = "https://a.mx", title = "T", imageKey = imageKey)

            val first = repo.cachedCover(preview)
            val second = repo.cachedCover(preview)

            assertEquals(first, second)
            assertEquals(listOf<Byte>(1, 2, 3), File(first!!).readBytes().toList())
            val request = transport.requests.single()
            assertTrue(request.url.contains("/link-previews/image?key=link_previews%2Fab%2F"))
            assertEquals("Bearer access", request.headers["Authorization"])
        }

    @Test
    fun coverFailuresAndInvalidKeysReturnNull() =
        runTest {
            val cache = FileResourceCache(temporaryFolder.newFolder("lp2"))
            val transport = Queue(HttpResponse(404, "{}"), HttpResponse(200, "", bodyBytes = ByteArray(0)))
            val repo = repository(transport, cache)
            assertNull(repo.cachedCover(MessageLinkPreview(url = "https://a.mx", imageKey = imageKey)))
            assertNull(repo.cachedCover(MessageLinkPreview(url = "https://a.mx", imageKey = imageKey)))
            // key 格式不对（不是服务端生成的）且没有草稿地址：不请求。
            assertNull(repo.cachedCover(MessageLinkPreview(url = "https://a.mx", imageKey = "../../etc/passwd")))
            assertNull(repo.cachedCover(MessageLinkPreview(url = "https://a.mx")))
            assertEquals(2, transport.requests.size)
        }

    @Test
    fun imageKeyValidationMatchesServerFormat() {
        assertTrue(LinkPreviewEndpoints.isValidImageKey(imageKey))
        assertFalse(LinkPreviewEndpoints.isValidImageKey("link_previews/ab/short.jpg"))
        assertFalse(LinkPreviewEndpoints.isValidImageKey("messages/ab/" + "d".repeat(64) + ".jpg"))
        assertFalse(LinkPreviewEndpoints.isValidImageKey(null))
    }

    private class Queue(vararg responses: HttpResponse) : HttpTransport {
        private val responses = ArrayDeque(responses.toList())
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return responses.removeFirst()
        }
    }

    private object Throwing : HttpTransport {
        override suspend fun execute(request: HttpRequest): HttpResponse = throw IOException("offline")
    }
}
