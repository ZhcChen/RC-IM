import CryptoKit
import Foundation
import XCTest
@testable import RedCodeCore
@testable import RedCodeNetworking

/// 真实后端 + 真实对象存储的上传 E2E（默认跳过）。
///
/// 开启：`RED_CODE_IOS_LIVE_UPLOAD=1`；账号文件 `RED_CODE_IOS_LIVE_ACCOUNT_FILE`（默认 /tmp/and-test-account，
/// 内容为一行“用户名 密码”，不入仓库）；API 地址 `RED_CODE_IOS_LIVE_API`（默认生产环境2）；
/// 大小（MB，逗号分隔）`RED_CODE_IOS_LIVE_UPLOAD_SIZES`（默认 5,30,100）；`RED_CODE_IOS_LIVE_FORCE_SINGLE=1` 强制单次 PUT 做对照。
/// 只做 上传 + attachments/commit + 下载校验大小，不发送消息；上传的对象留在对象存储，由服务端过期清理策略处理。
final class LiveUploadE2ETests: XCTestCase {
    /// 包装真实后端，统计分片并发度与回调。
    private final class InstrumentedBackend: MultipartUploadBackend, @unchecked Sendable {
        let inner: MediaAPIClient
        private let lock = NSLock()
        private var inFlight = 0
        private(set) var maxConcurrent = 0
        private(set) var partPuts = 0
        private(set) var retriedParts = 0
        private(set) var partBytes: [Int] = []

        init(_ inner: MediaAPIClient) { self.inner = inner }

        private func enter(bytes: Int) {
            lock.lock(); defer { lock.unlock() }
            inFlight += 1; partPuts += 1
            maxConcurrent = max(maxConcurrent, inFlight)
            partBytes.append(bytes)
        }

        private func leave() { lock.lock(); inFlight -= 1; lock.unlock() }

        func initiateMultipart(roomID: String, partType: MediaPartType, metadata: MediaUploadMetadata, token: String) async throws -> MultipartInitiateResult {
            try await inner.initiateMultipart(roomID: roomID, partType: partType, metadata: metadata, token: token)
        }
        func multipartSession(sessionID: String, token: String) async throws -> MultipartSessionSnapshot {
            try await inner.multipartSession(sessionID: sessionID, token: token)
        }
        func multipartPartSignature(sessionID: String, partNumber: Int, token: String) async throws -> DirectUploadSignature {
            try await inner.multipartPartSignature(sessionID: sessionID, partNumber: partNumber, token: token)
        }
        func uploadMultipartPart(data: Data, using signature: DirectUploadSignature, progress: (@Sendable (UploadProgress) -> Void)?) async throws -> String {
            enter(bytes: data.count)
            defer { leave() }
            return try await inner.uploadMultipartPart(data: data, using: signature, progress: progress)
        }
        func commitMultipartPart(sessionID: String, partNumber: Int, etag: String, token: String) async throws {
            try await inner.commitMultipartPart(sessionID: sessionID, partNumber: partNumber, etag: etag, token: token)
        }
        func completeMultipart(sessionID: String, parts: [MultipartCompletedPart], token: String) async throws {
            try await inner.completeMultipart(sessionID: sessionID, parts: parts, token: token)
        }
        func abortMultipart(sessionID: String, token: String) async throws {
            try await inner.abortMultipart(sessionID: sessionID, token: token)
        }
    }

    private final class Samples: @unchecked Sendable {
        private let lock = NSLock()
        private(set) var values: [UploadProgress] = []
        func add(_ value: UploadProgress) { lock.lock(); values.append(value); lock.unlock() }
    }

    private func credentials() throws -> (String, String) {
        let path = ProcessInfo.processInfo.environment["RED_CODE_IOS_LIVE_ACCOUNT_FILE"] ?? "/tmp/and-test-account"
        let text = try String(contentsOfFile: path, encoding: .utf8)
        let fields = text.split(whereSeparator: { $0.isWhitespace }).map(String.init)
        guard fields.count >= 2 else { throw XCTSkip("账号文件需为“用户名 密码”") }
        return (fields[0], fields[1])
    }

