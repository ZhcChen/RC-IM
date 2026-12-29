import Foundation

/// 服务端附件上传策略（GET /system/upload-policy）。客户端以服务端返回值为准，
/// 拉取失败时使用与服务端默认值一致的内置回退值（单文件均 100MB / 单条消息总计 1024MB）。
public struct UploadPolicy: Decodable, Equatable, Sendable {
    public let maxTotalSizeMB: Int
    public let maxAttachmentsPerMessage: Int
    public let maxSizeMBByPartType: [String: Int]
    public let mimeByPartType: [String: [String]]

    public init(
        maxTotalSizeMB: Int,
        maxAttachmentsPerMessage: Int,
        maxSizeMBByPartType: [String: Int],
        mimeByPartType: [String: [String]] = [:]
    ) {
        self.maxTotalSizeMB = maxTotalSizeMB
        self.maxAttachmentsPerMessage = maxAttachmentsPerMessage
        self.maxSizeMBByPartType = maxSizeMBByPartType
        self.mimeByPartType = mimeByPartType
    }

    /// 内置回退值：与服务端新默认上限同步。
    public static let fallback = UploadPolicy(
        maxTotalSizeMB: 1_024,
        maxAttachmentsPerMessage: -1,
        maxSizeMBByPartType: ["image": 100, "video": 100, "audio": 100, "file": 100]
    )

    private enum CodingKeys: String, CodingKey {
        case maxTotalSizeMB = "max_total_size_mb"
        case maxAttachmentsPerMessage = "max_attachments_per_message"
        case maxSizeMBByPartType = "max_size_mb_by_part_type"
        case mimeByPartType = "mime_by_part_type"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        let base = UploadPolicy.fallback
        maxTotalSizeMB = try container.decodeIfPresent(Int.self, forKey: .maxTotalSizeMB) ?? base.maxTotalSizeMB
        maxAttachmentsPerMessage = try container.decodeIfPresent(Int.self, forKey: .maxAttachmentsPerMessage)
            ?? base.maxAttachmentsPerMessage
        var sizes = base.maxSizeMBByPartType
        let remote = try container.decodeIfPresent([String: Int].self, forKey: .maxSizeMBByPartType) ?? [:]
        for (key, value) in remote where value > 0 {
            sizes[key] = value
        }
        maxSizeMBByPartType = sizes
        mimeByPartType = try container.decodeIfPresent([String: [String]].self, forKey: .mimeByPartType) ?? [:]
    }

    /// 某类附件的单文件上限（MB）。
    public func maxSizeMB(for partType: MediaPartType) -> Int {
        maxSizeMBByPartType[partType.rawValue] ?? UploadPolicy.fallback.maxSizeMBByPartType[partType.rawValue] ?? 0
    }

    public func maxBytes(for partType: MediaPartType) -> Int64 {
        Int64(maxSizeMB(for: partType)) * 1_048_576
    }

    /// 本地预检：返回第一个违规项；通过返回 nil。`items` 为 (类型, 字节数)。
    public func violation(for items: [(partType: MediaPartType, size: Int64)]) -> UploadPolicyViolation? {
        if maxAttachmentsPerMessage >= 0, items.count > maxAttachmentsPerMessage {
            return .tooManyAttachments(maxCount: maxAttachmentsPerMessage)
        }
        var total: Int64 = 0
        for item in items {
            total += item.size
            if item.size > maxBytes(for: item.partType) {
                return .fileTooLarge(partType: item.partType, maxMB: maxSizeMB(for: item.partType))
            }
        }
        if maxTotalSizeMB > 0, total > Int64(maxTotalSizeMB) * 1_048_576 {
            return .totalTooLarge(maxMB: maxTotalSizeMB)
        }
        return nil
    }
}

public enum UploadPolicyViolation: Equatable, Sendable {
    case fileTooLarge(partType: MediaPartType, maxMB: Int)
    case totalTooLarge(maxMB: Int)
    case tooManyAttachments(maxCount: Int)
    /// E2EE 附件需整体加密，限制在内存可承受的大小内。
    case encryptedFileTooLarge(maxMB: Int)
}

/// 本地预检失败，携带违规项，由 UI 层本地化。
public struct UploadPolicyViolationError: Error, Equatable, Sendable {
    public let violation: UploadPolicyViolation

    public init(_ violation: UploadPolicyViolation) {
        self.violation = violation
    }
}
