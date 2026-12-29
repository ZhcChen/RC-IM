import XCTest
import RedCodeCore
import RedCodeNetworking
@testable import RedCodeFeatures

final class CrashReportingTests: XCTestCase {
    private var directory: URL!
    private let info = ClientDeviceInfo(
        platform: "ios", appVersion: "1.2.0", buildNumber: "34", osVersion: "17.4.1", hardwareModel: "iPhone15,2"
    )

    override func setUpWithError() throws {
        directory = FileManager.default.temporaryDirectory.appendingPathComponent("crash-tests-\(UUID().uuidString)")
    }

    override func tearDownWithError() throws {
        try? FileManager.default.removeItem(at: directory)
    }

    // MARK: 脱敏

    func testRedactorStripsCredentialsAndPersonalData() {
        let text = """
        Authorization: Bearer abc.def.ghi
        GET https://h.example.com/a?token=SECRET&page=2&signature=SIG
        jwt eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0NTY3ODkwIn0.sig_part_1
        mail alice@example.com phone +86 138 0013 8000
        /Users/alice/Library/x /var/mobile/Containers/Data/Application/6F1B1A52-0000-4A5B-9C1D-0123456789AB/Documents
        hex 0123456789abcdef0123456789abcdef01234567
        """
        let redacted = CrashRedactor.redact(text)
        for secret in ["abc.def.ghi", "SECRET", "SIG", "eyJhbGci", "alice", "138 0013", "0123456789abcdef", "6F1B1A52"] {
            XCTAssertFalse(redacted.contains(secret), "仍包含 \(secret)：\n\(redacted)")
        }
        XCTAssertTrue(redacted.contains("Bearer [redacted]"))
        XCTAssertTrue(redacted.contains("page=2"))
    }

    func testRedactorKeepsSwiftSymbolsAndOffsets() {
        let frame = "3 RedCodeIM +0x1a2b $s14RedCodeFeatures18ChatDetailControllerC4sendyyYaKF+148"
        XCTAssertEqual(CrashRedactor.redact(frame), frame)
    }

    func testTruncateRespectsUTF8BytesWithoutSplittingCharacters() {
        let text = String(repeating: "崩", count: 10)  // 30 字节
        let truncated = CrashLimits.truncate(text, maxBytes: 10)
        XCTAssertEqual(truncated, "崩崩崩")
        XCTAssertLessThanOrEqual(truncated.utf8.count, 10)
        XCTAssertEqual(CrashLimits.truncate("abc", maxBytes: 10), "abc")
    }

    // MARK: 指纹

    func testFingerprintIgnoresFrameIndexAndAbsoluteAddresses() {
        let first = "0 0x0000000104a3c1a8 RedCodeIM +0x1a2b foo+10\n1 0x00000001a0b0 libsystem +0x44 abort+12"
        let second = "0   0x0000000204a3c1a8 RedCodeIM +0x1a2b foo+10\n1 0x0000000fffff libsystem +0x44 abort+12"
        XCTAssertEqual(
            CrashFingerprint.make(exceptionClass: "SIGABRT", stack: first),
            CrashFingerprint.make(exceptionClass: "SIGABRT", stack: second)
        )
        XCTAssertNotEqual(
            CrashFingerprint.make(exceptionClass: "SIGABRT", stack: first),
            CrashFingerprint.make(exceptionClass: "SIGSEGV", stack: first)
        )
        XCTAssertNotEqual(
            CrashFingerprint.make(exceptionClass: "SIGABRT", stack: first),
            CrashFingerprint.make(exceptionClass: "SIGABRT", stack: "0 RedCodeIM +0x9999 bar+1")
        )
    }

    // MARK: 来源 -> 记录

    func testExceptionCrashFactoryFillsServerContractFields() throws {
        let long = String(repeating: "x", count: 2000)
        let crash = CrashRecordFactory.exceptionCrash(
            name: "NSInvalidArgumentException",
            reason: "bad token=SECRET \(long)",
            callStackSymbols: ["0 RedCodeIM 0x0000000100 foo + 4", "1 UIKit 0x0000000200 bar + 8"],
            threadName: "main",
            info: info,
            now: Date(timeIntervalSince1970: 1_730_000_000)
        )
        XCTAssertEqual(crash.source, .exception)
        XCTAssertEqual(crash.record.exceptionClass, "NSException/NSInvalidArgumentException")
        XCTAssertEqual(crash.record.appVersion, "1.2.0 (34)")
        XCTAssertEqual(crash.record.deviceModel, "iPhone15,2 (ios 17.4.1)")
        XCTAssertEqual(crash.record.threadName, "main")
        XCTAssertTrue(crash.record.occurredAt?.hasPrefix("2024-10-27T") == true)
        XCTAssertLessThanOrEqual(crash.record.exceptionMessage?.count ?? 0, CrashLimits.reasonCharacters)
        XCTAssertFalse(crash.record.exceptionMessage?.contains("SECRET") ?? true)
        #if os(macOS)
        XCTAssertTrue(crash.record.logLines?.contains("platform=macos") == true)
        #else
        XCTAssertTrue(crash.record.logLines?.contains("platform=ios") == true)
        #endif
        XCTAssertFalse(crash.fingerprint.isEmpty)
    }

