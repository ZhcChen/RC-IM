import Foundation
import CryptoKit
import RedCodeCore

public struct CachedFileEntry: Equatable, Sendable {
    public let cacheKey: String
    public let objectKey: String
    public let fileURL: URL
    public let mimeType: String
    public let size: Int
    public let cachedAt: Date
}

public actor FileResourceCache {
    private struct Metadata: Codable, Sendable {
        let cacheKey: String
        let objectKey: String
        let fileName: String
        let mimeType: String
        let size: Int
        let cachedAt: Date
    }

    private let namespace: String
    private let rootURL: URL
    private let ttl: TimeInterval
    private let maxTotalBytes: Int64?
    private let fileManager: FileManager
    private let now: @Sendable () -> Date
    private let encoder = JSONEncoder()
    private let decoder = JSONDecoder()
    /// 轻量内存元信息索引与最近访问时间，避免列表滚动时每次 resolve 都读盘解析 JSON。
    private var metadataIndex: [String: Metadata] = [:]
    private var missingKeys: Set<String> = []
    private var lastAccess: [String: Date] = [:]

    public init(
        namespace: String,
        rootURL: URL? = nil,
        ttl: TimeInterval = 7 * 24 * 60 * 60,
        maxTotalBytes: Int64? = 500 * 1_048_576,
        fileManager: FileManager = .default,
        now: @escaping @Sendable () -> Date = Date.init
    ) {
        self.namespace = namespace
        self.rootURL = rootURL ?? fileManager.urls(for: .cachesDirectory, in: .userDomainMask)[0]
        self.ttl = ttl
        self.maxTotalBytes = maxTotalBytes
        self.fileManager = fileManager
        self.now = now
    }

    public func resolve(cacheKey: String, objectKey: String? = nil) throws -> CachedFileEntry? {
        let cacheKey = normalizedKey(cacheKey)
        guard !cacheKey.isEmpty else {
            return nil
        }
        guard let metadata = try readMetadata(cacheKey: cacheKey) else {
            return nil
        }
        if let objectKey, !objectKey.isEmpty, metadata.objectKey != objectKey {
            try remove(cacheKey: cacheKey)
            return nil
        }
        if now().timeIntervalSince(metadata.cachedAt) > ttl {
            try remove(cacheKey: cacheKey)
            return nil
        }

        let fileURL = filesDirectory.appendingPathComponent(metadata.fileName)
        guard fileManager.fileExists(atPath: fileURL.path) else {
            try removeMetadata(cacheKey: cacheKey)
            return nil
        }
        lastAccess[cacheKey] = now()
        return CachedFileEntry(
            cacheKey: metadata.cacheKey,
            objectKey: metadata.objectKey,
            fileURL: fileURL,
            mimeType: metadata.mimeType,
            size: metadata.size,
            cachedAt: metadata.cachedAt
        )
    }

    public func save(
        cacheKey: String,
        objectKey: String,
        data: Data,
        suggestedExtension: String? = nil,
        mimeType: String? = nil
    ) throws -> CachedFileEntry {
        let cacheKey = normalizedKey(cacheKey)
        let objectKey = normalizedKey(objectKey)
        guard !cacheKey.isEmpty, !objectKey.isEmpty else {
            throw RedCodeError.storage("Cache key and object key cannot be empty")
        }

        try ensureDirectories()
        let fileName = fileNameFor(cacheKey: cacheKey, objectKey: objectKey, suggestedExtension: suggestedExtension)
        let fileURL = filesDirectory.appendingPathComponent(fileName)
        if fileManager.fileExists(atPath: fileURL.path) {
            try fileManager.removeItem(at: fileURL)
        }
        try data.write(to: fileURL, options: [.atomic])

        let metadata = Metadata(
            cacheKey: cacheKey,
            objectKey: objectKey,
            fileName: fileName,
            mimeType: mimeType ?? "application/octet-stream",
            size: data.count,
            cachedAt: now()
        )
        try writeMetadata(metadata, cacheKey: cacheKey)
        lastAccess[cacheKey] = metadata.cachedAt
        evictIfNeeded()
        return CachedFileEntry(
            cacheKey: cacheKey,
            objectKey: objectKey,
            fileURL: fileURL,
            mimeType: metadata.mimeType,
            size: metadata.size,
            cachedAt: metadata.cachedAt
        )
    }

    public func saveFile(
        cacheKey: String,
        objectKey: String,
        sourceURL: URL,
        suggestedExtension: String? = nil,
        mimeType: String? = nil
    ) throws -> CachedFileEntry {
        let cacheKey = normalizedKey(cacheKey)
        let objectKey = normalizedKey(objectKey)
        guard !cacheKey.isEmpty, !objectKey.isEmpty else {
            throw RedCodeError.storage("Cache key and object key cannot be empty")
        }

        try ensureDirectories()
        let fallbackExtension = suggestedExtension ?? sourceURL.pathExtension
        let fileName = fileNameFor(cacheKey: cacheKey, objectKey: objectKey, suggestedExtension: fallbackExtension)
        let fileURL = filesDirectory.appendingPathComponent(fileName)
        if fileManager.fileExists(atPath: fileURL.path) {
            try fileManager.removeItem(at: fileURL)
        }
        try fileManager.copyItem(at: sourceURL, to: fileURL)
        let size = try fileSize(at: fileURL)
        let metadata = Metadata(
            cacheKey: cacheKey,
            objectKey: objectKey,
            fileName: fileName,
            mimeType: mimeType ?? "application/octet-stream",
            size: size,
            cachedAt: now()
        )
        try writeMetadata(metadata, cacheKey: cacheKey)
        lastAccess[cacheKey] = metadata.cachedAt
        evictIfNeeded()
        return CachedFileEntry(
            cacheKey: cacheKey,
            objectKey: objectKey,
            fileURL: fileURL,
            mimeType: metadata.mimeType,
            size: metadata.size,
            cachedAt: metadata.cachedAt
        )
    }

    public func remove(cacheKey: String) throws {
        let cacheKey = normalizedKey(cacheKey)
        guard !cacheKey.isEmpty else {
            return
        }
        if let metadata = try readMetadata(cacheKey: cacheKey) {
            let fileURL = filesDirectory.appendingPathComponent(metadata.fileName)
            if fileManager.fileExists(atPath: fileURL.path) {
                try fileManager.removeItem(at: fileURL)
            }
        }
        try removeMetadata(cacheKey: cacheKey)
    }

    public func clearAll() throws {
        metadataIndex.removeAll()
        missingKeys.removeAll()
        lastAccess.removeAll()
        let namespaceURL = namespaceDirectory
        if fileManager.fileExists(atPath: namespaceURL.path) {
            try fileManager.removeItem(at: namespaceURL)
        }
    }

    /// 全部缓存条目（019 FR-031 存储分类统计用）；元数据缺失或文件已不在的条目跳过。
    public func allEntries() -> [CachedFileEntry] {
        guard let names = try? fileManager.contentsOfDirectory(atPath: metadataDirectory.path) else { return [] }
        var entries: [CachedFileEntry] = []
        for name in names where name.hasSuffix(".json") {
            let url = metadataDirectory.appendingPathComponent(name)
            guard let data = try? Data(contentsOf: url),
                  let metadata = try? decoder.decode(Metadata.self, from: data) else { continue }
            let fileURL = filesDirectory.appendingPathComponent(metadata.fileName)
            guard fileManager.fileExists(atPath: fileURL.path) else { continue }
            let size = (try? fileSize(at: fileURL)) ?? metadata.size
            entries.append(CachedFileEntry(
                cacheKey: metadata.cacheKey,
                objectKey: metadata.objectKey,
                fileURL: fileURL,
                mimeType: metadata.mimeType,
                size: size,
                cachedAt: metadata.cachedAt
            ))
        }
        return entries
    }

    /// 缓存目录占用的总字节数（用于“清除缓存”显示大小）。
    public func totalSize() -> Int64 {
        guard let enumerator = fileManager.enumerator(
            at: filesDirectory,
            includingPropertiesForKeys: [.fileSizeKey, .isRegularFileKey]
        ) else { return 0 }
        var total: Int64 = 0
        for case let url as URL in enumerator {
            let values = try? url.resourceValues(forKeys: [.fileSizeKey, .isRegularFileKey])
            if values?.isRegularFile == true { total += Int64(values?.fileSize ?? 0) }
        }
        return total
    }

    private var namespaceDirectory: URL {
        rootURL.appendingPathComponent(namespace, isDirectory: true)
    }

    private var filesDirectory: URL {
        namespaceDirectory.appendingPathComponent("files", isDirectory: true)
    }

    private var metadataDirectory: URL {
        namespaceDirectory.appendingPathComponent("metadata", isDirectory: true)
    }

    private func ensureDirectories() throws {
        try fileManager.createDirectory(at: filesDirectory, withIntermediateDirectories: true)
        try fileManager.createDirectory(at: metadataDirectory, withIntermediateDirectories: true)
    }

    private func readMetadata(cacheKey: String) throws -> Metadata? {
        if let cached = metadataIndex[cacheKey] {
            return cached
        }
        if missingKeys.contains(cacheKey) {
            return nil
        }
        let metadataURL = metadataURL(cacheKey: cacheKey)
        guard fileManager.fileExists(atPath: metadataURL.path) else {
            missingKeys.insert(cacheKey)
            return nil
        }
        let data = try Data(contentsOf: metadataURL)
        let metadata = try decoder.decode(Metadata.self, from: data)
        metadataIndex[cacheKey] = metadata
        return metadata
    }

    private func writeMetadata(_ metadata: Metadata, cacheKey: String) throws {
        try ensureDirectories()
        let data = try encoder.encode(metadata)
        try data.write(to: metadataURL(cacheKey: cacheKey), options: [.atomic])
        metadataIndex[cacheKey] = metadata
        missingKeys.remove(cacheKey)
    }

    private func removeMetadata(cacheKey: String) throws {
        metadataIndex.removeValue(forKey: cacheKey)
        lastAccess.removeValue(forKey: cacheKey)
        missingKeys.insert(cacheKey)
        let metadataURL = metadataURL(cacheKey: cacheKey)
        if fileManager.fileExists(atPath: metadataURL.path) {
            try fileManager.removeItem(at: metadataURL)
        }
    }

    /// 超过 `maxTotalBytes` 时按 LRU（`lastAccess ?? cachedAt`）淘汰至 85% 水位，防止缓存无限膨胀。
    private func evictIfNeeded() {
        guard let maxTotalBytes, maxTotalBytes > 0 else { return }
        let current = totalSize()
        guard current > maxTotalBytes else { return }
        let target = (maxTotalBytes * 85) / 100
        var entries = allEntries().sorted {
            let ta = lastAccess[$0.cacheKey] ?? $0.cachedAt
            let tb = lastAccess[$1.cacheKey] ?? $1.cachedAt
            return ta < tb
        }
        var total = current
        for entry in entries {
            guard total > target else { break }
            try? remove(cacheKey: entry.cacheKey)
            total -= Int64(entry.size)
        }
        entries.removeAll()
    }

    private func metadataURL(cacheKey: String) -> URL {
        metadataDirectory.appendingPathComponent(safeName(cacheKey)).appendingPathExtension("json")
    }

    private func fileNameFor(
        cacheKey: String,
        objectKey: String,
        suggestedExtension: String?
    ) -> String {
        let ext = resolvedExtension(objectKey: objectKey, suggestedExtension: suggestedExtension)
        return "\(safeName(cacheKey)).\(ext)"
    }

    private func resolvedExtension(objectKey: String, suggestedExtension: String?) -> String {
        let candidates = [
            URL(string: objectKey)?.pathExtension,
            URL(fileURLWithPath: objectKey).pathExtension,
            suggestedExtension,
        ]

        for candidate in candidates {
            let normalized = candidate?
                .trimmingCharacters(in: CharacterSet(charactersIn: "."))
                .trimmingCharacters(in: .whitespacesAndNewlines)
            if let normalized, !normalized.isEmpty {
                return normalized
            }
        }
        return "bin"
    }

    private func safeName(_ value: String) -> String {
        let encoded = Data(value.utf8)
            .base64EncodedString()
            .replacingOccurrences(of: "+", with: "-")
            .replacingOccurrences(of: "/", with: "_")
            .replacingOccurrences(of: "=", with: "")
        // 兼容既有短文件名缓存；超长 key 改用 SHA-256，避免触及 APFS 255 字节文件名上限导致写盘失败。
        if encoded.utf8.count <= 180 {
            return encoded
        }
        let digest = SHA256.hash(data: Data(value.utf8))
        return "sha256-" + digest.map { String(format: "%02x", $0) }.joined()
    }

    private func normalizedKey(_ value: String) -> String {
        value.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    private func fileSize(at url: URL) throws -> Int {
        let attributes = try fileManager.attributesOfItem(atPath: url.path)
        return attributes[.size] as? Int ?? 0
    }
}
