import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

// MARK: - 假分片后端（挂在共享的 MockMediaAPIService 上）

final class MultipartMockState: @unchecked Sendable {
    private let lock = NSLock()
    private var _initiateCalls = 0
    private var _uploadedParts: [Int] = []
    private var _completed = false
    private var _aborted: [String] = []
    private var _unsupported = false
    private var _partHook: (@Sendable () async throws -> Void)?
    private let partSize: Int64 = 5 * 1_048_576

    private func sync<T>(_ body: () -> T) -> T { lock.lock(); defer { lock.unlock() }; return body() }
    var initiateCalls: Int { sync { _initiateCalls } }
    var uploadedParts: [Int] { sync { _uploadedParts } }
    var completed: Bool { sync { _completed } }
    var aborted: [String] { sync { _aborted } }

    func configure(unsupported: Bool = false, partHook: (@Sendable () async throws -> Void)? = nil) {
        sync { _unsupported = unsupported; _partHook = partHook }
    }

    func onInitiate(fileSize: Int64) throws -> MultipartInitiateResult {
        let unsupported = sync { () -> Bool in _initiateCalls += 1; return _unsupported }
        if unsupported { throw NetworkFailure.http(statusCode: 404, message: "nf") }
        let parts = Int((fileSize + partSize - 1) / partSize)
        return MultipartInitiateResult(
            key: "messages/r1/files_big.zip",
            session: .init(sessionID: "s1", partSize: partSize, totalParts: parts)
        )
    }

    func hook() -> (@Sendable () async throws -> Void)? { sync { _partHook } }
    func recordPart(_ n: Int) { sync { _uploadedParts.append(n) } }
    func markCompleted() { sync { _completed = true } }
    func recordAbort(_ id: String) { sync { _aborted.append(id) } }
}

extension MockMediaAPIService: MultipartUploadBackend {
    func initiateMultipart(roomID: String, partType: MediaPartType, metadata: MediaUploadMetadata, token: String) async throws -> MultipartInitiateResult {
        try multipart.onInitiate(fileSize: metadata.fileSize)
    }

    func multipartSession(sessionID: String, token: String) async throws -> MultipartSessionSnapshot {
        throw NetworkFailure(kind: .notFound, message: "none", statusCode: 404)
    }

    func multipartPartSignature(sessionID: String, partNumber: Int, token: String) async throws -> DirectUploadSignature {
        DirectUploadSignature(url: URL(string: "https://cos.test/part/\(partNumber)")!)
    }

    func uploadMultipartPart(data: Data, using signature: DirectUploadSignature, progress: (@Sendable (UploadProgress) -> Void)?) async throws -> String {
        if let hook = multipart.hook() { try await hook() }
        progress?(UploadProgress(sent: Int64(data.count), total: Int64(data.count)))
        multipart.recordPart(Int(signature.url.lastPathComponent)!)
        return "\"etag\""
    }

    func commitMultipartPart(sessionID: String, partNumber: Int, etag: String, token: String) async throws {}
    func completeMultipart(sessionID: String, parts: [MultipartCompletedPart], token: String) async throws { multipart.markCompleted() }
    func abortMultipart(sessionID: String, token: String) async throws { multipart.recordAbort(sessionID) }
}

private actor ReleaseGate {
    private var opened = false
    private var started = 0
    private var waiters: [CheckedContinuation<Void, Never>] = []

    func wait() async {
        started += 1
        if opened { return }
        await withCheckedContinuation { waiters.append($0) }
    }

    func open() {
        opened = true
        waiters.forEach { $0.resume() }
        waiters = []
    }

    func waitUntilStarted(_ count: Int = 1) async {
        while started < count { await Task.yield() }
    }
}

private final class FakeBackground: BackgroundExecutionProviding {
    var expire: (@MainActor () -> Void)?
    var begun = 0
    var ended = 0

    func begin(name: String, onExpire: @escaping @MainActor () -> Void) -> Int {
        begun += 1
        expire = onExpire
        return begun
    }