    func testSignalDumpConverterBuildsRecordFromDump() throws {
        let dump = """
        RCSIG1
        app=1.2.0 (34)
        device=iPhone15,2 (ios 17.4.1)
        base=0x104000000
        size=0x100000
        image=RedCodeIM
        sig=11
        time=1730000000
        frames
        0x104001f00
        0x1a0b00100
        0x104001a2b
        0x1a0b00044

        """
        let crash = try XCTUnwrap(SignalDumpConverter.convert(dump: dump, resolve: { address in
            switch address {
            case 0x1_a0b0_0100: "libsystem_platform.dylib +0x4144 _sigtramp+56"
            case 0x1_a0b0_0044: "libsystem_kernel.dylib +0x44 __pthread_kill+8"
            default: nil
            }
        }))
        XCTAssertEqual(crash.source, .signal)
        XCTAssertEqual(crash.record.exceptionClass, "SIGSEGV")
        XCTAssertEqual(crash.record.appVersion, "1.2.0 (34)")
        XCTAssertEqual(crash.record.deviceModel, "iPhone15,2 (ios 17.4.1)")
        XCTAssertEqual(crash.record.stack, "0 RedCodeIM +0x1a2b\n1 libsystem_kernel.dylib +0x44 __pthread_kill+8")
        XCTAssertEqual(crash.record.exceptionMessage, "Fatal signal 11 (SIGSEGV)")
        XCTAssertTrue(crash.record.occurredAt?.hasPrefix("2024-10-27T") == true)
    }

    func testSignalDumpConverterRejectsGarbageAndTruncatedDumps() {
        XCTAssertNil(SignalDumpConverter.convert(dump: "", resolve: { _ in nil }))
        XCTAssertNil(SignalDumpConverter.convert(dump: "garbage\nsig=11\n", resolve: { _ in nil }))
        // 头部写完但进程在写 sig 之前被杀：没有信号号，丢弃而不是上报一条空记录。
        XCTAssertNil(SignalDumpConverter.convert(dump: "RCSIG1\napp=1\ndevice=x\nbase=0x1\n", resolve: { _ in nil }))
    }

    func testSignalNamesCoverCapturedSignals() {
        let names = SignalCrashHandler.signals.map(SignalDumpConverter.signalName)
        XCTAssertEqual(Set(names), ["SIGABRT", "SIGSEGV", "SIGBUS", "SIGILL", "SIGFPE", "SIGTRAP"])
    }

    func testMetricKitMapperExtractsAttributedThreadFrames() throws {
        let tree = """
        {"callStackPerThread":true,"callStacks":[
          {"threadAttributed":false,"callStackRootFrames":[{"binaryName":"libother","offsetIntoBinaryTextSegment":1,"subFrames":[]}]},
          {"threadAttributed":true,"callStackRootFrames":[{"binaryName":"dyld","offsetIntoBinaryTextSegment":16,
            "subFrames":[{"binaryName":"RedCodeIM","offsetIntoBinaryTextSegment":6699,"subFrames":[]}]}]}
        ]}
        """
        let input = MetricKitCrashInput(
            exceptionType: 1,
            exceptionCode: 2,
            signal: 11,
            terminationReason: "Namespace SIGNAL, Code 11 token=SECRET",
            callStackTreeJSON: Data(tree.utf8),
            appVersion: "1.2.0",
            buildVersion: "34",
            deviceType: "iPhone15,2",
            osVersion: "iPhone OS 17.4.1 (21E236)",
            timestamp: Date(timeIntervalSince1970: 1_730_000_000)
        )
        let crash = MetricKitCrashMapper.pendingCrash(from: input, fallback: info)
        XCTAssertEqual(crash.source, .metrickit)
        XCTAssertEqual(crash.record.exceptionClass, "MetricKit/EXC_BAD_ACCESS+SIGSEGV")
        XCTAssertEqual(crash.record.stack, "0 dyld +0x10\n1 RedCodeIM +0x1a2b")
        XCTAssertEqual(crash.record.appVersion, "1.2.0 (34)")
        XCTAssertEqual(crash.record.deviceModel, "iPhone15,2 (iPhone OS 17.4.1 (21E236))")
        XCTAssertFalse(crash.record.exceptionMessage?.contains("SECRET") ?? true)
    }

