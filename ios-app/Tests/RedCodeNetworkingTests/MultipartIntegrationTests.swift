import CryptoKit
import Foundation
import XCTest
@testable import RedCodeCore
@testable import RedCodeNetworking

/// 本地假对象存储：按流读取每个分片的请求体并只保留 SHA-256 与字节数（不在内存累积），
/// 验证真实 `MediaAPIClient` + `StallAwareUploadTransport` + `MultipartUploader` 链路。
final class FakeObjectStoreProtocol: URLProtocol, @unchecked Sendable {
    nonisolated(unsafe) static var lock = NSLock()
    nonisolated(unsafe) static var parts: [Int: (sha: String, bytes: Int64)] = [:]
    /// 前 N 次对 `failPart` 返回 503（模拟弱网/服务抖动）。
    nonisolated(unsafe) static var failPart: Int?
    nonisolated(unsafe) static var failuresRemaining = 0
    nonisolated(unsafe) static var putCount = 0

    static func reset() {
        lock.lock(); defer { lock.unlock() }
        parts = [:]; failPart = nil; failuresRemaining = 0; putCount = 0
    }

    override class func canInit(with request: URLRequest) -> Bool { request.url?.host == "cos.test" }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }

    override func startLoading() {
        let number = Int(request.url!.lastPathComponent) ?? 0
        var hasher = SHA256()
        var total: Int64 = 0
        if let stream = request.httpBodyStream {
            stream.open()
            defer { stream.close() }
            var buffer = [UInt8](repeating: 0, count: 64 * 1024)
            while stream.hasBytesAvailable {
                let read = stream.read(&buffer, maxLength: buffer.count)
                if read <= 0 { break }
                hasher.update(bufferPointer: UnsafeRawBufferPointer(start: buffer, count: read))
                total += Int64(read)
            }
        } else if let body = request.httpBody {
            hasher.update(data: body)
            total = Int64(body.count)
        }
        let sha = hasher.finalize().map { String(format: "%02x", $0) }.joined()
        Self.lock.lock()
        Self.putCount += 1
        let shouldFail = Self.failPart == number && Self.failuresRemaining > 0
        if shouldFail { Self.failuresRemaining -= 1 } else { Self.parts[number] = (sha, total) }
        Self.lock.unlock()
        let status = shouldFail ? 503 : 200
        let headers = shouldFail ? [:] : ["ETag": "\"\(sha.prefix(32))\""]
        let response = HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: headers)!
        client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
        client?.urlProtocolDidFinishLoading(self)
    }

    override func stopLoading() {}
}

/// 假 API：把分片相关接口翻译成 JSON 响应。
final class FakeMultipartAPITransport: HTTPTransport, @unchecked Sendable {
    private let lock = NSLock()
    private(set) var calls: [String] = []
    private(set) var completedBody: Data?
    let partSize: Int64
    let fileSize: Int64

    init(fileSize: Int64, partSize: Int64) {
        self.fileSize = fileSize
        self.partSize = partSize
    }

    private func storeCompleted(_ body: Data?) {
        lock.lock(); completedBody = body; lock.unlock()
    }

    private func record(_ call: String) {
        lock.lock(); calls.append(call); lock.unlock()
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        let path = request.url!.path
        record("\(request.httpMethod ?? "GET") \(path)")
        let total = (fileSize + partSize - 1) / partSize
        let json: String
        if path.hasSuffix("/multipart/initiate") {
            json = #"{"success":true,"message":"ok","key":"messages/r/files_x.zip","session_id":"sess-1","part_size":\#(partSize),"total_parts":\#(total)}"#
        } else if path.hasSuffix("/parts/signature") {
            let body = try JSONSerialization.jsonObject(with: request.httpBody ?? Data()) as? [String: Int]
            let n = body?["part_number"] ?? 0
            json = #"{"success":true,"message":"ok","signature":{"url":"https://cos.test/upload/\#(n)","method":"PUT","headers":{"Content-Type":"application/zip"},"key":"messages/r/files_x.zip"}}"#
        } else if path.hasSuffix("/complete") {
            storeCompleted(request.httpBody)
            json = #"{"success":true,"message":"ok"}"#
        } else {
            json = #"{"success":true,"message":"ok"}"#
        }
        let response = HTTPURLResponse(url: request.url!, statusCode: 200, httpVersion: nil, headerFields: nil)!
        return (Data(json.utf8), response)
    }
}