    func end(_ token: Int) { ended += 1 }
}

private func isRequest(_ call: MediaCall) -> Bool { if case .request = call { return true } else { return false } }
private func isUpload(_ call: MediaCall) -> Bool { if case .upload = call { return true } else { return false } }

@MainActor
final class UploadQueueAndMultipartControllerTests: XCTestCase {
    private func sampleImage() throws -> PreparedUploadFile {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("q-\(UUID().uuidString).png")
        try Data(repeating: 9, count: 2_048).write(to: url)
        return try MediaUploadPreparer.prepareFile(at: url, kind: .image, fileName: "c.png", contentType: "image/png")
    }

    private func bigFile(megabytes: Int = 9, name: String = "big.zip") throws -> PreparedUploadFile {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("big-\(UUID().uuidString)-\(name)")
        try Data(repeating: 7, count: megabytes * 1_048_576).write(to: url)
        return try MediaUploadPreparer.prepareFile(at: url, kind: .file, fileName: name, contentType: "application/zip")
    }

    private func makeController(
        media: MockMediaAPIService,
        api: MockChatDetailAPIService,
        background: (any BackgroundExecutionProviding)? = nil
    ) async throws -> ChatDetailController {
        let uploader = MultipartUploader(
            backend: media,
            store: InMemoryMultipartResumeStore(),
            configuration: MultipartUploadConfiguration(baseBackoff: 0.001, maxBackoff: 0.002, progressInterval: 0),
            sleeper: { _ in }
        )
        let controller = ChatDetailController(
            api: api,
            messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            mediaAPI: media,
            multipartUploader: uploader,
            backgroundExecution: background
        )
        try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        return controller
    }

    private func sentMessage(_ id: String) -> ChatMessage {
        ChatMessage(id: id, roomID: "r1", senderID: "u1", senderName: "Me", content: "", timestamp: Date())
    }

    func testLargeFileUsesMultipartThenCommitsAndSends() async throws {
        let media = MockMediaAPIService()
        let controller = try await makeController(media: media, api: MockChatDetailAPIService(sendOutcomes: [.success(sentMessage("sent"))]))
        let file = try bigFile()
        let sent = try await controller.sendPreparedMedia(files: [file], token: "token", currentUserID: "u1")
        XCTAssertEqual(sent?.id, "sent")
        XCTAssertEqual(media.multipart.initiateCalls, 1)
        XCTAssertEqual(media.multipart.uploadedParts.sorted(), [1, 2])
        XCTAssertTrue(media.multipart.completed)
        let calls = await media.recordedCalls()
        XCTAssertFalse(calls.contains(where: isRequest), "分片成功后不再走单次签名")
        XCTAssertFalse(calls.contains(where: isUpload))
        XCTAssertTrue(calls.contains(.commit(roomID: "r1", key: "messages/r1/files_big.zip", byteCount: file.size)))
        XCTAssertEqual(controller.uploadState, .idle)
    }

    func testMultipartUnsupportedFallsBackToSingleStreamingPut() async throws {
        let media = MockMediaAPIService()
        media.multipart.configure(unsupported: true)
        let controller = try await makeController(media: media, api: MockChatDetailAPIService(sendOutcomes: [.success(sentMessage("sent"))]))
        _ = try await controller.sendPreparedMedia(files: [bigFile()], token: "token", currentUserID: "u1")
        let calls = await media.recordedCalls()
        XCTAssertTrue(calls.contains(where: isRequest))
        XCTAssertTrue(calls.contains(where: isUpload))
        XCTAssertTrue(media.multipart.uploadedParts.isEmpty)
    }

    func testSmallFileNeverUsesMultipart() async throws {
        let media = MockMediaAPIService()
        let controller = try await makeController(media: media, api: MockChatDetailAPIService(sendOutcomes: [.success(sentMessage("sent"))]))
        _ = try await controller.sendPreparedMedia(files: [sampleImage()], token: "token", currentUserID: "u1")
        XCTAssertEqual(media.multipart.initiateCalls, 0)
    }

