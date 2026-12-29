import XCTest
@testable import RedCodeCore
@testable import RedCodeNetworking

private final class UploadStubProtocol: URLProtocol, @unchecked Sendable {
    nonisolated(unsafe) static var mode: Mode = .respond(status: 200, body: Data())

    enum Mode {
        case respond(status: Int, body: Data)
        case hang
    }

    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }

    override func startLoading() {
        switch Self.mode {
        case .respond(let status, let body):
            let response = HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: nil)!
            client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
            client?.urlProtocol(self, didLoad: body)
            client?.urlProtocolDidFinishLoading(self)
        case .hang:
            break
        }
    }

    override func stopLoading() {}
}

final class UploadDeadlinePolicyTests: XCTestCase {
    private let policy = UploadDeadlinePolicy(timeouts: UploadTimeouts(connect: 15, noProgress: 75, total: 600))

    func testDefaultsMatchAndroidUploadTimeouts() {
        let defaults = UploadTimeouts.default
        XCTAssertEqual(defaults.connect, 15)
        XCTAssertEqual(defaults.noProgress, 75)
        XCTAssertEqual(defaults.total, 600)
    }

    func testRunningWhileProgressKeepsArriving() {
        XCTAssertEqual(policy.evaluate(now: 200, startedAt: 0, lastProgressAt: 190), .running)
    }

    func testStallsAfterNoProgressWindowEvenIfTotalNotReached() {
        XCTAssertEqual(policy.evaluate(now: 100, startedAt: 0, lastProgressAt: 24), .stalled)
        XCTAssertEqual(policy.evaluate(now: 99.9, startedAt: 0, lastProgressAt: 25), .running)
    }

    func testTotalCapWinsOverSteadyProgress() {
        XCTAssertEqual(policy.evaluate(now: 600, startedAt: 0, lastProgressAt: 599), .totalExceeded)
    }

    func testLargeUploadIsNotCutAtThirtySeconds() {
        // 整体 30s 超时曾导致视频/大文件上传失败：持续有进展时 5 分钟内都不应超时。
        XCTAssertEqual(policy.evaluate(now: 300, startedAt: 0, lastProgressAt: 299), .running)
    }

    func testProgressFraction() {
        XCTAssertEqual(UploadProgress(sent: 25, total: 100).fraction, 0.25)
        XCTAssertEqual(UploadProgress(sent: 1, total: 0).fraction, 0)
        XCTAssertEqual(UploadProgress(sent: 300, total: 100).fraction, 1)
    }
}

final class StallAwareUploadTransportTests: XCTestCase {
    private func makeTransport(noProgress: TimeInterval = 0.25, total: TimeInterval = 10) -> StallAwareUploadTransport {
        let configuration = URLSessionConfiguration.ephemeral
        configuration.protocolClasses = [UploadStubProtocol.self]
        return StallAwareUploadTransport(
            timeouts: UploadTimeouts(connect: 1, noProgress: noProgress, total: total),
            configuration: configuration,
            pollInterval: 0.02
        )
    }

    private func request() -> URLRequest {
        var request = URLRequest(url: URL(string: "http://storage.local/bucket/file.bin")!)
        request.httpMethod = "PUT"
        return request
    }

    func testSuccessfulUploadReturnsResponse() async throws {
        UploadStubProtocol.mode = .respond(status: 200, body: Data("ok".utf8))
        let (data, response) = try await makeTransport().upload(for: request(), body: Data(repeating: 1, count: 4_096), progress: nil)
        XCTAssertEqual(response.statusCode, 200)
        XCTAssertEqual(data, Data("ok".utf8))
    }