func currentPhysFootprintBytes() -> Int64 {
    var info = task_vm_info_data_t()
    var count = mach_msg_type_number_t(MemoryLayout<task_vm_info_data_t>.size / MemoryLayout<integer_t>.size)
    let result = withUnsafeMutablePointer(to: &info) {
        $0.withMemoryRebound(to: integer_t.self, capacity: Int(count)) {
            task_info(mach_task_self_, task_flavor_t(TASK_VM_INFO), $0, &count)
        }
    }
    return result == KERN_SUCCESS ? Int64(info.phys_footprint) : 0
}

final class MultipartIntegrationTests: XCTestCase {
    private func makeClient(fileSize: Int64, partSize: Int64) throws -> (MediaAPIClient, FakeMultipartAPITransport) {
        let api = FakeMultipartAPITransport(fileSize: fileSize, partSize: partSize)
        let configuration = URLSessionConfiguration.ephemeral
        configuration.protocolClasses = [FakeObjectStoreProtocol.self]
        let client = MediaAPIClient(
            apiClient: APIClient(environment: .simulatorDevelopment(), transport: api, requestLog: nil),
            directTransport: StallAwareUploadTransport(configuration: configuration)
        )
        return (client, api)
    }

    private func expectedPartDigests(fileURL: URL, partSize: Int, total: Int64) throws -> [Int: String] {
        var digests: [Int: String] = [:]
        let handle = try FileHandle(forReadingFrom: fileURL)
        defer { try? handle.close() }
        var number = 1
        var remaining = total
        while remaining > 0 {
            let length = Int(min(Int64(partSize), remaining))
            var hasher = SHA256()
            var left = length
            while left > 0 {
                let chunk = try handle.read(upToCount: min(left, 1_048_576))!
                hasher.update(data: chunk)
                left -= chunk.count
            }
            digests[number] = hasher.finalize().map { String(format: "%02x", $0) }.joined()
            remaining -= Int64(length)
            number += 1
        }
        return digests
    }

    /// 100MB 级数据：经真实 URLSession 栈上传到假对象存储；校验每片内容、并发、进度，并断言内存不随文件大小增长。
    func testHundredMegabyteUploadStreamsPartsWithBoundedMemoryAndCorrectContent() async throws {
        FakeObjectStoreProtocol.reset()
        let partSize: Int64 = 8 * 1_048_576
        let url = try makeTestFile(megabytes: 100, extraBytes: 4_321)
        defer { try? FileManager.default.removeItem(at: url) }
        let fileSize: Int64 = 100 * 1_048_576 + 4_321
        let (client, api) = try makeClient(fileSize: fileSize, partSize: partSize)
        let expected = try expectedPartDigests(fileURL: url, partSize: Int(partSize), total: fileSize)

        let uploader = MultipartUploader(backend: client, store: InMemoryMultipartResumeStore())
        let progress = ProgressRecorder()
        let baseline = currentPhysFootprintBytes()
        let peak = PeakSampler()
        let sampler = Task {
            while !Task.isCancelled {
                peak.observe(currentPhysFootprintBytes())
                try? await Task.sleep(nanoseconds: 10_000_000)
            }
        }
        let outcome = try await uploader.upload(
            MultipartUploadRequest(
                accountID: "u", roomID: "r", partType: .file, fileURL: url,
                metadata: MediaUploadMetadata(fileName: "big.zip", contentType: "application/zip", fileSize: fileSize, hashValue: "h100", hashAlgorithm: 2),
                token: "t"
            )
        ) { progress.record($0) }
        sampler.cancel()

        XCTAssertEqual(outcome, .uploaded(key: "messages/r/files_x.zip"))
        XCTAssertEqual(FakeObjectStoreProtocol.parts.count, 13)
        for (number, digest) in expected {
            XCTAssertEqual(FakeObjectStoreProtocol.parts[number]?.sha, digest, "第 \(number) 片内容必须与文件对应切片一致")
        }
        XCTAssertEqual(FakeObjectStoreProtocol.parts.values.map(\.bytes).reduce(0, +), fileSize)
        XCTAssertEqual(FakeObjectStoreProtocol.parts[13]?.bytes, fileSize - 12 * partSize)

        let sent = progress.values.map(\.sent)
        XCTAssertEqual(sent, sent.sorted())
        XCTAssertEqual(progress.values.last?.sent, fileSize)
        XCTAssertLessThanOrEqual(sent.count, 400, "节流后回调数应远小于 URLSession 原始 tick 数")

        let growth = peak.max - baseline
        XCTAssertLessThan(growth, 90 * 1_048_576, "峰值内存增长 \(growth / 1_048_576)MB 不应接近整文件 100MB")
        print("MULTIPART_100MB peakGrowthMB=\(growth / 1_048_576) progressCallbacks=\(sent.count)")

        let calls = api.calls
        XCTAssertEqual(calls.first, "POST /rooms/r/messages/attachments/multipart/initiate")
        XCTAssertEqual(calls.last, "POST /uploads/multipart/sessions/sess-1/complete")
        XCTAssertEqual(calls.filter { $0.hasSuffix("/parts/commit") }.count, 13)
        let body = try XCTUnwrap(api.completedBody)
        let parts = try XCTUnwrap((try JSONSerialization.jsonObject(with: body) as? [String: Any])?["parts"] as? [[String: Any]])
        XCTAssertEqual(parts.map { $0["part_number"] as? Int }, Array(1...13))
    }

