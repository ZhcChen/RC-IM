package com.redcode.im.androidapp.crash

import java.io.File
import kotlinx.serialization.SerializationException
import kotlinx.serialization.decodeFromString
import kotlinx.serialization.json.Json

/**
 * 启动上报器（U6/R5/R6/KTD6）：遍历 crash-pending 目录逐文件上报。
 *
 * - 文件数超 [maxPendingFiles]（20）先删最旧（按文件修改时间排序）；
 * - 逐文件 try/catch 隔离：JSON 解析失败（[SerializationException]）直接删除（服务端永远无法接受，保留只会永久重试）；
 *   读文件瞬态失败（如 [java.io.IOException]）不删除，保留到下次启动重试；
 * - 上报前对整条记录做自由文本凭证脱敏（剥除 Bearer / Basic / 查询参数凭证，见 Assumptions）；
 * - 2xx 删除文件；网络异常 / 4xx / 5xx 保留，下次启动重试。
 */
class CrashReportUploader(
    private val crashPendingDirectory: File,
    private val dataSource: RemoteCrashReportDataSource,
    private val json: Json = CrashReportJson.json,
    private val maxPendingFiles: Int = MAX_PENDING_FILES,
    private val fileReader: (File) -> String = { it.readText(Charsets.UTF_8) },
) {
    suspend fun uploadPending() {
        val directory = crashPendingDirectory
        if (!directory.isDirectory) return
        evictOldestBeyondLimit(directory)
        val files =
            directory
                .listFiles { file -> file.isFile && file.name.endsWith(".json") }
                ?.sortedBy { it.lastModified() }
                ?: return
        for (file in files) {
            uploadOne(file)
        }
    }

    private suspend fun uploadOne(file: File) {
        val record =
            try {
                json.decodeFromString<CrashRecord>(fileReader(file))
            } catch (error: SerializationException) {
                // JSON 解析失败：服务端永远无法接受，删除避免永久重试
                file.delete()
                return
            } catch (cancelled: kotlinx.coroutines.CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                // 读文件瞬态失败（如 IOException）：文件本身仍可上报，保留到下次启动重试
                return
            }
        try {
            val uploaded = dataSource.postCrashReport(record.redactRecord())
            if (uploaded) {
                file.delete()
            }
            // 网络异常 / 4xx / 5xx：保留文件，下次启动重试
        } catch (cancelled: kotlinx.coroutines.CancellationException) {
            throw cancelled
        } catch (error: Exception) {
            // 网络异常：保留文件
        }
    }

    private fun evictOldestBeyondLimit(directory: File) {
        val files =
            directory
                .listFiles { file -> file.isFile && file.name.endsWith(".json") }
                ?.sortedBy { it.lastModified() }
                ?: return
        if (files.size <= maxPendingFiles) return
        files.take(files.size - maxPendingFiles).forEach { it.delete() }
    }

    companion object {
        const val MAX_PENDING_FILES = 20

        private val BEARER_PATTERN = Regex("(?i)\\bbearer\\s+\\S+")
        private val BASIC_AUTH_PATTERN = Regex("(?i)\\bbasic\\s+[A-Za-z0-9+/=]+")
        private val CREDENTIAL_QUERY_PATTERN =
            Regex(
                "(?i)([?&](?:token|access_token|refresh_token|id_token|session_token|" +
                    "api_key|apikey|signature|secret|password|" +
                    "X-Amz-Signature|X-Amz-Credential|X-Amz-Security-Token|X-Amz-Algorithm|X-Amz-Date|X-Amz-Expires)=)[^&\\s]*",
            )

        /** 轻量凭证脱敏：剥除 Bearer / Basic 值、token= 等查询参数值，替换为 [redacted]。 */
        internal fun redactText(text: String?): String? {
            if (text.isNullOrBlank()) return text
            return text
                .lineSequence()
                .joinToString("\n") { line ->
                    line
                        .replace(BEARER_PATTERN) { "Bearer [redacted]" }
                        .replace(BASIC_AUTH_PATTERN) { "Basic [redacted]" }
                        .replace(CREDENTIAL_QUERY_PATTERN, "$1[redacted]")
                }
        }
    }
}

/** 上报前对整条记录的自由文本字段（log_lines / stack / exception_message）统一脱敏。 */
internal fun CrashRecord.redactRecord(): CrashRecord =
    copy(
        log_lines = CrashReportUploader.redactText(log_lines),
        exception_message = CrashReportUploader.redactText(exception_message),
        stack = CrashReportUploader.redactText(stack) ?: stack,
    )
