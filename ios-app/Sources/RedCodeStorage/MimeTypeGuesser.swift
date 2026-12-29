import Foundation
import UniformTypeIdentifiers

/// 按扩展名猜 MIME（未知 MIME 或 `application/octet-stream` 时使用）。
/// 先查内置常见表（与服务端白名单口径一致，不依赖系统类型库），再回退 `UTType`。
public enum MimeTypeGuesser {
    private static let table: [String: String] = [
        // 图片
        "jpg": "image/jpeg", "jpeg": "image/jpeg", "png": "image/png", "gif": "image/gif",
        "webp": "image/webp", "heic": "image/heic", "heif": "image/heif",
        // 视频
        "mp4": "video/mp4", "m4v": "video/mp4", "mov": "video/quicktime", "webm": "video/webm",
        "mkv": "video/x-matroska", "avi": "video/x-msvideo",
        // 音频
        "mp3": "audio/mpeg", "m4a": "audio/mp4", "aac": "audio/aac", "wav": "audio/wav",
        "ogg": "audio/ogg", "flac": "audio/flac",
        // 文档
        "pdf": "application/pdf", "doc": "application/msword",
        "docx": "application/vnd.openxmlformats-officedocument.wordprocessingml.document",
        "xls": "application/vnd.ms-excel",
        "xlsx": "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
        "ppt": "application/vnd.ms-powerpoint",
        "pptx": "application/vnd.openxmlformats-officedocument.presentationml.presentation",
        "txt": "text/plain", "csv": "text/csv",
        // 压缩包
        "zip": "application/zip", "rar": "application/vnd.rar", "7z": "application/x-7z-compressed",
        "gz": "application/gzip", "tar": "application/x-tar",
    ]

    public static let unknown = "application/octet-stream"

    /// 扩展名（不含点，大小写不敏感）-> MIME；无法识别返回 nil。
    public static func mimeType(forExtension pathExtension: String) -> String? {
        let ext = pathExtension.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        guard !ext.isEmpty else { return nil }
        if let known = table[ext] { return known }
        return UTType(filenameExtension: ext)?.preferredMIMEType
    }

    /// 文件名或 URL 的扩展名 -> MIME，未知返回 `application/octet-stream`。
    public static func mimeType(forFileName fileName: String) -> String {
        mimeType(forExtension: (fileName as NSString).pathExtension) ?? unknown
    }

    /// 调用方给出的 MIME 为空、`application/octet-stream` 或无效时，按扩展名猜；否则保留调用方的值。
    public static func resolve(declared: String?, fileName: String) -> String {
        if let declared = declared?.trimmingCharacters(in: .whitespacesAndNewlines),
           !declared.isEmpty, declared.lowercased() != unknown, declared.contains("/") {
            return declared
        }
        return mimeType(forFileName: fileName)
    }
}