    func testTransient503OnOnePartIsRetriedAndStillCompletes() async throws {
        FakeObjectStoreProtocol.reset()
        FakeObjectStoreProtocol.failPart = 2
        FakeObjectStoreProtocol.failuresRemaining = 2
        let partSize: Int64 = 8 * 1_048_576
        let url = try makeTestFile(megabytes: 20)
        defer { try? FileManager.default.removeItem(at: url) }
        let fileSize: Int64 = 20 * 1_048_576
        let (client, _) = try makeClient(fileSize: fileSize, partSize: partSize)
        let uploader = MultipartUploader(
            backend: client,
            configuration: MultipartUploadConfiguration(baseBackoff: 0.01, maxBackoff: 0.05),
            sleeper: { _ in }
        )
        let outcome = try await uploader.upload(
            MultipartUploadRequest(
                accountID: "u", roomID: "r", partType: .file, fileURL: url,
                metadata: MediaUploadMetadata(fileName: "a.zip", contentType: "application/zip", fileSize: fileSize),
                token: "t"
            ),
            progress: nil
        )
        XCTAssertEqual(outcome.key, "messages/r/files_x.zip")
        XCTAssertEqual(FakeObjectStoreProtocol.parts.count, 3)
        XCTAssertEqual(FakeObjectStoreProtocol.putCount, 5, "3 片 + 2 次失败重试")
    }

    func testMediaAPIClientDecodesSessionUploadedPartsMapAndEmptyObject() async throws {
        let transport = SessionTransport(body: #"{"success":true,"message":"ok","session":{"session_id":"s","object_key":"k","part_size":8388608,"total_parts":3,"status":0,"uploaded_parts":{"1":"\"e1\"","3":"\"e3\""}}}"#)
        let client = MediaAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport, requestLog: nil))
        let snapshot = try await client.multipartSession(sessionID: "s", token: "t")
        XCTAssertEqual(snapshot.uploadedParts, [1: "\"e1\"", 3: "\"e3\""])
        XCTAssertTrue(snapshot.isActive)

        let empty = SessionTransport(body: #"{"success":true,"message":"ok","session":{"session_id":"s","object_key":"k","part_size":1,"total_parts":1,"status":1,"uploaded_parts":{}}}"#)
        let emptySnapshot = try await MediaAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: empty, requestLog: nil))
            .multipartSession(sessionID: "s", token: "t")
        XCTAssertEqual(emptySnapshot.uploadedParts, [:])
        XCTAssertFalse(emptySnapshot.isActive)
    }
}

private struct SessionTransport: HTTPTransport {
    let body: String
    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        (Data(body.utf8), HTTPURLResponse(url: request.url!, statusCode: 200, httpVersion: nil, headerFields: nil)!)
    }
}

final class PeakSampler: @unchecked Sendable {
    private let lock = NSLock()
    private var value: Int64 = 0
    var max: Int64 { lock.lock(); defer { lock.unlock() }; return value }
    func observe(_ sample: Int64) { lock.lock(); value = Swift.max(value, sample); lock.unlock() }
}
