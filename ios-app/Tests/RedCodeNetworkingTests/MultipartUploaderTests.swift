import Foundation
import XCTest
@testable import RedCodeNetworking

/// 假后端：记录调用、并发度、读片大小，并按分片注入失败。
final class FakeMultipartBackend: MultipartUploadBackend, @unchecked Sendable {
    private let lock = NSLock()
    var partSize: Int64
    var initiateResult: MultipartInitiateResult?
    var initiateError: Error?
    var sessions: [String: MultipartSessionSnapshot] = [:]
    /// 每个分片依次要抛的错误（消费一个抛一个）。
    var partFailures: [Int: [Error]] = [:]
    var completeFailures: [Error] = []
    var uploadDelay: UInt64 = 5_000_000

    private(set) var initiateCount = 0
    private(set) var signatureCalls: [Int] = []
    private(set) var uploadedParts: [Int] = []
    private(set) var committedParts: [Int: String] = [:]
    private(set) var completedParts: [MultipartCompletedPart]?
    private(set) var abortedSessions: [String] = []
    private(set) var maxConcurrent = 0
    private(set) var maxPartBytes = 0
    private(set) var uploadStarted = 0
    private var inFlight = 0

    init(partSize: Int64 = 8 * 1_048_576, totalSize: Int64) {
        self.partSize = partSize
        let total = Int((totalSize + partSize - 1) / partSize)
        initiateResult = MultipartInitiateResult(
            key: "messages/room/files_abc.zip",
            session: .init(sessionID: "session-1", partSize: partSize, totalParts: total)
        )
    }

    private func sync<T>(_ body: () -> T) -> T {
        lock.lock(); defer { lock.unlock() }
        return body()
    }

    func initiateMultipart(roomID: String, partType: MediaPartType, metadata: MediaUploadMetadata, token: String) async throws -> MultipartInitiateResult {
        let (error, result) = sync { () -> (Error?, MultipartInitiateResult?) in
            initiateCount += 1
            return (initiateError, initiateResult)
        }
        if let error { throw error }
        return result!
    }

    func multipartSession(sessionID: String, token: String) async throws -> MultipartSessionSnapshot {
        guard let session = sync({ sessions[sessionID] }) else {
            throw NetworkFailure(kind: .notFound, message: "none", statusCode: 404)
        }
        return session
    }

    func multipartPartSignature(sessionID: String, partNumber: Int, token: String) async throws -> DirectUploadSignature {
        sync { signatureCalls.append(partNumber) }
        return DirectUploadSignature(url: URL(string: "https://store.test/part/\(partNumber)")!)
    }

    func uploadMultipartPart(data: Data, using signature: DirectUploadSignature, progress: (@Sendable (UploadProgress) -> Void)?) async throws -> String {
        let number = Int(signature.url.lastPathComponent)!
        let failure = sync { () -> Error? in
            uploadStarted += 1
            inFlight += 1
            maxConcurrent = max(maxConcurrent, inFlight)
            maxPartBytes = max(maxPartBytes, data.count)
            return partFailures[number]?.isEmpty == false ? partFailures[number]!.removeFirst() : nil
        }
        defer { sync { inFlight -= 1 } }
        progress?(UploadProgress(sent: Int64(data.count / 2), total: Int64(data.count)))
        try await Task.sleep(nanoseconds: uploadDelay)
        if let failure { throw failure }
        progress?(UploadProgress(sent: Int64(data.count), total: Int64(data.count)))
        sync { uploadedParts.append(number) }
        return "\"etag-\(number)\""
    }

    func commitMultipartPart(sessionID: String, partNumber: Int, etag: String, token: String) async throws {
        sync { committedParts[partNumber] = etag }
    }

    func completeMultipart(sessionID: String, parts: [MultipartCompletedPart], token: String) async throws {
        let failure = sync { () -> Error? in
            let failure = completeFailures.isEmpty ? nil : completeFailures.removeFirst()
            if failure == nil { completedParts = parts }
            return failure
        }
        if let failure { throw failure }
    }

    func abortMultipart(sessionID: String, token: String) async throws {
        sync { abortedSessions.append(sessionID) }
    }
}