    func testSecondAttachmentMessageAppearsImmediatelyQueuesAndRunsAfterFirst() async throws {
        let gate = ReleaseGate()
        let media = MockMediaAPIService()
        await media.setUploadHook { await gate.wait() }
        let controller = try await makeController(
            media: media,
            api: MockChatDetailAPIService(sendOutcomes: [.success(sentMessage("s1")), .success(sentMessage("s2"))])
        )
        let first = try sampleImage()
        let second = try sampleImage()
        let t1 = Task { try await controller.sendPreparedMedia(files: [first], token: "token", currentUserID: "u1") }
        await gate.waitUntilStarted()
        let t2 = Task { try await controller.sendPreparedMedia(files: [second], token: "token", currentUserID: "u1") }
        while controller.messages.count < 2 { await Task.yield() }

        // 两个本地气泡都已出现；第一条上传中、第二条排队且尚未开始上传。
        let ids = controller.messages.map(\.id)
        XCTAssertEqual(controller.uploadProgressHub.progress(for: ids[0])?.phase, .uploading)
        XCTAssertEqual(controller.uploadProgressHub.progress(for: ids[1])?.phase, .queued)
        XCTAssertEqual(controller.uploadProgressHub.progress(for: ids[1])?.state(forPart: 0), .waiting)
        let requestsWhileBlocked = await media.recordedCalls().filter(isRequest).count
        XCTAssertEqual(requestsWhileBlocked, 1)
        XCTAssertFalse(controller.isSending, "上传期间不应占用发送按钮")

        await gate.open()
        let r1 = try await t1.value
        let r2 = try await t2.value
        XCTAssertEqual([r1?.id, r2?.id], ["s1", "s2"])
        XCTAssertEqual(controller.messages.map(\.id).sorted(), ["s1", "s2"])
    }

    func testCancellingQueuedMessageDoesNotAffectRunningUpload() async throws {
        let gate = ReleaseGate()
        let media = MockMediaAPIService()
        await media.setUploadHook { await gate.wait() }
        let controller = try await makeController(
            media: media,
            api: MockChatDetailAPIService(sendOutcomes: [.success(sentMessage("s1"))])
        )
        let first = try sampleImage()
        let second = try sampleImage()
        let t1 = Task { try await controller.sendPreparedMedia(files: [first], token: "token", currentUserID: "u1") }
        await gate.waitUntilStarted()
        let t2 = Task { try await controller.sendPreparedMedia(files: [second], token: "token", currentUserID: "u1") }
        while controller.messages.count < 2 { await Task.yield() }
        let queuedID = controller.messages[1].id
        controller.cancelUpload(messageID: queuedID)
        await gate.open()
        let r1 = try await t1.value
        _ = try? await t2.value
        XCTAssertEqual(r1?.id, "s1")
        XCTAssertEqual(controller.messages.first { $0.id == queuedID }?.status, .failed, "被取消的排队消息保留为可重试/可丢弃的失败态")
        XCTAssertNil(controller.errorMessage)
    }

    func testDiscardFailedLocalMessageRemovesIt() async throws {
        let media = MockMediaAPIService()
        await media.setUploadHook { throw NetworkFailure(kind: .offline, message: "off") }
        let controller = try await makeController(media: media, api: MockChatDetailAPIService())
        let file = try sampleImage()
        _ = try? await controller.sendPreparedMedia(files: [file], token: "token", currentUserID: "u1")
        let failedID = try XCTUnwrap(controller.messages.first?.id)
        XCTAssertEqual(controller.messages.first?.status, .failed)
        controller.discardFailedMessage(messageID: failedID)
        XCTAssertTrue(controller.messages.isEmpty)
        let resent = try await controller.resendMessage(messageID: failedID, token: "token")
        XCTAssertNil(resent)
    }

