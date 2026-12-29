import Foundation
import RedCodeCore

public protocol MediaAPIService: Sendable {
    func requestUserAvatarUpload(metadata: MediaUploadMetadata, token: String) async throws -> DirectUploadDescriptor
    func commitUserAvatarUpload(key: String, token: String) async throws -> MediaCommitResult
    func userAvatarDownloadURL(userID: String?, token: String, expiresInSeconds: Int) async throws -> URL?

    func requestRoomAvatarUpload(
        roomID: String,
        metadata: MediaUploadMetadata,
        token: String
    ) async throws -> DirectUploadDescriptor
    func commitRoomAvatarUpload(roomID: String, key: String, token: String) async throws -> MediaCommitResult
    func roomAvatarDownloadURL(roomID: String, token: String, expiresInSeconds: Int) async throws -> URL?

    func requestMessageAttachmentUpload(
        roomID: String,
        partType: MediaPartType,
        metadata: MediaUploadMetadata,
        token: String
    ) async throws -> DirectUploadDescriptor
    func commitMessageAttachmentUpload(
        roomID: String,
        key: String,
        metadata: MediaUploadMetadata,
        token: String
    ) async throws
    func messageAttachmentDownloadURL(
        roomID: String,
        key: String,
        token: String,
        expiresInSeconds: Int
    ) async throws -> URL?

    func upload(data: Data, using signature: DirectUploadSignature, defaultContentType: String?) async throws
    /// 带字节进度的直传；Task 取消会中止上传。默认实现忽略进度。
    func upload(
        data: Data,
        using signature: DirectUploadSignature,
        defaultContentType: String?,
        progress: (@Sendable (UploadProgress) -> Void)?
    ) async throws
    func download(from url: URL) async throws -> Data
    /// 流式下载到临时文件，避免大视频/大文件整块读入内存引发 OOM。调用方使用后须删除返回的临时文件。
    func downloadToFile(from url: URL) async throws -> URL

    /// 拉取服务端上传策略；不支持时返回 nil（调用方使用内置回退值）。
    func fetchUploadPolicy(token: String) async throws -> UploadPolicy?

    /// 从本地文件流式直传（不把整个文件读入内存）。默认实现读入 Data 后走 `upload(data:)`。
    func upload(
        fileURL: URL,
        using signature: DirectUploadSignature,
        defaultContentType: String?,
        progress: (@Sendable (UploadProgress) -> Void)?
    ) async throws
}

public extension MediaAPIService {
    func downloadToFile(from url: URL) async throws -> URL {
        let data = try await download(from: url)
        let tempURL = FileManager.default.temporaryDirectory
            .appendingPathComponent("rc-dl-\(UUID().uuidString)")
        try data.write(to: tempURL, options: [.atomic])
        return tempURL
    }
    func fetchUploadPolicy(token: String) async throws -> UploadPolicy? { nil }

    func upload(
        fileURL: URL,
        using signature: DirectUploadSignature,
        defaultContentType: String?,
        progress: (@Sendable (UploadProgress) -> Void)?
    ) async throws {
        try await upload(
            data: try Data(contentsOf: fileURL, options: .mappedIfSafe),
            using: signature,
            defaultContentType: defaultContentType,
            progress: progress
        )
    }

    func upload(
        data: Data,
        using signature: DirectUploadSignature,
        defaultContentType: String?,
        progress: (@Sendable (UploadProgress) -> Void)?
    ) async throws {
        try await upload(data: data, using: signature, defaultContentType: defaultContentType)
    }
}

public struct MediaAPIClient: MediaAPIService {
    let apiClient: APIClient
    let directTransport: any HTTPTransport

    public init(apiClient: APIClient, directTransport: any HTTPTransport = StallAwareUploadTransport()) {
        self.apiClient = apiClient
        self.directTransport = directTransport
    }

    public init(environment: RedCodeEnvironment, directTransport: any HTTPTransport = StallAwareUploadTransport()) {
        self.apiClient = APIClient(environment: environment)
        self.directTransport = directTransport
    }

    public func requestUserAvatarUpload(metadata: MediaUploadMetadata, token: String) async throws -> DirectUploadDescriptor {
        let response = try await apiClient.post(
            MediaAPIEndpoint.userAvatarDirectUpload,
            body: AvatarDirectUploadRequest(metadata: metadata),
            bearerToken: token,
            as: DirectUploadResponse.self
        )
        return try uploadDescriptor(from: response)
    }

