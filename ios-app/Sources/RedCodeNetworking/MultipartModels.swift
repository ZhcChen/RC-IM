import Foundation

// MARK: - Endpoints

public extension MediaAPIEndpoint {
    static func messageAttachmentMultipartInitiate(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/rooms/\(roomID)/messages/attachments/multipart/initiate")
    }

    static func multipartSession(sessionID: String) -> APIEndpoint {
        APIEndpoint(method: .get, path: "/uploads/multipart/sessions/\(sessionID)")
    }

    static func multipartPartSignature(sessionID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/uploads/multipart/sessions/\(sessionID)/parts/signature")
    }

    static func multipartPartCommit(sessionID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/uploads/multipart/sessions/\(sessionID)/parts/commit")
    }

    static func multipartComplete(sessionID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/uploads/multipart/sessions/\(sessionID)/complete")
    }

    static func multipartAbort(sessionID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/uploads/multipart/sessions/\(sessionID)/abort")
    }
}

// MARK: - 领域模型

/// 分片上传初始化结果。`session == nil` 表示服务端按 hash 命中去重，直接复用 `key`，无需上传与 complete。
public struct MultipartInitiateResult: Equatable, Sendable {
    public struct Session: Equatable, Sendable {
        public let sessionID: String
        public let partSize: Int64
        public let totalParts: Int

        public init(sessionID: String, partSize: Int64, totalParts: Int) {
            self.sessionID = sessionID
            self.partSize = partSize
            self.totalParts = totalParts
        }
    }

    public let key: String
    public let session: Session?

    public init(key: String, session: Session?) {
        self.key = key
        self.session = session
    }
}

/// 服务端分片会话快照（GET /uploads/multipart/sessions/:id），用于断点续传。
public struct MultipartSessionSnapshot: Equatable, Sendable {
    /// 0=进行中；其余为已结束（完成/中止）。
    public let status: Int
    public let objectKey: String
    public let partSize: Int64
    public let totalParts: Int
    /// 服务端已记录的分片 etag（part_number -> etag）。
    public let uploadedParts: [Int: String]

    public init(status: Int, objectKey: String, partSize: Int64, totalParts: Int, uploadedParts: [Int: String]) {
        self.status = status
        self.objectKey = objectKey
        self.partSize = partSize
        self.totalParts = totalParts
        self.uploadedParts = uploadedParts
    }

    public var isActive: Bool { status == 0 }
}

public struct MultipartCompletedPart: Equatable, Sendable {
    public let partNumber: Int
    public let etag: String

    public init(partNumber: Int, etag: String) {
        self.partNumber = partNumber
        self.etag = etag
    }
}

// MARK: - 传输 DTO

struct MultipartInitiateRequest: Encodable, Sendable {
    let partType: MediaPartType
    let purpose: String?
    let filename: String?
    let contentType: String?
    let fileSize: Int64
    let hashValue: String?
    let hashAlgorithm: Int?

    init(partType: MediaPartType, metadata: MediaUploadMetadata) {
        self.partType = partType
        self.purpose = metadata.purpose
        self.filename = metadata.fileName
        self.contentType = metadata.contentType
        self.fileSize = metadata.fileSize
        self.hashValue = metadata.hashValue
        self.hashAlgorithm = metadata.hashAlgorithm
    }

    private enum CodingKeys: String, CodingKey {
        case partType = "part_type"
        case purpose
        case filename
        case contentType = "content_type"
        case fileSize = "file_size"
        case hashValue = "hash_value"
        case hashAlgorithm = "hash_alg"
    }
}

struct MultipartInitiateResponse: Decodable, Sendable {
    let success: Bool
    let message: String
    let key: String?
    let sessionID: String?
    let partSize: Int64?
    let totalParts: Int?

    private enum CodingKeys: String, CodingKey {
        case success, message, key
        case sessionID = "session_id"
        case partSize = "part_size"
        case totalParts = "total_parts"
    }
}

struct MultipartSessionResponse: Decodable, Sendable {
    struct Info: Decodable, Sendable {
        let objectKey: String
        let partSize: Int64
        let totalParts: Int
        let status: Int
        let uploadedParts: [Int: String]

        private enum CodingKeys: String, CodingKey {
            case objectKey = "object_key"
            case partSize = "part_size"
            case totalParts = "total_parts"
            case status
            case uploadedParts = "uploaded_parts"
        }

        init(from decoder: Decoder) throws {
            let container = try decoder.container(keyedBy: CodingKeys.self)
            objectKey = try container.decode(String.self, forKey: .objectKey)
            partSize = try container.decode(Int64.self, forKey: .partSize)
            totalParts = try container.decode(Int.self, forKey: .totalParts)
            status = try container.decode(Int.self, forKey: .status)
            // uploaded_parts 是 {"1": "etag", ...}；空会话可能是 {} 或 null。
            let raw = (try? container.decodeIfPresent([String: String].self, forKey: .uploadedParts)) ?? nil
            var parts: [Int: String] = [:]
            for (key, value) in raw ?? [:] {
                if let number = Int(key), number > 0, !value.isEmpty { parts[number] = value }
            }
            uploadedParts = parts
        }
    }

    let success: Bool
    let message: String
    let session: Info?
}

struct MultipartPartSignatureRequest: Encodable, Sendable {
    let partNumber: Int
    private enum CodingKeys: String, CodingKey { case partNumber = "part_number" }
}

struct MultipartPartSignatureResponse: Decodable, Sendable {
    let success: Bool
    let message: String
    let signature: DirectUploadSignature?
}

struct MultipartPartCommitRequest: Encodable, Sendable {
    let partNumber: Int
    let etag: String
    private enum CodingKeys: String, CodingKey {
        case partNumber = "part_number"
        case etag
    }
}

struct MultipartCompleteRequest: Encodable, Sendable {
    struct Part: Encodable, Sendable {
        let partNumber: Int
        let etag: String
        private enum CodingKeys: String, CodingKey {
            case partNumber = "part_number"
            case etag
        }
    }

    let parts: [Part]
}

struct MultipartSimpleResponse: Decodable, Sendable {
    let success: Bool
    let message: String
}