    func testMetricKitMapperToleratesEmptyTree() {
        let input = MetricKitCrashInput(callStackTreeJSON: Data("{}".utf8), timestamp: Date())
        let crash = MetricKitCrashMapper.pendingCrash(from: input, fallback: info)
        XCTAssertEqual(crash.record.stack, "(no frames)")
        XCTAssertEqual(crash.record.exceptionClass, "MetricKit/crash")
        XCTAssertEqual(crash.record.appVersion, info.appVersionLabel)
    }

    // MARK: 落盘 / 上报 / 去重 / 限流 / 重试

    func testRecordPersistsRedactedClampedEntry() throws {
        let h = try makeHarness()
        var crash = sampleCrash(name: "A")
        crash.record.stack = "0 RedCodeIM +0x1 foo\nAuthorization: Bearer topsecret"
        crash.record.exceptionMessage = "password=hunter2"
        XCTAssertTrue(h.service.record(crash))

        let entries = h.store.pendingEntries()
        XCTAssertEqual(entries.count, 1)
        let saved = try XCTUnwrap(entries.first).crash.record
        XCTAssertFalse(saved.stack.contains("topsecret"))
        XCTAssertFalse(saved.exceptionMessage?.contains("hunter2") ?? true)
        let raw = try String(contentsOf: XCTUnwrap(entries.first).url)
        XCTAssertFalse(raw.contains("topsecret"))
    }

    func testRecordDropsSameFingerprintAlreadyPending() throws {
        let h = try makeHarness()
        XCTAssertTrue(h.service.record(sampleCrash(name: "A")))
        XCTAssertFalse(h.service.record(sampleCrash(name: "A")))
        XCTAssertEqual(h.store.pendingEntries().count, 1)
    }

    func testUploadPostsContractBodyAndDeletesOnSuccess() async throws {
        let h = try makeHarness(statuses: [200])
        h.service.record(sampleCrash(name: "A"))

        let summary = await h.service.uploadPending()

        XCTAssertEqual(summary.uploaded, 1)
        XCTAssertTrue(h.store.pendingEntries().isEmpty)
        let request = try XCTUnwrap(h.transport.requests().first)
        XCTAssertEqual(request.url?.absoluteString, "http://127.0.0.1:8010/api/client/crash-report")
        XCTAssertEqual(request.httpMethod, "POST")
        XCTAssertNil(request.value(forHTTPHeaderField: "Authorization"), "崩溃上报必须匿名")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Content-Type"), "application/json")
        let body = try XCTUnwrap(JSONSerialization.jsonObject(with: XCTUnwrap(request.httpBody)) as? [String: Any])
        XCTAssertEqual(body["app_version"] as? String, "1.2.0 (34)")
        XCTAssertEqual(body["exception_class"] as? String, "SIGABRT-A")
        XCTAssertNotNil(body["stack"] as? String)
        XCTAssertNotNil(body["occurred_at"] as? String)
        XCTAssertEqual(body["device_model"] as? String, "iPhone15,2 (ios 17.4.1)")
        XCTAssertNil(body["fingerprint"], "指纹/来源只在本地使用")
        XCTAssertNil(body["source"])
        XCTAssertNil(body["thread_name"], "nil 字段不上送")
    }

    func testUploadFailureKeepsEntryAndNextLaunchRetries() async throws {
        let h = try makeHarness(statuses: [500, 200])
        h.service.record(sampleCrash(name: "A"))

        let first = await h.service.uploadPending()
        XCTAssertEqual(first.uploaded, 0)
        XCTAssertEqual(first.kept, 1)
        XCTAssertEqual(h.store.pendingEntries().count, 1)

        let second = await h.service.uploadPending()
        XCTAssertEqual(second.uploaded, 1)
        XCTAssertTrue(h.store.pendingEntries().isEmpty)
    }