final class SleepRecorder: @unchecked Sendable {
    private let lock = NSLock()
    private(set) var delays: [TimeInterval] = []
    func record(_ value: TimeInterval) { lock.lock(); delays.append(value); lock.unlock() }
}

final class ProgressRecorder: @unchecked Sendable {
    private let lock = NSLock()
    private(set) var values: [UploadProgress] = []
    func record(_ value: UploadProgress) { lock.lock(); values.append(value); lock.unlock() }
}

func makeTestFile(megabytes: Int, extraBytes: Int = 0) throws -> URL {
    let url = FileManager.default.temporaryDirectory.appendingPathComponent("mp-\(UUID().uuidString).bin")
    FileManager.default.createFile(atPath: url.path, contents: nil)
    let handle = try FileHandle(forWritingTo: url)
    defer { try? handle.close() }
    var chunk = Data(count: 1_048_576)
    for index in 0..<chunk.count { chunk[index] = UInt8(truncatingIfNeeded: index &* 31 &+ 7) }
    for _ in 0..<megabytes { try handle.write(contentsOf: chunk) }
    if extraBytes > 0 { try handle.write(contentsOf: chunk.prefix(extraBytes)) }
    return url
}

final class MultipartUploaderTests: XCTestCase {
    private var files: [URL] = []

    override func tearDown() {
        files.forEach { try? FileManager.default.removeItem(at: $0) }
        files = []
        super.tearDown()
    }

    private func request(file url: URL, size: Int64) -> MultipartUploadRequest {
        MultipartUploadRequest(
            accountID: "u1", roomID: "room", partType: .file, fileURL: url,
            metadata: MediaUploadMetadata(
                fileName: "a.zip", contentType: "application/zip", fileSize: size,
                hashValue: "hash-\(size)", hashAlgorithm: 2
            ),
            token: "t"
        )
    }

    private func uploader(
        _ backend: FakeMultipartBackend,
        store: any MultipartResumeStoring = InMemoryMultipartResumeStore(),
        sleeps: SleepRecorder = SleepRecorder(),
        configuration: MultipartUploadConfiguration = MultipartUploadConfiguration(progressInterval: 0)
    ) -> MultipartUploader {
        MultipartUploader(backend: backend, store: store, configuration: configuration, sleeper: { sleeps.record($0) })
    }

    func testHappyPathUploadsAllPartsConcurrentlyWithMonotonicProgress() async throws {
        let size: Int64 = 40 * 1_048_576 + 123
        let url = try makeTestFile(megabytes: 40, extraBytes: 123); files.append(url)
        let backend = FakeMultipartBackend(totalSize: size)
        let store = InMemoryMultipartResumeStore()
        let progress = ProgressRecorder()
        let outcome = try await uploader(backend, store: store).upload(request(file: url, size: size)) { progress.record($0) }

        XCTAssertEqual(outcome, .uploaded(key: "messages/room/files_abc.zip"))
        XCTAssertEqual(backend.completedParts?.map(\.partNumber), [1, 2, 3, 4, 5, 6])
        XCTAssertEqual(backend.completedParts?.first?.etag, "\"etag-1\"")
        XCTAssertEqual(backend.committedParts.count, 6)
        XCTAssertLessThanOrEqual(backend.maxConcurrent, 3)
        XCTAssertGreaterThan(backend.maxConcurrent, 1, "应真正并发")
        XCTAssertLessThanOrEqual(backend.maxPartBytes, 8 * 1_048_576, "单片不得超过 part_size")
        let sent = progress.values.map(\.sent)
        XCTAssertEqual(sent, sent.sorted(), "进度必须单调不减")
        XCTAssertEqual(progress.values.last, UploadProgress(sent: size, total: size))
        XCTAssertTrue(progress.values.allSatisfy { $0.total == size && $0.sent <= size })
        XCTAssertNil(store.load(id: MultipartResumeID.make(accountID: "u1", roomID: "room", metadata: request(file: url, size: size).metadata)))
        XCTAssertTrue(backend.abortedSessions.isEmpty)
    }

