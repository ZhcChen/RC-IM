import Foundation
#if canImport(Compression)
import Compression
#endif

/// 最小 ZIP 写出器（只用系统 `Compression` 的原始 DEFLATE，不引入第三方依赖）。
///
/// 只支持本模块的需要：少量文件、单个文件与总大小远小于 4 GB（日志总量上限 200 MB），无 ZIP64、无加密。
/// 文件名按 UTF-8（通用标志位 11）写入；压缩后反而变大时按 stored 写入。
public final class ZipArchiveWriter {
    private struct CentralEntry {
        let name: Data
        let crc: UInt32
        let compressedSize: UInt32
        let uncompressedSize: UInt32
        let method: UInt16
        let offset: UInt32
        let dosTime: UInt16
        let dosDate: UInt16
    }

    private let handle: FileHandle
    private var entries: [CentralEntry] = []
    private var offset: UInt64 = 0
    private let modified: Date
    private var finished = false

    /// 在 `url` 新建（覆盖）zip 文件。`modified` 写入各条目的修改时间。
    public init(url: URL, modified: Date = Date()) throws {
        let fileManager = FileManager.default
        if fileManager.fileExists(atPath: url.path) {
            try fileManager.removeItem(at: url)
        }
        guard fileManager.createFile(atPath: url.path, contents: nil) else {
            throw CocoaError(.fileWriteUnknown, userInfo: [NSFilePathErrorKey: url.path])
        }
        handle = try FileHandle(forWritingTo: url)
        self.modified = modified
    }

    deinit {
        if !finished { try? handle.close() }
    }

    /// 写入一个条目。
    public func add(name: String, data: Data) throws {
        precondition(!finished, "ZipArchiveWriter 已结束")
        let nameData = Data(name.utf8)
        let crc = CRC32.checksum(data)
        var method: UInt16 = 0
        var payload = data
        if let deflated = Self.deflate(data), deflated.count < data.count {
            method = 8
            payload = deflated
        }
        let (dosTime, dosDate) = Self.dosDateTime(modified)
        var header = Data()
        header.appendLE(UInt32(0x0403_4b50))
        header.appendLE(UInt16(20)) // version needed
        header.appendLE(UInt16(0x0800)) // UTF-8 文件名
        header.appendLE(method)
        header.appendLE(dosTime)
        header.appendLE(dosDate)
        header.appendLE(crc)
        header.appendLE(UInt32(payload.count))
        header.appendLE(UInt32(data.count))
        header.appendLE(UInt16(nameData.count))
        header.appendLE(UInt16(0))
        header.append(nameData)
        entries.append(CentralEntry(
            name: nameData,
            crc: crc,
            compressedSize: UInt32(payload.count),
            uncompressedSize: UInt32(data.count),
            method: method,
            offset: UInt32(offset),
            dosTime: dosTime,
            dosDate: dosDate
        ))
        try handle.write(contentsOf: header)
        try handle.write(contentsOf: payload)
        offset += UInt64(header.count + payload.count)
    }

    /// 写中央目录并关闭文件。
    public func finish() throws {
        guard !finished else { return }
        finished = true
        var directory = Data()
        for entry in entries {
            directory.appendLE(UInt32(0x0201_4b50))
            directory.appendLE(UInt16(0x0314)) // made by: Unix, 2.0
            directory.appendLE(UInt16(20))
            directory.appendLE(UInt16(0x0800))
            directory.appendLE(entry.method)
            directory.appendLE(entry.dosTime)
            directory.appendLE(entry.dosDate)
            directory.appendLE(entry.crc)
            directory.appendLE(entry.compressedSize)
            directory.appendLE(entry.uncompressedSize)
            directory.appendLE(UInt16(entry.name.count))
            directory.appendLE(UInt16(0)) // extra
            directory.appendLE(UInt16(0)) // comment
            directory.appendLE(UInt16(0)) // disk
            directory.appendLE(UInt16(0)) // internal attrs
            directory.appendLE(UInt32(0o100644) << 16) // external attrs: -rw-r--r--
            directory.appendLE(entry.offset)
            directory.append(entry.name)
        }
        var end = Data()
        end.appendLE(UInt32(0x0605_4b50))
        end.appendLE(UInt16(0))
        end.appendLE(UInt16(0))
        end.appendLE(UInt16(entries.count))
        end.appendLE(UInt16(entries.count))
        end.appendLE(UInt32(directory.count))
        end.appendLE(UInt32(offset))
        end.appendLE(UInt16(0))
        try handle.write(contentsOf: directory)
        try handle.write(contentsOf: end)
        try handle.close()
    }

    /// 原始 DEFLATE（RFC 1951）；不可用或失败时返回 nil。
    static func deflate(_ data: Data) -> Data? {
        #if canImport(Compression)
        guard !data.isEmpty else { return nil }
        let capacity = data.count + 1024
        var output = Data(count: capacity)
        let written = output.withUnsafeMutableBytes { (dst: UnsafeMutableRawBufferPointer) -> Int in
            data.withUnsafeBytes { (src: UnsafeRawBufferPointer) -> Int in
                guard let dstBase = dst.bindMemory(to: UInt8.self).baseAddress,
                      let srcBase = src.bindMemory(to: UInt8.self).baseAddress else { return 0 }
                // Apple 的 COMPRESSION_ZLIB 输出的是不带 zlib 头的原始 DEFLATE，正好是 ZIP method 8。
                return compression_encode_buffer(dstBase, capacity, srcBase, data.count, nil, COMPRESSION_ZLIB)
            }
        }
        guard written > 0 else { return nil }
        output.count = written
        return output
        #else
        return nil
        #endif
    }

    static func dosDateTime(_ date: Date) -> (UInt16, UInt16) {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = .current
        let c = calendar.dateComponents([.year, .month, .day, .hour, .minute, .second], from: date)
        let year = max(1980, c.year ?? 1980)
        let time = UInt16(((c.hour ?? 0) << 11) | ((c.minute ?? 0) << 5) | ((c.second ?? 0) / 2))
        let day = UInt16(((year - 1980) << 9) | ((c.month ?? 1) << 5) | (c.day ?? 1))
        return (time, day)
    }
}

/// ZIP 用的 CRC-32（IEEE 802.3，多项式 0xEDB88320）。
public enum CRC32 {
    private static let table: [UInt32] = (0..<256).map { index -> UInt32 in
        var value = UInt32(index)
        for _ in 0..<8 {
            value = (value & 1) != 0 ? (0xEDB8_8320 ^ (value >> 1)) : (value >> 1)
        }
        return value
    }

    public static func checksum(_ data: Data) -> UInt32 {
        var crc: UInt32 = 0xFFFF_FFFF
        table.withUnsafeBufferPointer { table in
            data.withUnsafeBytes { (bytes: UnsafeRawBufferPointer) in
                for byte in bytes {
                    crc = table[Int((crc ^ UInt32(byte)) & 0xFF)] ^ (crc >> 8)
                }
            }
        }
        return crc ^ 0xFFFF_FFFF
    }
}

private extension Data {
    mutating func appendLE<T: FixedWidthInteger>(_ value: T) {
        var little = value.littleEndian
        Swift.withUnsafeBytes(of: &little) { append(contentsOf: $0) }
    }
}