    func testNetworkErrorAndRateLimitedResponseKeepEntry() async throws {
        let offline = try makeHarness(statuses: [], failWith: URLError(.notConnectedToInternet))
        offline.service.record(sampleCrash(name: "A"))
        let first = await offline.service.uploadPending()
        XCTAssertEqual(first.kept, 1)
        XCTAssertEqual(offline.store.pendingEntries().count, 1)

        let limited = try makeHarness(statuses: [429])
        limited.service.record(sampleCrash(name: "A"))
        _ = await limited.service.uploadPending()
        XCTAssertEqual(limited.store.pendingEntries().count, 1)
    }

    func testPermanentRejectionDropsEntry() async throws {
        let h = try makeHarness(statuses: [400])
        h.service.record(sampleCrash(name: "A"))
        let summary = await h.service.uploadPending()
        XCTAssertEqual(summary.droppedRejected, 1)
        XCTAssertTrue(h.store.pendingEntries().isEmpty)
    }

    func testReportedFingerprintIsSuppressedWithinWindowThenAllowed() async throws {
        let h = try makeHarness(statuses: [200, 200])
        h.service.record(sampleCrash(name: "A"))
        _ = await h.service.uploadPending()

        h.clock.advance(3600)
        XCTAssertFalse(h.service.record(sampleCrash(name: "A")), "24 小时内同指纹不重复")
        XCTAssertTrue(h.service.record(sampleCrash(name: "B")))

        h.clock.advance(CrashReportService.dedupWindow)
        XCTAssertTrue(h.service.record(sampleCrash(name: "A")), "窗口过后允许再次上报")
    }

    func testUploadDropsQueuedDuplicateOfAlreadyReportedFingerprint() async throws {
        let h = try makeHarness(statuses: [200])
        h.service.record(sampleCrash(name: "A"))
        _ = await h.service.uploadPending()
        // 绕过 record 的去重，直接塞入同指纹条目（模拟旧版本遗留的文件）。
        XCTAssertTrue(h.store.enqueue(sampleCrash(name: "A"), now: h.clock.now()))

        let summary = await h.service.uploadPending()
        XCTAssertEqual(summary.droppedDuplicate, 1)
        XCTAssertEqual(h.transport.requests().count, 1)
        XCTAssertTrue(h.store.pendingEntries().isEmpty)
    }

    func testUploadRateLimitKeepsExtraEntriesForLater() async throws {
        let h = try makeHarness(statuses: [200, 200, 200], maxUploads: 2)
        for name in ["A", "B", "C"] { h.service.record(sampleCrash(name: name)) }

        let first = await h.service.uploadPending()
        XCTAssertEqual(first.uploaded, 2)
        XCTAssertTrue(first.rateLimited)
        XCTAssertEqual(h.store.pendingEntries().count, 1)

        h.clock.advance(CrashReportService.rateWindow + 1)
        let second = await h.service.uploadPending()
        XCTAssertEqual(second.uploaded, 1)
        XCTAssertTrue(h.store.pendingEntries().isEmpty)
    }

    func testPendingQueueEvictsOldestBeyondLimit() throws {
        let h = try makeHarness()
        for index in 0..<(CrashLimits.maxPendingFiles + 3) {
            h.clock.advance(1)
            XCTAssertTrue(h.service.record(sampleCrash(name: "C\(index)")))
        }
        let names = h.store.pendingEntries().map(\.crash.record.exceptionClass)
        XCTAssertEqual(names.count, CrashLimits.maxPendingFiles)
        XCTAssertFalse(names.contains("SIGABRT-C0"))
        XCTAssertTrue(names.contains("SIGABRT-C\(CrashLimits.maxPendingFiles + 2)"))
    }

    func testCorruptPendingFileIsDeletedInsteadOfRetriedForever() throws {
        let h = try makeHarness()
        try FileManager.default.createDirectory(at: h.store.pendingDirectory, withIntermediateDirectories: true)
        let corrupt = h.store.pendingDirectory.appendingPathComponent("0000000000001-bad.json")
        try Data("not json".utf8).write(to: corrupt)

        XCTAssertTrue(h.store.pendingEntries().isEmpty)
        XCTAssertFalse(FileManager.default.fileExists(atPath: corrupt.path))
    }

    func testMetricKitDuplicateOfLocallyCapturedCrashIsSuppressedOnce() throws {
        let h = try makeHarness()
        XCTAssertTrue(h.service.record(sampleCrash(name: "A", source: .signal)))
        h.clock.advance(3600)
        // 同一次崩溃的 MetricKit 诊断：被配对抑制，且后续重复送达也不会再入队。
        let metric = sampleCrash(name: "M", source: .metrickit)
        XCTAssertFalse(h.service.record(metric))
        XCTAssertFalse(h.service.record(metric))
        // 没有本地配对的 MetricKit 崩溃（本地处理器没抓到）照常上报。
        XCTAssertTrue(h.service.record(sampleCrash(name: "N", source: .metrickit)))
        XCTAssertEqual(h.store.pendingEntries().count, 2)
    }