    func testHangingUploadFailsAsTimeoutNotRawURLError() async {
        UploadStubProtocol.mode = .hang
        let started = Date()
        do {
            _ = try await makeTransport().upload(for: request(), body: Data(repeating: 1, count: 1_024), progress: nil)
            XCTFail("expected timeout")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .timeout)
            XCTAssertLessThan(Date().timeIntervalSince(started), 5)
        } catch {
            XCTFail("expected NetworkFailure, got \(error)")
        }
    }

    func testCancellingTheTaskAbortsUploadAsCancelled() async {
        UploadStubProtocol.mode = .hang
        let transport = makeTransport(noProgress: 30, total: 60)
        let request = request()
        let task = Task {
            try await transport.upload(for: request, body: Data(repeating: 1, count: 1_024), progress: nil)
        }
        try? await Task.sleep(nanoseconds: 100_000_000)
        task.cancel()
        do {
            _ = try await task.value
            XCTFail("expected cancellation")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .cancelled)
        } catch {
            XCTFail("expected NetworkFailure, got \(error)")
        }
    }

    func testDataRequestAlsoUsesStallWatchdog() async {
        UploadStubProtocol.mode = .hang
        do {
            _ = try await makeTransport().data(for: request())
            XCTFail("expected timeout")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .timeout)
        } catch {
            XCTFail("unexpected \(error)")
        }
    }
}

private struct ProgressRecordingTransport: ProgressUploadTransport {
    final class Box: @unchecked Sendable {
        var usedProgressPath = false
        var body: Data?
        var contentType: String?
    }

    let box: Box
    let status: Int
    let error: Error?

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        XCTFail("progress transport must use upload(for:body:progress:)")
        throw NetworkFailure(kind: .unknown, message: "unexpected")
    }

    func upload(
        for request: URLRequest,
        body: Data,
        progress: (@Sendable (UploadProgress) -> Void)?
    ) async throws -> (Data, HTTPURLResponse) {
        box.usedProgressPath = true
        box.body = body
        box.contentType = request.value(forHTTPHeaderField: "Content-Type")
        progress?(UploadProgress(sent: 5, total: 10))
        progress?(UploadProgress(sent: 10, total: 10))
        if let error { throw error }
        return (Data(), HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: nil)!)
    }
}

final class MediaAPIClientUploadProgressTests: XCTestCase {
    private final class Collected: @unchecked Sendable {
        var values: [Double] = []
    }

    private func client(_ transport: any HTTPTransport) -> MediaAPIClient {
        MediaAPIClient(apiClient: APIClient(environment: .simulatorDevelopment()), directTransport: transport)
    }

    private let signature = DirectUploadSignature(
        url: URL(string: "http://storage.local/bucket/file.bin")!, method: .put, headers: [:], key: "k"
    )

    func testUploadForwardsProgressAndBodyThroughProgressTransport() async throws {
        let box = ProgressRecordingTransport.Box()
        let collected = Collected()
        try await client(ProgressRecordingTransport(box: box, status: 200, error: nil)).upload(
            data: Data("abc".utf8), using: signature, defaultContentType: "video/mp4"
        ) { collected.values.append($0.fraction) }
        XCTAssertTrue(box.usedProgressPath)
        XCTAssertEqual(box.body, Data("abc".utf8))
        XCTAssertEqual(box.contentType, "video/mp4")
        XCTAssertEqual(collected.values, [0.5, 1.0])
    }

    func testHTTPErrorMapsToNetworkFailureWithStatus() async {
        let box = ProgressRecordingTransport.Box()
        do {
            try await client(ProgressRecordingTransport(box: box, status: 403, error: nil)).upload(
                data: Data("abc".utf8), using: signature, defaultContentType: nil, progress: nil
            )
            XCTFail("expected failure")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .forbidden)
            XCTAssertEqual(failure.statusCode, 403)
        } catch {
            XCTFail("unexpected \(error)")
        }
    }

    func testTransportTimeoutPropagatesAsTimeoutKind() async {
        let box = ProgressRecordingTransport.Box()
        do {
            try await client(ProgressRecordingTransport(box: box, status: 200, error: NetworkFailure(kind: .timeout, message: "stalled"))).upload(
                data: Data("abc".utf8), using: signature, defaultContentType: nil, progress: nil
            )
            XCTFail("expected failure")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .timeout)
        } catch {
            XCTFail("unexpected \(error)")
        }
    }

    func testPlainTransportsStillWorkWithoutProgressSupport() async throws {
        struct Plain: HTTPTransport {
            func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
                XCTAssertEqual(request.httpBody, Data("abc".utf8))
                return (Data(), HTTPURLResponse(url: request.url!, statusCode: 200, httpVersion: nil, headerFields: nil)!)
            }
        }
        try await client(Plain()).upload(data: Data("abc".utf8), using: signature, defaultContentType: nil, progress: nil)
    }
}
