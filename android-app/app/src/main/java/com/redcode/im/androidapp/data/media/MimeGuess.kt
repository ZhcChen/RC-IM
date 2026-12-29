package com.redcode.im.androidapp.data.media

import java.util.Locale

const val OCTET_STREAM_MIME = "application/octet-stream"

private val mimeByExtension: Map<String, String> = mapOf(
    "jpg" to "image/jpeg",
    "jpeg" to "image/jpeg",
    "png" to "image/png",
    "gif" to "image/gif",
    "webp" to "image/webp",
    "heic" to "image/heic",
    "heif" to "image/heic",
    "mp4" to "video/mp4",
    "m4v" to "video/mp4",
    "mov" to "video/quicktime",
    "webm" to "video/webm",
    "mkv" to "video/x-matroska",
    "avi" to "video/x-msvideo",
    "mp3" to "audio/mpeg",
    "m4a" to "audio/x-m4a",
    "aac" to "audio/aac",
    "wav" to "audio/wav",
    "ogg" to "audio/ogg",
    "flac" to "audio/flac",
    "pdf" to "application/pdf",
    "doc" to "application/msword",
    "docx" to "application/vnd.openxmlformats-officedocument.wordprocessingml.document",
    "xls" to "application/vnd.ms-excel",
    "xlsx" to "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
    "ppt" to "application/vnd.ms-powerpoint",
    "pptx" to "application/vnd.openxmlformats-officedocument.presentationml.presentation",
    "txt" to "text/plain",
    "csv" to "text/csv",
    "zip" to "application/zip",
    "rar" to "application/x-rar-compressed",
    "7z" to "application/x-7z-compressed",
    "gz" to "application/gzip",
    "tar" to "application/x-tar",
)

/** 按扩展名猜 MIME；猜不到返回 application/octet-stream（由服务端给出不支持提示）。 */
fun guessMimeFromName(fileName: String): String {
    val dot = fileName.lastIndexOf('.')
    if (dot < 0 || dot == fileName.lastIndex) return OCTET_STREAM_MIME
    return mimeByExtension[fileName.substring(dot + 1).lowercase(Locale.ROOT)] ?: OCTET_STREAM_MIME
}

/** 系统未给出可用类型（空 / octet-stream）时才按文件名补全。 */
fun resolveMime(reportedMime: String?, fileName: String): String {
    val reported = reportedMime?.trim()?.lowercase(Locale.ROOT)
    if (!reported.isNullOrEmpty() && reported != OCTET_STREAM_MIME) return reported
    return guessMimeFromName(fileName)
}