    func testPartRetriesWithExponentialBackoffAndFreshSignature() async throws {
        let size: Int64 = 20 * 1_048_576
        let url = try makeTestFile(megabytes: 20); files.append(url)
        let backend = FakeMultipartBackend(totalSize: size)
        backend.partFailures[2] = [NetworkFailure(kind: .timeout, message: "t"), NetworkFailure(kind: .server, message: "s", statusCode: 503)]
        let sleeps = SleepRecorder()
        _ = try await uploader(backend, sleeps: sleeps).upload(request(file: url, size: size), progress: nil)
        XCTAssertEqual(sleeps.delays, [0.6, 1.2])
        XCTAssertEqual(backend.signatureCalls.filter { $0 == 2 }.count, 3, "每次重试都重新取签名")
        XCTAssertEqual(Set(backend.uploadedParts), [1, 2, 3])
    }

    func testRetriesExhaustedKeepsSessionForResume() async throws {
        let size: Int64 = 20 * 1_048_576
        let url = try makeTestFile(megabytes: 20); files.append(url)
        let backend = FakeMultipartBackend(totalSize: size)
        backend.partFailures[2] = Array(repeating: NetworkFailure(kind: .offline, message: "off"), count: 4)
        let store = InMemoryMultipartResumeStore()
        let sleeps = SleepRecorder()
        do {
            _ = try await uploader(backend, store: store, sleeps: sleeps).upload(request(file: url, size: size), progress: nil)
            XCTFail("应失败")
        } catch let error as NetworkFailure {
            XCTAssertEqual(error.kind, .offline)
        }
        XCTAssertEqual(sleeps.delays, [0.6, 1.2, 2.4], "最多重试 3 次")
        XCTAssertTrue(backend.abortedSessions.isEmpty, "非取消失败不应 abort，保留续传")
        let id = MultipartResumeID.make(accountID: "u1", roomID: "room", metadata: request(file: url, size: size).metadata)
        XCTAssertEqual(store.load(id: id)?.sessionID, "session-1")
    }

    func testNonRetryableClientErrorFailsImmediately() async throws {
        let size: Int64 = 20 * 1_048_576
        let url = try makeTestFile(megabytes: 20); files.append(url)
        let backend = FakeMultipartBackend(totalSize: size)
        backend.partFailures[1] = [NetworkFailure.http(statusCode: 400, message: "bad")]
        let sleeps = SleepRecorder()
        do {
            _ = try await uploader(backend, sleeps: sleeps).upload(request(file: url, size: size), progress: nil)
            XCTFail("应失败")
        } catch let error as NetworkFailure {
            XCTAssertEqual(error.statusCode, 400)
        }
        XCTAssertTrue(sleeps.delays.isEmpty)
    }

    func testExpiredSignature403ResignsImmediatelyWithoutBackoff() async throws {
        let size: Int64 = 20 * 1_048_576
        let url = try makeTestFile(megabytes: 20); files.append(url)
        let backend = FakeMultipartBackend(totalSize: size)
        backend.partFailures[3] = [NetworkFailure.http(statusCode: 403, message: "expired")]
        let sleeps = SleepRecorder()
        _ = try await uploader(backend, sleeps: sleeps).upload(request(file: url, size: size), progress: nil)
        XCTAssertTrue(sleeps.delays.isEmpty)
        XCTAssertEqual(backend.signatureCalls.filter { $0 == 3 }.count, 2)
    }

    func testCancellationAbortsSessionAndClearsResumeRecord() async throws {
        let size: Int64 = 40 * 1_048_576
        let url = try makeTestFile(megabytes: 40); files.append(url)
        let backend = FakeMultipartBackend(totalSize: size)
        backend.uploadDelay = 30_000_000_000
        let store = InMemoryMultipartResumeStore()
        let up = uploader(backend, store: store)
        let req = request(file: url, size: size)
        let task = Task { try await up.upload(req, progress: nil) }
        while backend.uploadStarted == 0 { try await Task.sleep(nanoseconds: 5_000_000) }
        task.cancel()
        do {
            _ = try await task.value
            XCTFail("应被取消")
        } catch {
            XCTAssertTrue(error is CancellationError || (error as? NetworkFailure)?.kind == .cancelled)
        }
        for _ in 0..<100 where backend.abortedSessions.isEmpty { try await Task.sleep(nanoseconds: 10_000_000) }
        XCTAssertEqual(backend.abortedSessions, ["session-1"])
        XCTAssertNil(store.load(id: MultipartResumeID.make(accountID: "u1", roomID: "room", metadata: req.metadata)))
        XCTAssertNil(backend.completedParts)
    }

