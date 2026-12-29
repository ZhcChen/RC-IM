package com.redcode.im.androidapp.data.upload

import java.io.File
import kotlinx.serialization.Serializable
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json

/** 分片会话的本地续传记录；与本地缓存文件放在同一目录，随文件一起被清理。 */
@Serializable
data class UploadResumeState(
    val sessionId: String,
    val key: String,
    val partSize: Long,
    val totalParts: Int,
    val fileSize: Long,
    val fileLastModified: Long,
)

interface UploadResumeStore {
    fun load(): UploadResumeState?

    fun save(state: UploadResumeState)

    fun clear()
}

class FileUploadResumeStore(
    private val file: File,
    private val json: Json = Json { ignoreUnknownKeys = true },
) : UploadResumeStore {
    override fun load(): UploadResumeState? =
        runCatching { json.decodeFromString<UploadResumeState>(file.readText()) }.getOrNull()

    override fun save(state: UploadResumeState) {
        runCatching {
            file.parentFile?.mkdirs()
            val temp = File(file.parentFile, file.name + ".tmp")
            temp.writeText(json.encodeToString(state))
            if (!temp.renameTo(file)) {
                file.writeText(json.encodeToString(state))
                temp.delete()
            }
        }
    }

    override fun clear() {
        runCatching { file.delete() }
    }

    companion object {
        fun forAttachment(localFile: File): FileUploadResumeStore =
            FileUploadResumeStore(File(localFile.parentFile, localFile.name + ".upload.json"))
    }
}
