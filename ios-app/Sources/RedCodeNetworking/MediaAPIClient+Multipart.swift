import Foundation

extension MediaAPIClient: MultipartUploadBackend {
    public func initiateMultipart(
        roomID: String,
        partType: MediaPartType,
        metadata: MediaUploadMetadata,
        token: String
    ) async throws -> MultipartInitiateResult {
        let response = try await apiClient.post(
            MediaAPIEndpoint.messageAttachmentMultipartInitiate(roomID: roomID),
            body: MultipartInitiateRequest(partType: partType, metadata: metadata),
            bearerToken: token,
            as: MultipartInitiateResponse.self
        )
        guard response.success else { throw NetworkFailure(kind: .server, message: response.message) }
        guard let key = response.key?.trimmingCharacters(in: .whitespacesAndNewlines), !key.isEmpty else {
            throw NetworkFailure(kind: .decoding, message: "分片初始化响应缺少 key")
        }
        guard let sessionID = response.sessionID, !sessionID.isEmpty else {
            // 无 session_id：hash 去重命中，直接复用对象。
            return MultipartInitiateResult(key: key, session: nil)
        }
        guard let partSize = response.partSize, partSize > 0, let totalParts = response.totalParts, totalParts > 0 else {
            throw NetworkFailure(kind: .decoding, message: "分片初始化响应缺少 part_size/total_parts")
        }
        return MultipartInitiateResult(
            key: key,
            session: .init(sessionID: sessionID, partSize: partSize, totalParts: totalParts)
        )
    }

    public func multipartSession(sessionID: String, token: String) async throws -> MultipartSessionSnapshot {
        let response = try await apiClient.get(
            MediaAPIEndpoint.multipartSession(sessionID: sessionID),
            bearerToken: token,
            as: MultipartSessionResponse.self
        )
        guard response.success, let info = response.session else {
            throw NetworkFailure(kind: .notFound, message: response.message)
        }
        return MultipartSessionSnapshot(
            status: info.status, objectKey: info.objectKey, partSize: info.partSize,
            totalParts: info.totalParts, uploadedParts: info.uploadedParts
        )
    }

    public func multipartPartSignature(sessionID: String, partNumber: Int, token: String) async throws -> DirectUploadSignature {
        let response = try await apiClient.post(
            MediaAPIEndpoint.multipartPartSignature(sessionID: sessionID),
            body: MultipartPartSignatureRequest(partNumber: partNumber),
            bearerToken: token,
            as: MultipartPartSignatureResponse.self
        )
        guard response.success, let signature = response.signature else {
            throw NetworkFailure(kind: .server, message: response.message)
        }
        return signature
    }

    public func uploadMultipartPart(
        data: Data,
        using signature: DirectUploadSignature,
        progress: (@Sendable (UploadProgress) -> Void)?
    ) async throws -> String {
        var request = URLRequest(url: signature.url)
        request.httpMethod = signature.method.rawValue
        for (name, value) in signature.headers {
            request.setValue(value, forHTTPHeaderField: name)
        }
        let response: HTTPURLResponse
        do {
            if let transport = directTransport as? any ProgressUploadTransport {
                (_, response) = try await transport.upload(for: request, body: data, progress: progress)
            } else {
                request.httpBody = data
                (_, response) = try await directTransport.data(for: request)
            }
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
        guard let etag = response.value(forHTTPHeaderField: "ETag")?.trimmingCharacters(in: .whitespacesAndNewlines),
              !etag.isEmpty else {
            throw MultipartUploadError.missingETag
        }
        return etag
    }

    public func commitMultipartPart(sessionID: String, partNumber: Int, etag: String, token: String) async throws {
        let response = try await apiClient.post(
            MediaAPIEndpoint.multipartPartCommit(sessionID: sessionID),
            body: MultipartPartCommitRequest(partNumber: partNumber, etag: etag),
            bearerToken: token,
            as: MultipartSimpleResponse.self
        )
        guard response.success else { throw NetworkFailure(kind: .server, message: response.message) }
    }

    public func completeMultipart(sessionID: String, parts: [MultipartCompletedPart], token: String) async throws {
        let response = try await apiClient.post(
            MediaAPIEndpoint.multipartComplete(sessionID: sessionID),
            body: MultipartCompleteRequest(parts: parts.map { .init(partNumber: $0.partNumber, etag: $0.etag) }),
            bearerToken: token,
            as: MultipartSimpleResponse.self
        )
        guard response.success else { throw NetworkFailure(kind: .server, message: response.message) }
    }

    public func abortMultipart(sessionID: String, token: String) async throws {
        _ = try await apiClient.post(
            MediaAPIEndpoint.multipartAbort(sessionID: sessionID),
            bearerToken: token,
            as: MultipartSimpleResponse.self
        )
    }
}
