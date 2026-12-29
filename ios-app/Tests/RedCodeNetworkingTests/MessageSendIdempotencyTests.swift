import XCTest
@testable import RedCodeNetworking

final class MessageSendIdempotencyTests: XCTestCase {
    func testKeyReusesTrailingUUIDOfLocalID() {
        let uuid = "6F9619FF-8B86-D011-B42D-00C04FC964FF"
        let key = MessageSendIdempotency.key(forLocalID: "local-1700000000.123-\(uuid)")
        XCTAssertEqual(key, uuid.lowercased())
        XCTAssertEqual(MessageSendIdempotency.key(forLocalID: "local-\(uuid)"), key)
    }

    func testKeyIsStableValidUUIDForNonUUIDLocalIDs() throws {
        let first = MessageSendIdempotency.key(forLocalID: "local-legacy-42")
        let second = MessageSendIdempotency.key(forLocalID: "local-legacy-42")
        XCTAssertEqual(first, second)
        let uuid = try XCTUnwrap(UUID(uuidString: first))
        XCTAssertNotEqual(uuid, UUID(uuid: (0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)))
        XCTAssertEqual(first, first.lowercased())
        XCTAssertNotEqual(first, MessageSendIdempotency.key(forLocalID: "local-legacy-43"))
    }

    func testFreshPendingIDsYieldDistinctKeys() {
        let a = MessageSendIdempotency.key(forLocalID: "local-1-\(UUID().uuidString)")
        let b = MessageSendIdempotency.key(forLocalID: "local-1-\(UUID().uuidString)")
        XCTAssertNotEqual(a, b)
    }

    func testRetryableClassification() {
        for status in [408, 429, 502, 503, 504] {
            XCTAssertTrue(MessageSendRetryPolicy.isRetryable(NetworkFailure.http(statusCode: status, message: "x")), "\(status)")
        }
        for status in [400, 401, 403, 404, 409, 413, 422, 426, 500] {
            XCTAssertFalse(MessageSendRetryPolicy.isRetryable(NetworkFailure.http(statusCode: status, message: "x")), "\(status)")
        }
        XCTAssertTrue(MessageSendRetryPolicy.isRetryable(NetworkFailure(kind: .offline, message: "x")))
        XCTAssertTrue(MessageSendRetryPolicy.isRetryable(NetworkFailure(kind: .timeout, message: "x")))
        XCTAssertTrue(MessageSendRetryPolicy.isRetryable(URLError(.networkConnectionLost)))
        XCTAssertFalse(MessageSendRetryPolicy.isRetryable(NetworkFailure(kind: .cancelled, message: "x")))
        XCTAssertFalse(MessageSendRetryPolicy.isRetryable(NetworkFailure(kind: .decoding, message: "x")))
        XCTAssertFalse(MessageSendRetryPolicy.isRetryable(URLError(.cancelled)))
        XCTAssertFalse(MessageSendRetryPolicy.isRetryable(CancellationError()))
    }

    func testRunRetriesWithExponentialBackoffUntilSuccess() async throws {
        let sleeps = SendRetrySleepRecorder()
        let policy = MessageSendRetryPolicy(maxAttempts: 3, initialDelayNanoseconds: 100, maxDelayNanoseconds: 1_000) {
            await sleeps.record($0)
        }
        var attempts = 0
        let value = try await policy.run { () async throws -> Int in
            attempts += 1
            if attempts < 3 { throw NetworkFailure.http(statusCode: 502, message: "bad gateway") }
            return 7
        }
        XCTAssertEqual(value, 7)
        XCTAssertEqual(attempts, 3)
        let recorded = await sleeps.values
        XCTAssertEqual(recorded, [100, 200])
    }

    func testRunStopsAfterMaxAttemptsAndDoesNotRetryClientErrors() async {
        let policy = MessageSendRetryPolicy(maxAttempts: 3, initialDelayNanoseconds: 1) { _ in }
        var attempts = 0
        do {
            _ = try await policy.run { () async throws -> Int in
                attempts += 1
                throw NetworkFailure(kind: .timeout, message: "timeout")
            }
            XCTFail("expected failure")
        } catch {}
        XCTAssertEqual(attempts, 3)

        attempts = 0
        do {
            _ = try await policy.run { () async throws -> Int in
                attempts += 1
                throw NetworkFailure.http(statusCode: 400, message: "bad request")
            }
            XCTFail("expected failure")
        } catch {}
        XCTAssertEqual(attempts, 1)
    }

    func testBackoffIsCapped() {
        let policy = MessageSendRetryPolicy(maxAttempts: 10, initialDelayNanoseconds: 500, maxDelayNanoseconds: 1_500)
        XCTAssertEqual((1...5).map { policy.delay(beforeRetry: $0) }, [500, 1_000, 1_500, 1_500, 1_500])
    }
}

private actor SendRetrySleepRecorder {
    private(set) var values: [UInt64] = []
    func record(_ value: UInt64) { values.append(value) }
}