    /// 随机内容（每次不同，避免命中服务端 hash 去重），流式写盘并同时计算 SHA-256。
    private func makeRandomFile(megabytes: Int) throws -> (URL, String) {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("live-\(megabytes)mb-\(UUID().uuidString).zip")
        FileManager.default.createFile(atPath: url.path, contents: nil)
        let handle = try FileHandle(forWritingTo: url)
        defer { try? handle.close() }
        var hasher = SHA256()
        for _ in 0..<megabytes {
            var chunk = Data(count: 1_048_576)
            chunk.withUnsafeMutableBytes { buffer in
                _ = SecRandomCopyBytes(kSecRandomDefault, buffer.count, buffer.baseAddress!)
            }
            try handle.write(contentsOf: chunk)
            hasher.update(data: chunk)
        }
        return (url, hasher.finalize().map { String(format: "%02x", $0) }.joined())
    }

    func testLiveUploadFiveThirtyHundredMegabytes() async throws {
        guard ProcessInfo.processInfo.environment["RED_CODE_IOS_LIVE_UPLOAD"] == "1" else {
            throw XCTSkip("设置 RED_CODE_IOS_LIVE_UPLOAD=1 以对真实后端运行上传 E2E")
        }
        let apiBase = ProcessInfo.processInfo.environment["RED_CODE_IOS_LIVE_API"] ?? "https://redcode-im-api.imchatly.com"
        let sizes = (ProcessInfo.processInfo.environment["RED_CODE_IOS_LIVE_UPLOAD_SIZES"] ?? "5,30,100")
            .split(separator: ",").compactMap { Int($0.trimmingCharacters(in: .whitespaces)) }
        let environment = try RedCodeEnvironment(
            kind: .release,
            apiBaseURL: URL(string: apiBase)!,
            webSocketURL: URL(string: apiBase.replacingOccurrences(of: "https", with: "wss").replacingOccurrences(of: "http", with: "ws") + "/ws")!
        )
        let (username, password) = try credentials()
        let session = try await AuthAPIClient(environment: environment).login(username: username, password: password)
        let token = session.token
        let chats = try await ChatAPIClient(environment: environment).fetchChats(token: token)
        let room = try XCTUnwrap(chats.first { $0.roomType == .favorite } ?? chats.first { $0.displayName.contains("Grupo QA") })
        let media = MediaAPIClient(environment: environment)
        let policy = try await media.fetchUploadPolicy(token: token)
        print("LIVE_UPLOAD policy file=\(policy?.maxSizeMB(for: .file) ?? -1)MB total=\(policy?.maxTotalSizeMB ?? -1)MB room=\(room.roomType.rawValue)")

        for megabytes in sizes {
            let (url, sha) = try makeRandomFile(megabytes: megabytes)
            defer { try? FileManager.default.removeItem(at: url) }
            let size = Int64(megabytes) * 1_048_576
            if let limit = policy?.maxBytes(for: .file), size > limit {
                print("LIVE_UPLOAD skip \(megabytes)MB: 超过服务端单文件上限 \(limit / 1_048_576)MB")
                continue
            }
            let metadata = MediaUploadMetadata(
                fileName: "live-upload-\(megabytes)mb.zip", contentType: "application/zip",
                fileSize: size, hashValue: sha, hashAlgorithm: 2
            )
            let samples = Samples()
            let started = Date()
            var mode = "single-put"
            var key = ""
            var concurrency = 1
            var parts = 1
            let backend = InstrumentedBackend(media)
            let uploader = MultipartUploader(
                backend: backend,
                store: FileMultipartResumeStore(directory: FileManager.default.temporaryDirectory.appendingPathComponent("live-resume-\(UUID().uuidString)"))
            )
            if uploader.shouldUseMultipart(fileSize: size), ProcessInfo.processInfo.environment["RED_CODE_IOS_LIVE_FORCE_SINGLE"] != "1" {
                mode = "multipart"
                let outcome = try await uploader.upload(
                    MultipartUploadRequest(accountID: session.user.id, roomID: room.roomID, partType: .file, fileURL: url, metadata: metadata, token: token),
                    progress: { samples.add($0) }
                )
                key = outcome.key
                concurrency = backend.maxConcurrent
                parts = backend.partPuts
            } else {
                let descriptor = try await media.requestMessageAttachmentUpload(roomID: room.roomID, partType: .file, metadata: metadata, token: token)
                key = descriptor.key
                if let signature = descriptor.signature {
                    try await media.upload(fileURL: url, using: signature, defaultContentType: metadata.contentType, progress: { samples.add($0) })
                }
            }
            try await media.commitMessageAttachmentUpload(roomID: room.roomID, key: key, metadata: metadata, token: token)
            let elapsed = Date().timeIntervalSince(started)

            // 进度单调不减，且最终为 100%。
            let sent = samples.values.map(\.sent)
            XCTAssertEqual(sent, sent.sorted(), "\(megabytes)MB 进度必须单调")
            if mode == "multipart" {
                XCTAssertEqual(samples.values.last?.sent, size)
                XCTAssertGreaterThan(concurrency, 1, "应出现分片并发")
                XCTAssertLessThanOrEqual(concurrency, 3)
                XCTAssertLessThanOrEqual(backend.partBytes.max() ?? 0, 16 * 1_048_576)
            }

            // 下载校验：签名下载 URL 的 Range 请求返回总大小。
            let download = try await media.messageAttachmentDownloadURL(roomID: room.roomID, key: key, token: token, expiresInSeconds: 300)
            var request = URLRequest(url: try XCTUnwrap(download))
            request.setValue("bytes=0-0", forHTTPHeaderField: "Range")
            let (_, response) = try await URLSession.shared.data(for: request)
            let http = try XCTUnwrap(response as? HTTPURLResponse)
            let total = http.value(forHTTPHeaderField: "Content-Range")?.split(separator: "/").last.flatMap { Int64($0) }
            XCTAssertEqual(total ?? http.expectedContentLength, size, "\(megabytes)MB 服务端对象大小应一致")

            let mbps = Double(megabytes) / elapsed
            print(String(
                format: "LIVE_UPLOAD size=%dMB mode=%@ seconds=%.2f throughput=%.2fMB/s (%.1fMbps) maxConcurrentParts=%d partPuts=%d progressCallbacks=%d monotonic=%@ key=%@",
                megabytes, mode, elapsed, mbps, mbps * 8, concurrency, parts, samples.values.count,
                sent == sent.sorted() ? "yes" : "no", key
            ))
        }
    }