    public func commitUserAvatarUpload(key: String, token: String) async throws -> MediaCommitResult {
        let response = try await apiClient.post(
            MediaAPIEndpoint.userAvatarCommit,
            body: AvatarCommitRequest(key: key),
            bearerToken: token,
            as: MediaCommitResponse.self
        )
        return MediaCommitResult(success: response.success, message: response.message, avatarURL: response.avatarURL)
    }

    public func userAvatarDownloadURL(
        userID: String?,
        token: String,
        expiresInSeconds: Int = 3_600
    ) async throws -> URL? {
        let response = try await apiClient.get(
            MediaAPIEndpoint.userAvatarDownloadURL(userID: userID, expiresInSeconds: expiresInSeconds),
            bearerToken: token,
            as: DownloadURLResponse.self
        )
        return response.success ? response.downloadURL : nil
    }

    public func requestRoomAvatarUpload(
        roomID: String,
        metadata: MediaUploadMetadata,
        token: String
    ) async throws -> DirectUploadDescriptor {
        let response = try await apiClient.post(
            MediaAPIEndpoint.roomAvatarDirectUpload(roomID: roomID),
            body: AvatarDirectUploadRequest(metadata: metadata),
            bearerToken: token,
            as: DirectUploadResponse.self
        )
        return try uploadDescriptor(from: response)
    }

    public func commitRoomAvatarUpload(roomID: String, key: String, token: String) async throws -> MediaCommitResult {
        let response = try await apiClient.post(
            MediaAPIEndpoint.roomAvatarCommit(roomID: roomID),
            body: AvatarCommitRequest(key: key),
            bearerToken: token,
            as: MediaCommitResponse.self
        )
        return MediaCommitResult(success: response.success, message: response.message, avatarURL: response.avatarURL)
    }

    public func roomAvatarDownloadURL(
        roomID: String,
        token: String,
        expiresInSeconds: Int = 3_600
    ) async throws -> URL? {
        let response = try await apiClient.get(
            MediaAPIEndpoint.roomAvatarDownloadURL(roomID: roomID, expiresInSeconds: expiresInSeconds),
            bearerToken: token,
            as: DownloadURLResponse.self
        )
        return response.success ? response.downloadURL : nil
    }

    public func requestMessageAttachmentUpload(
        roomID: String,
        partType: MediaPartType,
        metadata: MediaUploadMetadata,
        token: String
    ) async throws -> DirectUploadDescriptor {
        let response = try await apiClient.post(
            MediaAPIEndpoint.messageAttachmentSignature(roomID: roomID),
            body: MessageAttachmentSignatureRequest(partType: partType, metadata: metadata),
            bearerToken: token,
            as: DirectUploadResponse.self
        )
        return try uploadDescriptor(from: response)
    }

    public func commitMessageAttachmentUpload(
        roomID: String,
        key: String,
        metadata: MediaUploadMetadata,
        token: String
    ) async throws {
        let response = try await apiClient.post(
            MediaAPIEndpoint.messageAttachmentCommit(roomID: roomID),
            body: MessageAttachmentCommitRequest(key: key, metadata: metadata),
            bearerToken: token,
            as: MediaCommitResponse.self
        )
        guard response.success else {
            throw NetworkFailure(kind: .server, message: response.message)
        }
    }

    public func messageAttachmentDownloadURL(
        roomID: String,
        key: String,
        token: String,
        expiresInSeconds: Int = 600
    ) async throws -> URL? {
        let response = try await apiClient.get(
            MediaAPIEndpoint.messageAttachmentDownloadURL(
                roomID: roomID,
                key: key,
                expiresInSeconds: expiresInSeconds
            ),
            bearerToken: token,
            as: DownloadURLResponse.self
        )
        return response.success ? response.downloadURL : nil
    }

    public func fetchUploadPolicy(token: String) async throws -> UploadPolicy? {
        try await apiClient.get(MediaAPIEndpoint.uploadPolicy, bearerToken: token, as: UploadPolicy.self)
    }