    func testUserCancelAbortsMultipartSession() async throws {
        let gate = ReleaseGate()
        let media = MockMediaAPIService()
        media.multipart.configure(partHook: { await gate.wait(); try await Task.sleep(nanoseconds: 60_000_000_000) })
        let controller = try await makeController(media: media, api: MockChatDetailAPIService())
        let file = try bigFile()
        let send = Task { try await controller.sendPreparedMedia(files: [file], token: "token", currentUserID: "u1") }
        await gate.waitUntilStarted()
        await gate.open()
        controller.cancelUpload()
        _ = try? await send.value
        for _ in 0..<200 where media.multipart.aborted.isEmpty { try await Task.sleep(nanoseconds: 10_000_000) }
        XCTAssertEqual(media.multipart.aborted, ["s1"])
        XCTAssertEqual(controller.messages.first?.status, .failed)
        XCTAssertEqual(controller.uploadState, .cancelled)
    }

    func testLeavingRoomInterruptsButKeepsMultipartSessionForResume() async throws {
        let gate = ReleaseGate()
        let media = MockMediaAPIService()
        media.multipart.configure(partHook: { await gate.wait(); try await Task.sleep(nanoseconds: 60_000_000_000) })
        let controller = try await makeController(media: media, api: MockChatDetailAPIService())
        let file = try bigFile()
        let send = Task { try await controller.sendPreparedMedia(files: [file], token: "token", currentUserID: "u1") }
        await gate.waitUntilStarted()
        await gate.open()
        controller.leaveRoom()
        _ = try? await send.value
        try await Task.sleep(nanoseconds: 200_000_000)
        XCTAssertTrue(media.multipart.aborted.isEmpty, "离开会话不是用户取消，应保留服务端会话供断点续传")
    }

    func testBackgroundExpiryInterruptsUploadAsRetryableFailureAndReleasesBackgroundTask() async throws {
        let background = FakeBackground()
        let gate = ReleaseGate()
        let media = MockMediaAPIService()
        await media.setUploadHook { await gate.wait(); try await Task.sleep(nanoseconds: 60_000_000_000) }
        let controller = try await makeController(media: media, api: MockChatDetailAPIService(), background: background)
        let file = try sampleImage()
        let send = Task { try await controller.sendPreparedMedia(files: [file], token: "token", currentUserID: "u1") }
        await gate.waitUntilStarted()
        XCTAssertEqual(background.begun, 1, "上传期间应持有后台任务")
        await gate.open()
        background.expire?()
        _ = try? await send.value
        XCTAssertEqual(controller.messages.first?.status, .failed)
        XCTAssertEqual(background.ended, 1, "上传结束必须释放后台任务")
    }

    func testMergeRemovesOnlyOldestMatchingPendingAndNeverMatchesLocalMessages() {
        func pending(_ id: String, at t: TimeInterval) -> ChatMessage {
            ChatMessage(id: id, roomID: "r1", senderID: "u1", senderName: "Me", content: "[图片]", status: .sending, timestamp: Date(timeIntervalSince1970: t))
        }
        let current = [pending("local-1", at: 1), pending("local-2", at: 2)]
        // 另一条本地 pending 进入不会吞掉已有 pending。
        let both = ChatDetailController.mergeMessages(current: current, incoming: [pending("local-3", at: 3)])
        XCTAssertEqual(both.map(\.id).sorted(), ["local-1", "local-2", "local-3"])
        // 服务端消息只替换最早的一条 pending。
        let server = ChatMessage(id: "srv-1", roomID: "r1", senderID: "u1", senderName: "Me", content: "[图片]", status: .sent, timestamp: Date(timeIntervalSince1970: 5))
        let merged = ChatDetailController.mergeMessages(current: current, incoming: [server])
        XCTAssertEqual(merged.map(\.id).sorted(), ["local-2", "srv-1"])
        // 显式关闭 pending 匹配（发送完成路径已自行移除本条）时不误删其它排队消息。
        let explicit = ChatDetailController.mergeMessages(current: [pending("local-2", at: 2)], incoming: [server], matchingPending: false)
        XCTAssertEqual(explicit.map(\.id).sorted(), ["local-2", "srv-1"])
    }
}
