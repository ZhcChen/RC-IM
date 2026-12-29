import CryptoKit
import Foundation
import RedCodeStorage

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

/// 已选择、尚未发送的附件缓存（对应 Android `PickedAttachmentCache`）：
/// 每次选择写入独立目录，避免后选的同名文件覆盖尚在等待上传的文件；放在 Caches 而不是 tmp，退出聊天页后仍可恢复。
public struct PickedAttachmentCache: Sendable {
    public let root: URL

    public init(root: URL? = nil) {
        self.root = root ?? FileManager.default
            .urls(for: .cachesDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("redcode-attachments", isDirectory: true)
    }

    /// 写入一份附件，返回缓存文件 URL；写入失败会清理目录。
    public func cache(fileName: String, data: Data) throws -> URL {
        let directory = root.appendingPathComponent(UUID().uuidString, isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let url = directory.appendingPathComponent(Self.sanitized(fileName))
        do {
            try data.write(to: url, options: .atomic)
        } catch {
            try? FileManager.default.removeItem(at: directory)
            throw error
        }
        return url
    }

    /// 把现有临时文件复制进持久缓存并返回新的 `PreparedUploadFile`（元数据保持不变）。
    public func adopt(_ file: PreparedUploadFile) throws -> PreparedUploadFile {
        if file.localURL.path.hasPrefix(root.path) { return file }
        let directory = root.appendingPathComponent(UUID().uuidString, isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let url = directory.appendingPathComponent(Self.sanitized(file.fileName))
        do {
            try FileManager.default.copyItem(at: file.localURL, to: url)
        } catch {
            try? FileManager.default.removeItem(at: directory)
            throw error
        }
        return PreparedUploadFile(
            localURL: url, fileName: file.fileName, contentType: file.contentType, size: file.size,
            hashValue: file.hashValue, hashAlgorithm: file.hashAlgorithm, kind: file.kind,
            width: file.width, height: file.height, durationMilliseconds: file.durationMilliseconds
        )
    }

    /// 删除一个已缓存附件所在的独立目录（只处理本缓存根目录下的文件）。
    public func remove(_ file: PreparedUploadFile) {
        guard file.localURL.path.hasPrefix(root.path) else { return }
        try? FileManager.default.removeItem(at: file.localURL.deletingLastPathComponent())
    }

    public func removeAll() {
        try? FileManager.default.removeItem(at: root)
    }

    static func sanitized(_ fileName: String) -> String {
        let base = fileName.replacingOccurrences(of: "/", with: "_").replacingOccurrences(of: "\\", with: "_")
        let trimmed = base.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty || trimmed == "." || trimmed == ".." ? "attachment" : trimmed
    }
}

/// 未发送附件草稿：按会话持久化待发送附件清单，下次进入会话时恢复（文件已被系统清理的自动丢弃）。
public struct PendingAttachmentDraftStore: Sendable {
    private struct Record: Codable {
        var path: String
        var fileName: String
        var contentType: String
        var size: Int64
        var kind: String
        var hashValue: String?
        var hashAlgorithm: Int?
        var width: Int?
        var height: Int?
        var durationMilliseconds: Int?
    }

    public let directory: URL

    public init(directory: URL? = nil) {
        self.directory = directory ?? FileManager.default
            .urls(for: .cachesDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("redcode-attachment-drafts", isDirectory: true)
    }

    public func save(roomID: String, files: [PreparedUploadFile]) throws {
        let url = fileURL(roomID: roomID)
        guard !files.isEmpty else {
            try? FileManager.default.removeItem(at: url)
            return
        }
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let records = files.map {
            Record(
                path: $0.localURL.path, fileName: $0.fileName, contentType: $0.contentType, size: $0.size,
                kind: $0.kind.rawValue, hashValue: $0.hashValue, hashAlgorithm: $0.hashAlgorithm,
                width: $0.width, height: $0.height, durationMilliseconds: $0.durationMilliseconds
            )
        }
        try JSONEncoder().encode(records).write(to: url, options: .atomic)
    }

    /// 恢复草稿：只保留文件仍存在且大小未变的条目。
    public func restore(roomID: String) -> [PreparedUploadFile] {
        guard let data = try? Data(contentsOf: fileURL(roomID: roomID)),
              let records = try? JSONDecoder().decode([Record].self, from: data) else { return [] }
        return records.compactMap { record in
            let url = URL(fileURLWithPath: record.path)
            let size = (try? FileManager.default.attributesOfItem(atPath: url.path)[.size] as? NSNumber)?.int64Value
            guard let size, size == record.size, let kind = PreparedUploadKind(rawValue: record.kind) else { return nil }
            return PreparedUploadFile(
                localURL: url, fileName: record.fileName, contentType: record.contentType, size: size,
                hashValue: record.hashValue, hashAlgorithm: record.hashAlgorithm, kind: kind,
                width: record.width, height: record.height, durationMilliseconds: record.durationMilliseconds
            )
        }
    }

    public func clear(roomID: String) {
        try? FileManager.default.removeItem(at: fileURL(roomID: roomID))
    }

    private func fileURL(roomID: String) -> URL {
        let digest = SHA256.hash(data: Data(roomID.utf8)).map { String(format: "%02x", $0) }.joined()
        return directory.appendingPathComponent("\(digest.prefix(32)).json")
    }
}

public enum PastedImageError: LocalizedError, Equatable, Sendable {
    case empty
    case tooLarge
    case unsupported

    public var errorDescription: String? {
        switch self {
        case .empty: RedCodeL10n.string("media_paste_empty")
        case .tooLarge: RedCodeL10n.string("media_paste_too_large")
        case .unsupported: RedCodeL10n.string("media_paste_unsupported")
        }
    }
}

/// 剪贴板图片读取（对应 Android `PastedImageReader`）：按文件头识别 MIME，限制大小，落到独立缓存目录再生成待发送文件。
public enum PastedImageReader {
    public static let defaultMaxBytes: Int64 = 20 * 1024 * 1024

    /// 与 Android 一致：同时带文本的剪贴板项按文本粘贴处理，不当作图片。
    public static func shouldPasteAsImage(hasImages: Bool, hasStrings: Bool) -> Bool {
        hasImages && !hasStrings
    }

    public static func mime(for data: Data) -> String? {
        let b = [UInt8](data.prefix(16))
        func starts(_ prefix: [UInt8]) -> Bool { b.count >= prefix.count && Array(b.prefix(prefix.count)) == prefix }
        func ascii(_ offset: Int, _ text: String) -> Bool {
            let bytes = Array(text.utf8)
            return b.count >= offset + bytes.count && Array(b[offset..<(offset + bytes.count)]) == bytes
        }
        if starts([0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A]) { return "image/png" }
        if starts([0xFF, 0xD8, 0xFF]) { return "image/jpeg" }
        if ascii(0, "GIF87a") || ascii(0, "GIF89a") { return "image/gif" }
        if ascii(0, "RIFF") && ascii(8, "WEBP") { return "image/webp" }
        if ascii(4, "ftyp"), ["heic", "heix", "mif1", "msf1"].contains(where: { ascii(8, $0) }) { return "image/heic" }
        return nil
    }

    public static func fileExtension(forMime mime: String) -> String {
        switch mime {
        case "image/png": "png"
        case "image/jpeg": "jpg"
        case "image/gif": "gif"
        case "image/webp": "webp"
        case "image/heic": "heic"
        default: "bin"
        }
    }

    public static func validate(_ data: Data, maxBytes: Int64 = defaultMaxBytes) throws -> String {
        guard !data.isEmpty else { throw PastedImageError.empty }
        guard Int64(data.count) <= maxBytes else { throw PastedImageError.tooLarge }
        guard let mime = mime(for: data) else { throw PastedImageError.unsupported }
        return mime
    }

    /// 校验并落盘，返回可直接加入待发送列表的文件。
    public static func prepare(
        data: Data,
        cache: PickedAttachmentCache = PickedAttachmentCache(),
        maxBytes: Int64 = defaultMaxBytes
    ) throws -> PreparedUploadFile {
        let mime = try validate(data, maxBytes: maxBytes)
        let name = "pasted-\(UUID().uuidString.prefix(8)).\(fileExtension(forMime: mime))"
        let url = try cache.cache(fileName: name, data: data)
        return try MediaUploadPreparer.prepareFile(at: url, kind: .image, fileName: name, contentType: mime)
    }

    #if canImport(UIKit)
    /// 剪贴板是否有可按图片粘贴的内容（不触发 iOS 16 的粘贴授权弹窗）。
    @MainActor
    public static func pasteboardHasImage(_ pasteboard: UIPasteboard = .general) -> Bool {
        shouldPasteAsImage(hasImages: pasteboard.hasImages, hasStrings: pasteboard.hasStrings)
    }

    /// 读取剪贴板图片原始字节（优先保留 PNG/JPEG/HEIC/GIF 原格式，否则转 PNG）。
    @MainActor
    public static func pasteboardImageData(_ pasteboard: UIPasteboard = .general) -> Data? {
        for type in ["public.png", "public.jpeg", "public.heic", "com.compuserve.gif"] {
            if let data = pasteboard.data(forPasteboardType: type), !data.isEmpty { return data }
        }
        return pasteboard.image?.pngData()
    }
    #elseif canImport(AppKit)
    /// 剪贴板是否有可按图片粘贴的内容（macOS `NSPasteboard`）。
    @MainActor
    public static func pasteboardHasImage(_ pasteboard: NSPasteboard = .general) -> Bool {
        let hasImages = pasteboard.canReadObject(forClasses: [NSImage.self], options: nil)
        let hasStrings = pasteboard.availableType(from: [.string]) != nil
        return shouldPasteAsImage(hasImages: hasImages, hasStrings: hasStrings)
    }

    /// 读取剪贴板图片原始字节：优先保留 PNG/JPEG/HEIC/GIF 原格式；
    /// macOS 截图与多数 App 复制的是 TIFF，转成 PNG 再走统一校验。
    @MainActor
    public static func pasteboardImageData(_ pasteboard: NSPasteboard = .general) -> Data? {
        for type in ["public.png", "public.jpeg", "public.heic", "com.compuserve.gif"] {
            if let data = pasteboard.data(forType: NSPasteboard.PasteboardType(type)), !data.isEmpty { return data }
        }
        if let tiff = pasteboard.data(forType: .tiff), let png = pngData(fromImageData: tiff) {
            return png
        }
        if let image = NSImage(pasteboard: pasteboard), let tiff = image.tiffRepresentation {
            return pngData(fromImageData: tiff)
        }
        return nil
    }

    private static func pngData(fromImageData data: Data) -> Data? {
        guard let rep = NSBitmapImageRep(data: data),
              let png = rep.representation(using: .png, properties: [:]),
              !png.isEmpty else { return nil }
        return png
    }
    #endif
}