    public func upload(
        fileURL: URL,
        using signature: DirectUploadSignature,
        defaultContentType: String? = nil,
        progress: (@Sendable (UploadProgress) -> Void)?
    ) async throws {
        guard let fileTransport = directTransport as? any FileUploadTransport else {
            try await upload(
                data: try Data(contentsOf: fileURL, options: .mappedIfSafe),
                using: signature,
                defaultContentType: defaultContentType,
                progress: progress
            )
            return
        }
        var request = URLRequest(url: signature.url)
        request.httpMethod = signature.method.rawValue
        for (name, value) in signature.headers {
            request.setValue(value, forHTTPHeaderField: name)
        }
        if let defaultContentType, !defaultContentType.isEmpty {
            request.setValue(request.value(forHTTPHeaderField: "Content-Type") ?? defaultContentType, forHTTPHeaderField: "Content-Type")
        }
        let response: HTTPURLResponse
        do {
            (_, response) = try await fileTransport.upload(for: request, fromFile: fileURL, progress: progress)
        } catch let error as NetworkFailure {
            throw error
        } catch {
            throw NetworkFailure.transport(error)
        }
        guard (200...299).contains(response.statusCode) else {
            throw NetworkFailure.http(
                statusCode: response.statusCode,
                message: NetworkFailure.objectStorageMessage(statusCode: response.statusCode)
            )
        }
    }

    public func upload(data: Data, using signature: DirectUploadSignature, defaultContentType: String? = nil) async throws {
        try await upload(data: data, using: signature, defaultContentType: defaultContentType, progress: nil)
    }

    public func upload(
        data: Data,
        using signature: DirectUploadSignature,
        defaultContentType: String? = nil,
        progress: (@Sendable (UploadProgress) -> Void)?
    ) async throws {
        var request = URLRequest(url: signature.url)
        request.httpMethod = signature.method.rawValue
        for (name, value) in signature.headers {
            request.setValue(value, forHTTPHeaderField: name)
        }
        if let defaultContentType, !defaultContentType.isEmpty {
            request.setValue(request.value(forHTTPHeaderField: "Content-Type") ?? defaultContentType, forHTTPHeaderField: "Content-Type")
        }

        let response: HTTPURLResponse
        if let progressTransport = directTransport as? any ProgressUploadTransport {
            do {
                (_, response) = try await progressTransport.upload(for: request, body: data, progress: progress)
            } catch let error as NetworkFailure {
                throw error
            } catch {
                throw NetworkFailure.transport(error)
            }
        } else {
            request.httpBody = data
            (_, response) = try await performDirectRequest(request)
        }
        guard (200...299).contains(response.statusCode) else {
            throw NetworkFailure.http(
                statusCode: response.statusCode,
                message: NetworkFailure.objectStorageMessage(statusCode: response.statusCode)
            )
        }
    }

    public func download(from url: URL) async throws -> Data {
        let (data, response) = try await performDirectRequest(URLRequest(url: url))
        guard (200...299).contains(response.statusCode) else {
            throw NetworkFailure.http(
                statusCode: response.statusCode,
                message: NetworkFailure.objectStorageMessage(statusCode: response.statusCode)
            )
        }
        return data
    }

    public func downloadToFile(from url: URL) async throws -> URL {
        let request = URLRequest(url: url)
        let session = URLSession(configuration: .ephemeral)
        defer { session.finishTasksAndInvalidate() }
        let (tempLocation, rawResponse): (URL, URLResponse)
        do {
            (tempLocation, rawResponse) = try await session.download(for: request)
        } catch let error as NetworkFailure {
            throw error
        } catch {
            throw NetworkFailure.transport(error)
        }
        guard let http = rawResponse as? HTTPURLResponse else {
            try? FileManager.default.removeItem(at: tempLocation)
            throw NetworkFailure(kind: .invalidResponse, message: "无效的下载响应")
        }
        guard (200...299).contains(http.statusCode) else {
            try? FileManager.default.removeItem(at: tempLocation)
            throw NetworkFailure.http(
                statusCode: http.statusCode,
                message: NetworkFailure.objectStorageMessage(statusCode: http.statusCode)
            )
        }
        let dest = FileManager.default.temporaryDirectory
            .appendingPathComponent("rc-dl-\(UUID().uuidString)")
        do {
            try FileManager.default.moveItem(at: tempLocation, to: dest)
        } catch {
            try? FileManager.default.removeItem(at: tempLocation)
            throw NetworkFailure.transport(error)
        }
        return dest
    }

    private func uploadDescriptor(from response: DirectUploadResponse) throws -> DirectUploadDescriptor {
        guard response.success else {
            throw NetworkFailure(kind: .server, message: response.message)
        }
        guard let key = response.key?.trimmingCharacters(in: .whitespacesAndNewlines), !key.isEmpty else {
            throw NetworkFailure(kind: .decoding, message: "上传签名响应缺少 key")
        }
        return DirectUploadDescriptor(key: key, signature: response.signature)
    }

    private func performDirectRequest(_ request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        do {
            return try await directTransport.data(for: request)
        } catch let error as NetworkFailure {
            throw error
        } catch {
            throw NetworkFailure.transport(error)
        }
    }
}
