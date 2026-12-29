package com.redcode.im.androidapp.data.upload

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.data.chat.ChatRemoteDataSource
import com.redcode.im.androidapp.ui.i18n.AppText
import java.io.File
import kotlinx.coroutines.delay

/**
 * 明文附件的流式上传编排：
 * - 文件 <= [multipartThresholdBytes]：单次预签名 PUT（从文件流式读取，带进度和退避重试）；
 * - 文件更大：服务端 multipart（[MultipartUploadEngine]，3 路并发、断点续传）。
 * 两条路径都不会把文件整体读入内存。返回对象 key，调用方随后提交 attachments/commit。
 *
 * E2EE 附件必须整体加密，不经过这里（见 RemoteChatRepository/CachedRemoteChatRepository）。
 */
class StreamingAttachmentUploader(
    private val chat: ChatRemoteDataSource,
    private val multipart: MultipartUploadRemote,
    private val engine: MultipartUploadEngine = MultipartUploadEngine(multipart),
    val multipartThresholdBytes: Long = DEFAULT_MULTIPART_THRESHOLD_BYTES,
    private val maxRetries: Int = MultipartUploadEngine.DEFAULT_MAX_RETRIES,
    private val backoff: suspend (Int) -> Unit = { delay(defaultUploadBackoffMs(it)) },
    private val throttleIntervalMs: Long = 80L,
) {
    suspend fun upload(
        roomId: String,
        token: String,
        partType: String,
        fileName: String,
        mime: String?,
        file: File,
        onProgress: (sent: Long, total: Long) -> Unit,
    ): String {
        val size = file.length()
        require(size > 0L) { "empty file" }
        return if (size > multipartThresholdBytes) {
            engine.upload(
                request =
                    MultipartUploadRequest(
                        roomId = roomId,
                        partType = partType,
                        fileName = fileName,
                        contentType = mime,
                        file = file,
                        token = token,
                    ),
                resumeStore = FileUploadResumeStore.forAttachment(file),
                onProgress = onProgress,
            )
        } else {
            uploadSingle(roomId, token, partType, fileName, mime, file, size, onProgress)
        }
    }

    private suspend fun uploadSingle(
        roomId: String,
        token: String,
        partType: String,
        fileName: String,
        mime: String?,
        file: File,
        size: Long,
        onProgress: (Long, Long) -> Unit,
    ): String {
        val throttle = ProgressThrottle(minIntervalMs = throttleIntervalMs, sink = onProgress)
        val key =
            retryingUpload(maxRetries = maxRetries, backoff = backoff) {
                val descriptor =
                    chat.requestAttachmentSignature(
                        roomId = roomId,
                        partType = partType,
                        filename = fileName,
                        contentType = mime,
                        fileSize = size,
                        token = token,
                    )
                if (!descriptor.success) {
                    error(descriptor.message.ifBlank { AppText.string(R.string.g3_upload_sign_failed) })
                }
                val key =
                    descriptor.key?.takeIf { it.isNotBlank() }
                        ?: descriptor.signature?.key?.takeIf { it.isNotBlank() }
                        ?: error("上传签名响应缺少 key")
                // 服务端按 hash 命中复用时不返回签名，无需再 PUT。
                descriptor.signature?.let { signature ->
                    multipart.putFileRange(signature, file, 0L, size, mime) { written -> throttle.report(written, size) }
                }
                key
            }
        throttle.report(size, size)
        return key
    }

    companion object {
        /** 与产品约定一致：> 8MiB 走分片（服务端下限为 > 5MiB）。 */
        const val DEFAULT_MULTIPART_THRESHOLD_BYTES = 8L * 1024L * 1024L
    }
}