    func testIngestSignalDumpEnqueuesAndRemovesDumpFile() throws {
        let h = try makeHarness()
        try FileManager.default.createDirectory(at: h.store.rootDirectory, withIntermediateDirectories: true)
        let dump = "RCSIG1\napp=1.2.0 (34)\ndevice=iPhone15,2 (ios 17.4.1)\nbase=0x1\nsig=6\ntime=1730000000\nframes\n0x1\n"
        try Data(dump.utf8).write(to: h.store.signalDumpURL)

        CrashReporting.ingestSignalDump(store: h.store, service: h.service)

        XCTAssertFalse(FileManager.default.fileExists(atPath: h.store.signalDumpURL.path))
        XCTAssertEqual(h.store.pendingEntries().first?.crash.record.exceptionClass, "SIGABRT")

        // 空转储（上次正常退出）不产生记录。
        try Data().write(to: h.store.signalDumpURL)
        CrashReporting.ingestSignalDump(store: h.store, service: h.service)
        XCTAssertEqual(h.store.pendingEntries().count, 1)
    }

    func testCrashReportingSkipsUITestFixtures() {
        XCTAssertFalse(CrashReporting.shouldStart(arguments: ["app", "--redcode-ui-testing-auth-fixture"]))
        XCTAssertTrue(CrashReporting.shouldStart(arguments: ["app"]))
    }

    // MARK: 辅助

    private struct Harness {
        let store: CrashFileStore
        let service: CrashReportService
        let transport: ScriptedTransport
        let clock: TestClock
    }

    private func makeHarness(
        statuses: [Int] = [],
        failWith: URLError? = nil,
        maxUploads: Int = CrashReportService.defaultMaxUploadsPerWindow
    ) throws -> Harness {
        let store = CrashFileStore(rootDirectory: directory)
        let transport = ScriptedTransport(statuses: statuses, failWith: failWith)
        let clock = TestClock()
        let service = try CrashReportService(
            store: store,
            environment: .simulatorDevelopment(),
            transport: transport,
            maxUploadsPerWindow: maxUploads,
            now: { clock.now() }
        )
        return Harness(store: store, service: service, transport: transport, clock: clock)
    }

    private func sampleCrash(name: String, source: PendingCrash.Source = .signal) -> PendingCrash {
        let stack = "0 RedCodeIM +0x1a2b crash_\(name)+4\n1 libsystem +0x44 abort+12"
        let record = CrashRecord(
            occurredAt: "2026-11-06T08:00:00.000Z",
            appVersion: "1.2.0 (34)",
            deviceModel: "iPhone15,2 (ios 17.4.1)",
            exceptionClass: "SIGABRT-\(name)",
            stack: stack
        )
        return PendingCrash(
            fingerprint: CrashFingerprint.make(exceptionClass: record.exceptionClass, stack: stack),
            source: source,
            record: record
        )
    }
}

private final class TestClock: @unchecked Sendable {
    private let lock = NSLock()
    private var current = Date(timeIntervalSince1970: 1_730_000_000)

    func now() -> Date {
        lock.lock()
        defer { lock.unlock() }
        return current
    }

    func advance(_ seconds: TimeInterval) {
        lock.lock()
        defer { lock.unlock() }
        current = current.addingTimeInterval(seconds)
    }
}

/// 依次返回预设状态码（用尽后返回 200）；`failWith` 非空时每次都抛错。
private final class ScriptedTransport: HTTPTransport, @unchecked Sendable {
    private let lock = NSLock()
    private var statuses: [Int]
    private let failWith: URLError?
    private var captured: [URLRequest] = []

    init(statuses: [Int], failWith: URLError?) {
        self.statuses = statuses
        self.failWith = failWith
    }

    func requests() -> [URLRequest] {
        lock.lock()
        defer { lock.unlock() }
        return captured
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        let status: Int = try {
            lock.lock()
            defer { lock.unlock() }
            captured.append(request)
            if let failWith { throw failWith }
            return statuses.isEmpty ? 200 : statuses.removeFirst()
        }()
        let response = HTTPURLResponse(url: try XCTUnwrap(request.url), statusCode: status, httpVersion: nil, headerFields: nil)!
        return (Data(), response)
    }
}
