package com.redcode.im.androidapp.feature.chat

import java.io.File
import java.util.UUID

internal fun cachePickedAttachment(
    cacheDirectory: File,
    fileName: String,
    bytes: ByteArray,
    writeFile: (File, ByteArray) -> Unit = { file, content -> file.writeBytes(content) },
): File {
    // Keep each selection independent so a later same-name file cannot replace a pending upload.
    val directory = File(cacheDirectory, "redcode-attachments/${UUID.randomUUID()}")
    check(directory.mkdirs()) { "Cannot create attachment cache directory" }
    val file = File(directory, fileName)
    try {
        writeFile(file, bytes)
    } catch (failure: Throwable) {
        directory.deleteRecursively()
        throw failure
    }
    return file
}

/**
 * 把 [input] 流式复制成一个独立的缓存文件（固定 64KB 缓冲，不整体读入内存）。
 * 超过 [maxBytes] 时立即中止、清理半成品并抛出 [PickedAttachmentTooLargeException]（消息由 [limitMessage] 提供）。
 */
internal fun cachePickedAttachmentStreaming(
    cacheDirectory: File,
    fileName: String,
    input: java.io.InputStream,
    maxBytes: Long? = null,
    limitMessage: () -> String = { "attachment too large" },
): File {
    val directory = File(cacheDirectory, "redcode-attachments/${UUID.randomUUID()}")
    check(directory.mkdirs()) { "Cannot create attachment cache directory" }
    val file = File(directory, fileName)
    try {
        file.outputStream().use { output ->
            val buffer = ByteArray(64 * 1024)
            var total = 0L
            while (true) {
                val read = input.read(buffer)
                if (read < 0) break
                total += read
                if (maxBytes != null && total > maxBytes) throw PickedAttachmentTooLargeException(limitMessage())
                output.write(buffer, 0, read)
            }
        }
    } catch (failure: Throwable) {
        directory.deleteRecursively()
        throw failure
    }
    return file
}

internal class PickedAttachmentTooLargeException(message: String) : IllegalArgumentException(message)