    func testResumeSkipsAlreadyConfirmedParts() async throws {
        let size: Int64 = 40 * 1_048_576
        let url = try makeTestFile(megabytes: 40); files.append(url)
        let backend = FakeMultipartBackend(totalSize: size)
        let store = InMemoryMultipartResumeStore()
        let req = request(file: url, size: size)
        let id = MultipartResumeID.make(accountID: "u1", roomID: "room", metadata: req.metadata)
        // 模拟上次进程被杀：本地有记录，服务端已记录 1、2、3 片。
        store.save(MultipartResumeRecord(sessionID: "session-1", key: "messages/room/files_abc.zip", fileSize: size, partSize: 8 * 1_048_576, totalParts: 5), id: id)
        backend.sessions["session-1"] = MultipartSessionSnapshot(
            status: 0, objectKey: "messages/room/files_abc.zip", partSize: 8 * 1_048_576, totalParts: 5,
            uploadedParts: [1: "\"old-1\"", 2: "\"old-2\"", 3: "\"old-3\""]
        )
        let progress = ProgressRecorder()
        let outcome = try await uploader(backend, store: store).upload(req) { progress.record($0) }
        XCTAssertEqual(outcome, .uploaded(key: "messages/room/files_abc.zip"))
        XCTAssertEqual(backend.initiateCount, 0)
        XCTAssertEqual(Set(backend.uploadedParts), [4, 5], "只补传缺失分片")
        XCTAssertEqual(backend.completedParts?.map(\.etag), ["\"old-1\"", "\"old-2\"", "\"old-3\"", "\"etag-4\"", "\"etag-5\""])
        XCTAssertGreaterThanOrEqual(progress.values.first(where: { $0.sent > 0 })?.sent ?? 0, 24 * 1_048_576, "续传起点应直接跳到已确认字节")
    }

    func testResumeWithEndedSessionStartsFresh() async throws {
        let size: Int64 = 20 * 1_048_576
        let url = try makeTestFile(megabytes: 20); files.append(url)
        let backend = FakeMultipartBackend(totalSize: size)
        let store = InMemoryMultipartResumeStore()
        let req = request(file: url, size: size)
        let id = MultipartResumeID.make(accountID: "u1", roomID: "room", metadata: req.metadata)
        store.save(MultipartResumeRecord(sessionID: "dead", key: "old", fileSize: size, partSize: 8 * 1_048_576, totalParts: 3), id: id)
        backend.sessions["dead"] = MultipartSessionSnapshot(status: 2, objectKey: "old", partSize: 8 * 1_048_576, totalParts: 3, uploadedParts: [:])
        let outcome = try await uploader(backend, store: store).upload(req, progress: nil)
        XCTAssertEqual(backend.initiateCount, 1)
        XCTAssertEqual(outcome, .uploaded(key: "messages/room/files_abc.zip"))
    }

    func testDeduplicatedInitiateSkipsUpload() async throws {
        let size: Int64 = 20 * 1_048_576
        let url = try makeTestFile(megabytes: 20); files.append(url)
        let backend = FakeMultipartBackend(totalSize: size)
        backend.initiateResult = MultipartInitiateResult(key: "messages/room/existing.zip", session: nil)
        let outcome = try await uploader(backend).upload(request(file: url, size: size), progress: nil)
        XCTAssertEqual(outcome, .deduplicated(key: "messages/room/existing.zip"))
        XCTAssertTrue(backend.signatureCalls.isEmpty)
    }

