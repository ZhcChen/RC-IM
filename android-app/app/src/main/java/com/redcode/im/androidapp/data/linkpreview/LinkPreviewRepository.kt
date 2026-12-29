package com.redcode.im.androidapp.data.linkpreview

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.MessageLinkPreview
import com.redcode.im.androidapp.data.chat.isMissingRoute
import com.redcode.im.androidapp.data.media.FileResourceCache
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

/**
 * 链接预览（011 FR-022/023，接口见 `docs/reference/api/link-previews.md`）。
 * 客户端只调用自有服务端：`POST /link-previews/resolve` 取草稿预览与 token，
 * `GET /link-previews/image?key=` 取快照封面；从不直连第三方网页。
 */
sealed interface LinkPreviewResolution {
    /** 可显示的预览与发送用 token。 */
    data class Ready(val preview: MessageLinkPreview, val token: String) : LinkPreviewResolution

    /** 页面没有预览（`no_preview` / `failed` / `blocked`）：不显示预览条，消息照常发送。 */
    data object NoPreview : LinkPreviewResolution

    /** 服务端没有该接口（v3）：本次登录内不再请求。 */
    data object Unsupported : LinkPreviewResolution

    /** 网络或其它错误：静默不显示，之后换网址可再试。 */
    data object Failed : LinkPreviewResolution
}

interface LinkPreviewRepository {
    suspend fun resolve(url: String): LinkPreviewResolution

    /** 封面本地缓存路径：快照封面按 [MessageLinkPreview.imageKey] 取，草稿封面按签名地址取；失败为 null。 */
    suspend fun cachedCover(preview: MessageLinkPreview): String? = null
}

/** 无服务端（单测、离线预览）：一律不支持。 */
object UnavailableLinkPreviewRepository : LinkPreviewRepository {
    override suspend fun resolve(url: String): LinkPreviewResolution = LinkPreviewResolution.Unsupported
}

@Serializable
internal data class LinkPreviewResolveRequest(val url: String)

@Serializable
internal data class LinkPreviewResolveResponse(
    val status: String? = null,
    val url: String? = null,
    val title: String? = null,
    val description: String? = null,
    @SerialName("site_name") val siteName: String? = null,
    @SerialName("image_url") val imageUrl: String? = null,
    @SerialName("image_width") val imageWidth: Int? = null,
    @SerialName("image_height") val imageHeight: Int? = null,
    @SerialName("preview_token") val previewToken: String? = null,
) {
    /** 只有 `status=ok`、带 token 且有标题或描述时才算可显示；其余字段缺省按空处理。 */
    fun toResolution(requestedUrl: String): LinkPreviewResolution {
        val token = previewToken?.trim()?.takeIf { it.isNotEmpty() }
        if (status != "ok" || token == null) return LinkPreviewResolution.NoPreview
        val preview =
            MessageLinkPreview(
                url = url?.trim()?.takeIf { it.isNotEmpty() } ?: requestedUrl,
                title = title?.trim()?.takeIf { it.isNotEmpty() },
                description = description?.trim()?.takeIf { it.isNotEmpty() },
                siteName = siteName?.trim()?.takeIf { it.isNotEmpty() },
                imageWidth = imageWidth?.takeIf { it > 0 },
                imageHeight = imageHeight?.takeIf { it > 0 },
                draftImageUrl = imageUrl?.trim()?.takeIf { it.startsWith("http://") || it.startsWith("https://") },
            )
        return if (preview.hasDisplayableContent) LinkPreviewResolution.Ready(preview, token) else LinkPreviewResolution.NoPreview
    }
}

object LinkPreviewEndpoints {
    val resolve = APIEndpoint(HTTPMethod.POST, "/link-previews/resolve")

    fun image(key: String): APIEndpoint = APIEndpoint(HTTPMethod.GET, "/link-previews/image", mapOf("key" to key))

    /** 服务端 key 格式 `link_previews/<hash 前两位>/<64 位 hash>.jpg`；格式不对不请求。 */
    private val imageKeyPattern = Regex("^link_previews/[0-9a-f]{2}/[0-9a-f]{64}\\.jpg$")

    fun isValidImageKey(key: String?): Boolean = key != null && imageKeyPattern.matches(key)
}

class HttpLinkPreviewRepository(
    private val apiClient: APIClient,
    private val session: StateFlow<AuthSession?>,
    private val cache: FileResourceCache?,
) : LinkPreviewRepository {
    private val lock = Mutex()

    /** 按账号记住“服务端不支持”，避免 v3 服务端上每次输入网址都请求一次。 */
    private var unsupportedForUser: String? = null

    override suspend fun resolve(url: String): LinkPreviewResolution {
        val active = session.value ?: return LinkPreviewResolution.Failed
        val token = active.tokens.accessToken.takeIf { it.isNotBlank() } ?: return LinkPreviewResolution.Failed
        if (lock.withLock { unsupportedForUser == active.user.id }) return LinkPreviewResolution.Unsupported
        return try {
            apiClient
                .post<LinkPreviewResolveRequest, LinkPreviewResolveResponse>(LinkPreviewEndpoints.resolve, LinkPreviewResolveRequest(url), bearerToken = token)
                .toResolution(url)
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (failure: NetworkFailure) {
            if (failure.isMissingRoute()) {
                lock.withLock { unsupportedForUser = active.user.id }
                LinkPreviewResolution.Unsupported
            } else {
                LinkPreviewResolution.Failed
            }
        } catch (_: Exception) {
            LinkPreviewResolution.Failed
        }
    }

    override suspend fun cachedCover(preview: MessageLinkPreview): String? {
        val imageKey = preview.imageKey?.takeIf(LinkPreviewEndpoints::isValidImageKey)
        val cacheKey =
            imageKey
                ?: preview.draftImageUrl?.let { url ->
                    val digest = java.security.MessageDigest.getInstance("SHA-256").digest(url.toByteArray(Charsets.UTF_8))
                    val hex = digest.take(16).joinToString("") { "%02x".format(it) }
                    "link_previews/draft/$hex"
                }
                ?: return null
        cache?.get(cacheKey)?.let { return it.localPath }
        return try {
            val bytes =
                if (imageKey != null) {
                    // 302 到对象存储签名地址；跨主机跳转时 OkHttp 不转发 Authorization。
                    val token = session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() } ?: return null
                    val response =
                        apiClient.transport.execute(
                            HttpRequest(
                                method = HTTPMethod.GET,
                                url = LinkPreviewEndpoints.image(imageKey).url(apiClient.environment),
                                headers = mapOf("Authorization" to "Bearer $token"),
                                maxResponseBytes = MAX_COVER_BYTES,
                            ),
                        )
                    if (response.statusCode !in 200..299) return null
                    response.bodyBytes
                } else {
                    apiClient.downloadBytes(preview.draftImageUrl!!, maxBytes = MAX_COVER_BYTES)
                }
            if (bytes.isEmpty()) return null
            cache?.put(cacheKey, bytes)?.localPath
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            null
        }
    }

    private companion object {
        /** 服务端封面最长边 800 的 JPEG，远小于此上限。 */
        const val MAX_COVER_BYTES = 5L * 1024 * 1024
    }
}