    /// 清理模拟器验收在 Grupo QA 留下的测试消息：只删除本账号、附件名为验收素材的消息（`RED_CODE_IOS_LIVE_CLEANUP=1`）。
    func testLiveCleanupAcceptanceMessages() async throws {
        guard ProcessInfo.processInfo.environment["RED_CODE_IOS_LIVE_CLEANUP"] == "1" else {
            throw XCTSkip("设置 RED_CODE_IOS_LIVE_CLEANUP=1 以清理验收消息")
        }
        let apiBase = "https://redcode-im-api.imchatly.com"
        let environment = try RedCodeEnvironment(
            kind: .release, apiBaseURL: URL(string: apiBase)!, webSocketURL: URL(string: "wss://redcode-im-api.imchatly.com/ws")!
        )
        let (username, password) = try credentials()
        let session = try await AuthAPIClient(environment: environment).login(username: username, password: password)
        let chat = ChatAPIClient(environment: environment)
        let allChats = try await chat.fetchChats(token: session.token)
        let room = try XCTUnwrap(allChats.first { $0.displayName.contains("Grupo QA") })
        let messages = try await chat.loadMessages(roomID: room.roomID, token: session.token, limit: 60, beforeID: nil, sinceID: nil)
        let names = ["acc-upload-60mb.zip", "acc-upload-3mb.pdf", "sample-video.mp4"]
        var deleted = 0
        for message in messages where message.senderID == session.user.id && !message.isDeleted {
            let matches = message.attachments.contains { attachment in
                let name = attachment.name ?? ""
                return names.contains(name) || name.hasPrefix("photo-")
            }
            if matches {
                _ = try await chat.deleteMessage(roomID: room.roomID, messageID: message.id, token: session.token)
                deleted += 1
            }
        }
        print("LIVE_CLEANUP deleted=\(deleted)")
    }
}