    func testInitiate404ReportsUnsupportedForFallback() async throws {
        let size: Int64 = 20 * 1_048_576
        let url = try makeTestFile(megabytes: 20); files.append(url)
        let backend = FakeMultipartBackend(totalSize: size)
        backend.initiateError = NetworkFailure.http(statusCode: 404, message: "nf")
        do {
            _ = try await uploader(backend).upload(request(file: url, size: size), progress: nil)
            XCTFail("应失败")
        } catch {
            XCTAssertEqual(error as? MultipartUploadError, .unsupported)
        }
    }

    func testOversizedServerPartSizeIsRejectedToKeepMemoryBounded() async throws {
        let size: Int64 = 20 * 1_048_576
        let url = try makeTestFile(megabytes: 20); files.append(url)
        let backend = FakeMultipartBackend(partSize: 128 * 1_048_576, totalSize: size)
        backend.initiateResult = MultipartInitiateResult(key: "k", session: .init(sessionID: "s", partSize: 128 * 1_048_576, totalParts: 1))
        do {
            _ = try await uploader(backend).upload(request(file: url, size: size), progress: nil)
            XCTFail("应失败")
        } catch {
            guard case .invalidPlan = error as? MultipartUploadError else { return XCTFail("\(error)") }
        }
        XCTAssertTrue(backend.uploadedParts.isEmpty)
    }

    func testCompleteResponseLostIsTreatedAsSuccessWhenSessionCompleted() async throws {
        let size: Int64 = 20 * 1_048_576
        let url = try makeTestFile(megabytes: 20); files.append(url)
        let backend = FakeMultipartBackend(totalSize: size)
        backend.completeFailures = [NetworkFailure.http(statusCode: 400, message: "已结束")]
        backend.sessions["session-1"] = MultipartSessionSnapshot(status: 1, objectKey: "k", partSize: 8 * 1_048_576, totalParts: 3, uploadedParts: [:])
        let outcome = try await uploader(backend).upload(request(file: url, size: size), progress: nil)
        XCTAssertEqual(outcome, .uploaded(key: "messages/room/files_abc.zip"))
    }

    func testFilePartReaderReadsExactSlicesAndRejectsTruncation() throws {
        let url = try makeTestFile(megabytes: 3, extraBytes: 10); files.append(url)
        let total = 3 * 1_048_576 + 10
        let first = try MultipartFilePartReader.read(fileURL: url, offset: 0, length: 1_048_576)
        XCTAssertEqual(first.count, 1_048_576)
        XCTAssertEqual(first[0], 7)
        let last = try MultipartFilePartReader.read(fileURL: url, offset: Int64(3 * 1_048_576), length: 10)
        XCTAssertEqual(last.count, 10)
        XCTAssertEqual(last[0], 7)
        XCTAssertThrowsError(try MultipartFilePartReader.read(fileURL: url, offset: Int64(total - 5), length: 100))
    }

    func testThresholdAndResumeIDs() {
        let up = MultipartUploader(backend: FakeMultipartBackend(totalSize: 1))
        XCTAssertFalse(up.shouldUseMultipart(fileSize: 8 * 1_048_576))
        XCTAssertTrue(up.shouldUseMultipart(fileSize: 8 * 1_048_576 + 1))
        let m = MediaUploadMetadata(fileName: "a", contentType: "x", fileSize: 10, hashValue: "h")
        XCTAssertNotEqual(MultipartResumeID.make(accountID: "a", roomID: "r1", metadata: m), MultipartResumeID.make(accountID: "a", roomID: "r2", metadata: m))
        XCTAssertNotEqual(MultipartResumeID.make(accountID: "a", roomID: "r1", metadata: m), MultipartResumeID.make(accountID: "b", roomID: "r1", metadata: m))
    }

    func testBackoffIsExponentialAndCapped() {
        let up = MultipartUploader(backend: FakeMultipartBackend(totalSize: 1))
        XCTAssertEqual(up.backoff(1), 0.6, accuracy: 0.001)
        XCTAssertEqual(up.backoff(2), 1.2, accuracy: 0.001)
        XCTAssertEqual(up.backoff(3), 2.4, accuracy: 0.001)
        XCTAssertEqual(up.backoff(10), 8, accuracy: 0.001)
    }
}

