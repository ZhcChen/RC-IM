package com.redcode.im.androidapp.data.upload

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.data.chat.MessageAttachmentCommitResponse
import com.redcode.im.androidapp.data.chat.toWireName
import com.redcode.im.androidapp.data.media.FileResourceCache
import com.redcode.im.androidapp.ui.i18n.AppText
import java.io.File

/** 流式主附件上传的结果。 */
internal data class StreamedMainResult(
    val key: String,
    val localPath: String?,
)

/**
 * 明文流式通道使用的本地源文件：显式文件型载荷，或 localPath 指向的、大小与载荷一致的缓存文件。
 * 没有可用文件时返回 null（走旧的内存通道，例如贴纸/测试载荷）。
 */
internal fun AttachmentUploadPayload.streamSource(): File? {
    sourceFile?.takeIf { it.isFile && it.length() == size && size > 0L }?.let { return it }
    return localPath?.takeIf { it.isNotBlank() }?.let(::File)?.takeIf { it.isFile && it.length() == size && size > 0L }
}

/**
 * 两个远端仓库共用的明文主附件流式上传：上传（单次 PUT 或分片）→ 提交 attachments/commit → 写入本地缓存。
 */
internal suspend fun streamUploadMainAttachment(
    uploader: StreamingAttachmentUploader,
    hub: UploadProgressHub?,
    roomId: String,
    file: AttachmentUploadPayload,
    source: File,
    type: MessagePartType,
    token: String,
    messageId: String,
    onFraction: (Float) -> Unit,
    checkAccount: suspend () -> Unit,
    onProtectionKnown: suspend (Boolean) -> Unit,
    stillPlaintext: () -> Boolean,
    commit: suspend (key: String, size: Long) -> MessageAttachmentCommitResponse,
    cache: FileResourceCache?,
): StreamedMainResult {
    check(file.expectedUploadEncrypted != true) { AppText.string(R.string.g3_attach_encrypt_mode_changed) }
    check(stillPlaintext()) { AppText.string(R.string.g3_attach_encrypt_mode_changed) }
    onProtectionKnown(false)
    checkAccount()
    val total = source.length()
    hub?.report(messageId, 0L, total)
    val key =
        uploader.upload(
            roomId = roomId,
            token = token,
            partType = type.toWireName(),
            fileName = file.fileName,
            mime = file.mime,
            file = source,
        ) { sent, totalBytes ->
            hub?.report(messageId, sent, totalBytes)
            onFraction(if (totalBytes <= 0L) 0f else (sent.toFloat() / totalBytes.toFloat()).coerceIn(0f, 1f))
        }
    checkAccount()
    // 上传期间若 E2EE 状态翻转，明文对象不得被当作可发送附件。
    check(stillPlaintext()) { AppText.string(R.string.g3_attach_encrypt_mode_changed) }
    val committed = commit(key, total)
    checkAccount()
    if (!committed.success) {
        error(committed.message.ifBlank { AppText.string(R.string.g3_attach_commit_failed) })
    }
    val cached = cache?.putFile(key = key, source = source, expectedSize = total)
    checkAccount()
    return StreamedMainResult(
        key = key,
        localPath = file.localPath?.takeIf { File(it).isFile } ?: cached?.localPath ?: source.absolutePath,
    )
}