final class UploadProgressThrottleTests: XCTestCase {
    final class Clock: @unchecked Sendable {
        var now: TimeInterval = 0
    }

    func testThrottleLimitsEmissionRateButAlwaysEmitsCompletionAndFlush() {
        let clock = Clock()
        let recorder = ProgressRecorder()
        let throttle = UploadProgressThrottle(interval: 0.08, clock: { clock.now }) { recorder.record($0) }
        // 1 秒内 1000 次回调 -> 理论上限约 13 次。
        for i in 0..<1000 {
            clock.now = Double(i) / 1000
            throttle.report(UploadProgress(sent: Int64(i), total: 100_000))
        }
        XCTAssertLessThanOrEqual(recorder.values.count, 14)
        XCTAssertGreaterThanOrEqual(recorder.values.count, 10)
        throttle.flush()
        XCTAssertEqual(recorder.values.last?.sent, 999, "flush 放行被压住的最后一次")
        throttle.report(UploadProgress(sent: 100_000, total: 100_000))
        XCTAssertEqual(recorder.values.last?.fraction, 1)
    }

    func testOutOfOrderReportsNeverMoveBackwards() {
        let clock = Clock()
        let recorder = ProgressRecorder()
        let throttle = UploadProgressThrottle(interval: 0.08, clock: { clock.now }) { recorder.record($0) }
        throttle.report(UploadProgress(sent: 50, total: 100))
        clock.now = 1
        throttle.report(UploadProgress(sent: 40, total: 100))
        XCTAssertEqual(recorder.values.map(\.sent), [50], "落后于已投递值的报告被丢弃")
        throttle.report(UploadProgress(sent: 70, total: 100))
        throttle.report(UploadProgress(sent: 90, total: 100))
        throttle.report(UploadProgress(sent: 80, total: 100))
        throttle.flush()
        XCTAssertEqual(recorder.values.map(\.sent), [50, 70, 90], "被压住的较大值不会被晚到的较小值覆盖")
        throttle.report(UploadProgress(sent: 100, total: 100))
        throttle.report(UploadProgress(sent: 60, total: 100))
        XCTAssertEqual(recorder.values.map(\.sent), [50, 70, 90, 100])
    }

    func testConcurrentReportersDeliverMonotonicProgress() {
        // 复现并发分片：值在账本锁内单调算出，离开锁后多线程乱序到达节流器。
        for _ in 0..<20 {
            let total: Int64 = 8 * 1_000
            let ledger = MultipartProgressLedger(total: total)
            let recorder = ProgressRecorder()
            let throttle = UploadProgressThrottle(interval: 0) { recorder.record($0) }
            DispatchQueue.concurrentPerform(iterations: 8) { part in
                for sent in stride(from: Int64(1), through: 1_000, by: 1) {
                    if let value = ledger.update(part: part, sent: sent) {
                        throttle.report(UploadProgress(sent: value, total: total))
                    }
                }
            }
            let sent = recorder.values.map(\.sent)
            XCTAssertEqual(sent, sent.sorted(), "进度必须单调不减")
            XCTAssertEqual(sent.last, total)
        }
    }
}

final class MultipartLedgerTests: XCTestCase {
    func testLedgerNeverGoesBackwardsOnRetryReset() {
        let ledger = MultipartProgressLedger(total: 100)
        XCTAssertEqual(ledger.update(part: 1, sent: 30), 30)
        XCTAssertEqual(ledger.update(part: 2, sent: 20), 50)
        ledger.reset(part: 2)
        XCTAssertNil(ledger.update(part: 2, sent: 10), "重试从 0 重新发送，总进度不回退")
        XCTAssertEqual(ledger.update(part: 2, sent: 40), 70)
        XCTAssertEqual(ledger.confirm(part: 2, bytes: 50), 80)
        XCTAssertEqual(ledger.confirm(part: 1, bytes: 50), 100)
        XCTAssertNil(ledger.update(part: 1, sent: 50), "已确认分片不再计在途")
    }
}
