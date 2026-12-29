import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

@MainActor
final class ChatDetailControllerTests: XCTestCase {
    private func sampleVideo() throws -> PreparedUploadFile {
        let repo = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        return try MediaUploadPreparer.prepareFile(at: repo.appendingPathComponent("desktop-flutter/assets/fixtures/sample-video.mp4"), kind: .video)
    }

    func testPrimeFromCacheAndBackgroundFailureKeepCachedMessages() async throws {
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let seeded = ChatMessage(
            id: "cached-1",
            roomID: "r1",
            senderID: "u2",
            senderName: "Alice",
            content: "cached hello",
            timestamp: Date(timeIntervalSince1970: 100)
        )
        try cache.saveMessages(roomID: "r1", messages: [seeded.cacheDraft])

        // 无缓存：primeFromCache 置 isLoading = true 防首帧闪空态
        let emptyController = ChatDetailController(api: MockChatDetailAPIService(), messageCacheStore: cache)
        emptyController.primeFromCache(roomID: "r-empty")
        XCTAssertTrue(emptyController.isLoading)
        XCTAssertTrue(emptyController.messages.isEmpty)

        // 有缓存：primeFromCache 立即填满消息且不置 isLoading = true；后台刷新失败不覆盖缓存也不弹 errorMessage
        let failingAPI = MockChatDetailAPIService(loadError: URLError(.notConnectedToInternet))
        let cachedController = ChatDetailController(api: failingAPI, messageCacheStore: cache)
        cachedController.primeFromCache(roomID: "r1")
        XCTAssertFalse(cachedController.isLoading)
        XCTAssertEqual(cachedController.messages.map { $0.id }, ["cached-1"])

        do {
            try await cachedController.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
            XCTFail("expected offline error")
        } catch { }
        XCTAssertFalse(cachedController.isLoading)
        XCTAssertFalse(cachedController.isSyncing)
        XCTAssertEqual(cachedController.messages.map { $0.id }, ["cached-1"])
        XCTAssertNil(cachedController.errorMessage)
    }

    func testPlaintextVideoUploadsBoundedThumbnailAndRetainsSeparateKeyAfterSendFailure() async throws {
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let media = MockMediaAPIService()
        let controller = ChatDetailController(api: MockChatDetailAPIService(), messageCacheStore: cache,
            mediaAPI: media, messageRuntime: { MessageRuntimeSettings() })
        try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        do {
            _ = try await controller.sendPreparedMedia(files: [sampleVideo()], token: "token", currentUserID: "u1")
            XCTFail("Mock send must fail")
        } catch ChatDetailFailure.sendFailed { }
        let metadata = await media.requestedMetadatas()
        XCTAssertEqual(metadata.count, 2)
        XCTAssertEqual(metadata[0].purpose, "thumbnail")
        XCTAssertEqual(metadata[0].contentType, "image/jpeg")
        XCTAssertGreaterThan(metadata[0].fileSize, 0)
        XCTAssertLessThanOrEqual(metadata[0].fileSize, 1_048_576)
        XCTAssertNil(metadata[1].purpose)
        XCTAssertEqual(controller.messages.first?.status, .failed)
        XCTAssertEqual(controller.messages.first?.attachments.first?.thumbnailKey, "messages/r1/thumbnails_20261027/cover.jpg")
        XCTAssertNotEqual(controller.messages.first?.attachments.first?.key, controller.messages.first?.attachments.first?.thumbnailKey)
    }

    func testNonPersistentAndEncryptedModesNeverUploadPlaintextThumbnail() async throws {
        for mode in [MessageRuntimeSettings(serverStorageMode: "relay_only"), MessageRuntimeSettings(contentAuditMode: "e2ee")] {
            let media = MockMediaAPIService()
            let controller = ChatDetailController(api: MockChatDetailAPIService(),
                messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
                mediaAPI: media, messageRuntime: { mode })
            try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
            _ = try? await controller.sendPreparedMedia(files: [sampleVideo()], token: "token", currentUserID: "u1")
            let metadata = await media.requestedMetadatas()
            XCTAssertEqual(metadata.count, 1)
            XCTAssertNil(metadata.first?.purpose)
            XCTAssertNil(controller.messages.first?.attachments.first?.thumbnailKey)
        }
    }

    func testRuntimeChangeBeforeSendRejectsPreviouslyUploadedThumbnail() async throws {
        let runtime = ThumbnailRuntimeSequence()
        let api = MockChatDetailAPIService()
        let controller = ChatDetailController(api: api,
            messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            mediaAPI: MockMediaAPIService(), messageRuntime: { await runtime.next() })
        try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        do {
            _ = try await controller.sendPreparedMedia(files: [sampleVideo()], token: "token", currentUserID: "u1")
            XCTFail("runtime changed")
        } catch is E2eeOutgoingMessageError { }
        let calls = await api.calls
        XCTAssertFalse(calls.contains { if case .sendRich = $0 { return true }; return false })
        XCTAssertEqual(controller.messages.first?.status, .failed)
    }

    func testThumbnailRetryCachesOnlyPreviewAndNeverMarksOriginalDownloaded() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        let cache = AttachmentFileCache(rootURL: root)
        let preview = try XCTUnwrap(MediaThumbnailGenerator.generate(for: sampleVideo()))
        let media = MockMediaAPIService(downloadData: preview, downloadFailures: 1)
        let controller = ChatDetailController(api: MockChatDetailAPIService(),
            messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            mediaAPI: media, attachmentCache: cache, messageRuntime: { MessageRuntimeSettings() })
        try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        let attachment = ChatMessageAttachment(key: "messages/r1/video.mp4", thumbnailKey: "messages/r1/thumbnails_20261027/cover.jpg")
        do {
            _ = try await controller.resolveAttachmentThumbnail(messageID: "m", attachment: attachment, token: "token")
            XCTFail("first download fails")
        } catch ChatDetailFailure.sendFailed { }
        let resolved = try await controller.resolveAttachmentThumbnail(messageID: "m", attachment: attachment, token: "token")
        XCTAssertEqual(try resolved.map { try Data(contentsOf: $0) }, preview)
        let original = try await cache.resolve(objectKey: attachment.key)
        XCTAssertNil(original)
    }


    func testThumbnailAndMainCommitFailuresRetryUploadInsteadOfSendingLocalKeys() async throws {
        for failure in ["thumbnails_", "images_"] {
            let media = MockMediaAPIService(failingCommitKeyContains: failure)
            let api = MockChatDetailAPIService(sendOutcomes: [.success(ChatMessage(id: "sent", roomID: "r1", senderID: "u1", senderName: "Me", content: "", timestamp: Date()))])
            let controller = ChatDetailController(api: api,
                messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
                mediaAPI: media, messageRuntime: { MessageRuntimeSettings() })
            try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
            _ = try? await controller.sendPreparedMedia(files: [sampleVideo()], token: "token", currentUserID: "u1")
            let failedID = try XCTUnwrap(controller.messages.first?.id)
            let before = await api.richParts
            XCTAssertTrue(before.isEmpty)
            _ = try await controller.resendMessage(messageID: failedID, token: "token")
            let parts = await api.richParts
            XCTAssertEqual(parts.count, 1)
            XCTAssertTrue(parts[0].allSatisfy { $0.key?.hasPrefix("messages/") == true })
            XCTAssertEqual(parts[0].first?.thumbnailKey, "messages/r1/thumbnails_20261027/cover.jpg")
            let requested = await media.requestedMetadatas()
            XCTAssertEqual(requested.filter { $0.purpose == "thumbnail" }.count, 1)
        }
    }

    func testSendFailureRetryReusesCompletedMainAndThumbnailUploads() async throws {
        let media = MockMediaAPIService()
        let api = MockChatDetailAPIService(sendOutcomes: [.failure, .success(ChatMessage(id: "sent", roomID: "r1", senderID: "u1", senderName: "Me", content: "", timestamp: Date()))])
        let controller = ChatDetailController(api: api,
            messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            mediaAPI: media, messageRuntime: { MessageRuntimeSettings() })
        try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        _ = try? await controller.sendPreparedMedia(files: [sampleVideo()], token: "token", currentUserID: "u1")
        let failedID = try XCTUnwrap(controller.messages.first?.id)
        _ = try await controller.resendMessage(messageID: failedID, token: "token")
        let metadata = await media.requestedMetadatas()
        XCTAssertEqual(metadata.count, 2)
        XCTAssertEqual(controller.messages.map(\.id), ["sent"])
    }

    /// 群里反馈：图片发送失败后重发，收件人在图片下看到中文“[图片]”。本地回显用占位摘要充当 content，
    /// 重发时若原样发出，服务端会补一个文字部件。重发请求不能带占位文字。
    func testResendOfCaptionlessImageDoesNotSendPlaceholderSummaryAsText() async throws {
        let media = MockMediaAPIService()
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let api = MockChatDetailAPIService(sendOutcomes: [.failure, .success(ChatMessage(id: "sent", roomID: "r1", senderID: "u1", senderName: "Me", content: "", timestamp: Date()))])
        let first = ChatDetailController(api: api, messageCacheStore: cache, mediaAPI: media, messageRuntime: { MessageRuntimeSettings() })
        try await first.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        _ = try? await first.sendPreparedMedia(files: [sampleVideo()], token: "token", currentUserID: "u1")
        // 重启 App：内存里的上传意图丢失，失败消息从本地缓存恢复，重发走“已上传附件”分支。
        let controller = ChatDetailController(api: api, messageCacheStore: cache, mediaAPI: media, messageRuntime: { MessageRuntimeSettings() })
        try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        let failed = try XCTUnwrap(controller.messages.first { $0.status == .failed })
        XCTAssertFalse(failed.content.isEmpty, "前提：本地回显的 content 是占位摘要")
        _ = try await controller.resendMessage(messageID: failed.id, token: "token")
        let contents = await api.richContents
        XCTAssertEqual(contents.count, 2, "\(contents)")
        XCTAssertNil(contents.last ?? "x", "重发请求带了占位文字：\(String(describing: contents.last))")
    }

    func testInvalidThumbnailDownloadAndCorruptCachedImageCanRecover() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        let cache = AttachmentFileCache(rootURL: root)
        let preview = try XCTUnwrap(MediaThumbnailGenerator.generate(for: sampleVideo()))
        let media = MockMediaAPIService(downloadResponses: [Data("corrupt".utf8), preview])
        let controller = ChatDetailController(api: MockChatDetailAPIService(),
            messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            mediaAPI: media, attachmentCache: cache, messageRuntime: { MessageRuntimeSettings() })
        try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        let key = "messages/r1/thumbnails_20261027/cover.jpg"
        _ = try await cache.save(objectKey: key, data: Data("bad cache".utf8))
        let attachment = ChatMessageAttachment(key: "messages/r1/video.mp4", thumbnailKey: key)
        do {
            _ = try await controller.resolveAttachmentThumbnail(messageID: "m", attachment: attachment, token: "token")
            XCTFail("invalid image")
        } catch { }
        let invalid = try await cache.resolve(objectKey: key)
        XCTAssertNil(invalid)
        let resolved = try await controller.resolveAttachmentThumbnail(messageID: "m", attachment: attachment, token: "token")
        XCTAssertEqual(try resolved.map { try Data(contentsOf: $0) }, preview)
    }

    func testCachedThumbnailSkipsMessageRuntimeCallAndWorksOffline() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        let cache = AttachmentFileCache(rootURL: root)
        let preview = try XCTUnwrap(MediaThumbnailGenerator.generate(for: sampleVideo()))
        let key = "messages/r1/thumbnails_20261027/cached.jpg"
        _ = try await cache.save(objectKey: key, data: preview)
        actor CallCounter { var n = 0; func inc() { n += 1 } }
        let runtimeCalls = CallCounter()
        let controller = ChatDetailController(
            api: MockChatDetailAPIService(),
            messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            mediaAPI: MockMediaAPIService(),
            attachmentCache: cache,
            messageRuntime: {
                await runtimeCalls.inc()
                throw URLError(.notConnectedToInternet)
            }
        )
        try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        let attachment = ChatMessageAttachment(key: "messages/r1/video.mp4", thumbnailKey: key)
        let first = try await controller.resolveAttachmentThumbnail(messageID: "m", attachment: attachment, token: "token")
        let second = try await controller.resolveAttachmentThumbnail(messageID: "m", attachment: attachment, token: "token")
        XCTAssertEqual(try first.map { try Data(contentsOf: $0) }, preview)
        XCTAssertEqual(try second.map { try Data(contentsOf: $0) }, preview)
        let count = await runtimeCalls.n
        XCTAssertEqual(count, 0, "命中磁盘缩略图后不应请求 /settings/general，离线也必须可显示")
    }

    func testEncryptedSendFailureRetryUsesPendingSendAndReusesUploadedCiphertext() async throws {
        let media = MockMediaAPIService()
        let router = ChatAttachmentRouterStub(encryptedData: Data("ciphertext".utf8), sendResult: "encrypted-sent", sendFailures: 1)
        let controller = ChatDetailController(api: MockChatDetailAPIService(),
            messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            mediaAPI: media, attachmentRouter: router)
        try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        _ = try? await controller.sendPreparedMedia(files: [sampleVideo()], token: "token", currentUserID: "u1")
        let failedID = try XCTUnwrap(controller.messages.first?.id)
        _ = try await controller.resendMessage(messageID: failedID, token: "token")
        XCTAssertEqual(router.sendRetries, [false, true])
        let metadata = await media.requestedMetadatas()
        XCTAssertEqual(metadata.count, 1)
        XCTAssertEqual(controller.messages.map(\.id), ["encrypted-sent"])
    }

    func testEncryptedUploadFailureRetryStartsFirstSendInsteadOfRetryingAbsentPending() async throws {
        let media = MockMediaAPIService(failingCommitKeyContains: "images_")
        let router = ChatAttachmentRouterStub(encryptedData: Data("ciphertext".utf8), sendResult: "encrypted-sent")
        let controller = ChatDetailController(api: MockChatDetailAPIService(),
            messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            mediaAPI: media, attachmentRouter: router)
        try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        _ = try? await controller.sendPreparedMedia(files: [sampleVideo()], token: "token", currentUserID: "u1")
        XCTAssertTrue(router.sendRetries.isEmpty)
        let failedID = try XCTUnwrap(controller.messages.first?.id)
        _ = try await controller.resendMessage(messageID: failedID, token: "token")
        XCTAssertEqual(router.sendRetries, [false])
    }

    func testLeavingAndReenteringSameRoomCannotResumeOldUpload() async throws {
        let runtime = PausedThumbnailRuntime()
        let media = MockMediaAPIService()
        let controller = ChatDetailController(api: MockChatDetailAPIService(),
            messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            mediaAPI: media, messageRuntime: { await runtime.next() })
        try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        let file = try sampleVideo()
        let send = Task { try await controller.sendPreparedMedia(files: [file], token: "token", currentUserID: "u1") }
        await runtime.waitForEntry()
        controller.leaveRoom()
        try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        await runtime.resume()
        do { _ = try await send.value; XCTFail("stale upload") } catch { }
        let metadata = await media.requestedMetadatas()
        XCTAssertTrue(metadata.isEmpty)
        XCTAssertEqual(controller.messages.count, 1)
        XCTAssertEqual(controller.messages.first?.status, .failed)
        XCTAssertNil(controller.errorMessage)
    }

    func testEncryptedHistoryResolvesBeforePersistingToMessageCache() async throws {
        let cache = GRDBMessageCacheStore(
            database: try RedCodeDatabase.makeDatabase(inMemory: true)
        )
        let envelope = ChatMessage(
            id: "encrypted",
            roomID: "r1",
            senderID: "u2",
            senderName: "Alice",
            content: "",
            encryptedContent: "Y2lwaGVydGV4dA==",
            encryptionMetadata: ChatEncryptionMetadata(
                protocolName: "mls",
                version: 1,
                epoch: 7,
                senderDeviceID: "d2",
                contentType: "application"
            ),
            timestamp: Date(timeIntervalSince1970: 100)
        )
        let resolved = ChatMessage(
            id: "encrypted",
            roomID: "r1",
            senderID: "u2",
            senderName: "Alice",
            content: "decrypted",
            timestamp: Date(timeIntervalSince1970: 100)
        )
        let api = MockChatDetailAPIService(messages: [envelope])
        let resolver = ChatIncomingResolverStub(result: resolved)
        let controller = ChatDetailController(
            api: api,
            messageCacheStore: cache,
            incomingResolver: resolver
        )

        try await controller.enterRoom(
            roomID: "r1",
            token: "access-token",
            currentUserID: "u1",
            peerUserID: "u2"
        )

        XCTAssertEqual(controller.messages.first?.content, "decrypted")
        XCTAssertEqual(try cache.loadMessages(roomID: "r1").first?.content, "decrypted")
        XCTAssertEqual(resolver.sources, [.history])
    }

    func testEncryptedSendBypassesPlaintextAPIAndRemembersResolvedMessage() async throws {
        let cache = GRDBMessageCacheStore(
            database: try RedCodeDatabase.makeDatabase(inMemory: true)
        )
        let api = MockChatDetailAPIService()
        let resolver = ChatIncomingResolverStub()
        let router = ChatOutgoingRouterStub(result: "encrypted-server-id")
        let controller = ChatDetailController(
            api: api,
            messageCacheStore: cache,
            incomingResolver: resolver,
            outgoingTextRouter: router
        )
        try await controller.enterRoom(
            roomID: "r1",
            token: "access-token",
            currentUserID: "u1",
            peerUserID: "u2"
        )

        let sent = try await controller.sendText(
            "secret",
            token: "access-token",
            currentUserID: "u1",
            currentUserName: "Me"
        )

        XCTAssertEqual(sent?.id, "encrypted-server-id")
        XCTAssertEqual(sent?.content, "secret")
        XCTAssertEqual(controller.messages.map(\.id), ["encrypted-server-id"])
        XCTAssertEqual(resolver.rememberedMessages.map(\.id), ["encrypted-server-id"])
        XCTAssertEqual(router.calls.first?.peerUserID, "u2")
        let apiCalls = await api.calls
        XCTAssertFalse(apiCalls.contains { call in
            if case .sendText = call { return true }
            return false
        })
    }

    func testEnterRoomMergesCachedAndRemoteMessagesAndMarksLatestIncomingRead() async throws {
        let cache = GRDBMessageCacheStore(
            database: try RedCodeDatabase.makeDatabase(inMemory: true)
        )
        try cache.saveMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(
                id: "cached",
                roomID: "r1",
                senderID: "u1",
                senderName: "Me",
                content: "cached",
                timestamp: Date(timeIntervalSince1970: 100)
            ),
        ])
        let api = MockChatDetailAPIService(messages: [
            ChatMessage(
                id: "remote",
                roomID: "r1",
                senderID: "u2",
                senderName: "Alice",
                content: "remote",
                timestamp: Date(timeIntervalSince1970: 200)
            ),
        ])
        let controller = ChatDetailController(api: api, messageCacheStore: cache)

        try await controller.enterRoom(roomID: "r1", token: "access-token", currentUserID: "u1")

        // 019 T044 离线对账：服务端这页不满（已到最早一条）且不含 "cached"，说明它对本人已不可见（离线期间被撤回 / 隐藏），删除。
        XCTAssertEqual(controller.messages.map(\.id), ["remote"])
        XCTAssertEqual(try cache.loadMessages(roomID: "r1").map(\.id), ["remote"])
        XCTAssertFalse(controller.isLoading)
        XCTAssertNil(controller.errorMessage)
        let calls = await api.calls
        XCTAssertEqual(calls, [
            .loadMessages(roomID: "r1", token: "access-token", limit: 50),
            .markRead(roomID: "r1", messageID: "remote", token: "access-token"),
        ])
    }

    func testSendTextReplacesPendingMessageWithServerMessage() async throws {
        let cache = GRDBMessageCacheStore(
            database: try RedCodeDatabase.makeDatabase(inMemory: true)
        )
        let api = MockChatDetailAPIService(sendOutcomes: [
            .success(
                ChatMessage(
                    id: "server",
                    roomID: "r1",
                    senderID: "u1",
                    senderName: "Me",
                    content: "hello",
                    timestamp: Date(timeIntervalSince1970: 200)
                )
            ),
        ])
        let controller = ChatDetailController(api: api, messageCacheStore: cache)
        try await controller.enterRoom(roomID: "r1", token: "access-token", currentUserID: "u1")

        let sent = try await controller.sendText(
            " hello ",
            token: "access-token",
            currentUserID: "u1",
            currentUserName: "Me"
        )

        XCTAssertEqual(sent?.id, "server")
        XCTAssertEqual(controller.messages.map(\.id), ["server"])
        XCTAssertEqual(controller.messages.first?.status, .sent)
        XCTAssertEqual(try cache.loadMessages(roomID: "r1").map(\.id), ["server"])
        let calls = await api.calls
        XCTAssertTrue(calls.contains(.sendText(roomID: "r1", content: "hello", quotedMessageID: nil, token: "access-token")))
    }

    /// 缓存写入失败（磁盘满、数据库被锁）不能让会话页发不了消息：发送照常完成，`isSending` 复位，之后还能再发。
    func testSendTextSurvivesCacheWriteFailureAndDoesNotLeaveIsSendingStuck() async throws {
        let inner = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let cache = SaveFailingCacheStore(inner)
        func serverMessage(_ id: String, _ text: String) -> ChatMessage {
            ChatMessage(id: id, roomID: "r1", senderID: "u1", senderName: "Me", content: text,
                        timestamp: Date(timeIntervalSince1970: 200))
        }
        let api = MockChatDetailAPIService(sendOutcomes: [
            .success(serverMessage("s1", "one")),
            .success(serverMessage("s2", "two")),
        ])
        let controller = ChatDetailController(api: api, messageCacheStore: cache)
        try await controller.enterRoom(roomID: "r1", token: "access-token", currentUserID: "u1")
        cache.failSaves = true

        let first = try await controller.sendText("one", token: "access-token", currentUserID: "u1", currentUserName: "Me")
        XCTAssertEqual(first?.id, "s1", "缓存写失败时发送仍然成功")
        XCTAssertFalse(controller.isSending, "isSending 必须复位")
        XCTAssertEqual(controller.messages.first?.status, .sent)

        let second = try await controller.sendText("two", token: "access-token", currentUserID: "u1", currentUserName: "Me")
        XCTAssertEqual(second?.id, "s2", "之后还能继续发送")
        XCTAssertFalse(controller.isSending)
    }

    /// 服务端不再回推发送设备时，会话列表靠 onMessageSent 更新：失败不回调，重发成功后回调一次。
    func testOnMessageSentFiresOnlyAfterHTTPConfirmation() async throws {
        let cache = GRDBMessageCacheStore(
            database: try RedCodeDatabase.makeDatabase(inMemory: true)
        )
        let api = MockChatDetailAPIService(sendOutcomes: [
            .failure,
            .success(
                ChatMessage(
                    id: "server",
                    roomID: "r1",
                    senderID: "u1",
                    senderName: "Me",
                    content: "hi",
                    timestamp: Date(timeIntervalSince1970: 300)
                )
            ),
        ])
        let controller = ChatDetailController(api: api, messageCacheStore: cache)
        var notified: [String] = []
        controller.onMessageSent = { notified.append($0.id) }
        try await controller.enterRoom(roomID: "r1", token: "access-token", currentUserID: "u1")

        _ = try? await controller.sendText("hi", token: "access-token", currentUserID: "u1", currentUserName: "Me")
        XCTAssertEqual(notified, [])

        let failed = try XCTUnwrap(controller.messages.first)
        _ = try await controller.resendMessage(messageID: failed.id, token: "access-token")
        XCTAssertEqual(notified, ["server"])
    }

    func testSendFailureKeepsFailedPendingMessageAndResendReplacesIt() async throws {
        let cache = GRDBMessageCacheStore(
            database: try RedCodeDatabase.makeDatabase(inMemory: true)
        )
        let api = MockChatDetailAPIService(sendOutcomes: [
            .failure,
            .success(
                ChatMessage(
                    id: "server",
                    roomID: "r1",
                    senderID: "u1",
                    senderName: "Me",
                    content: "retry me",
                    timestamp: Date(timeIntervalSince1970: 300)
                )
            ),
        ])
        let controller = ChatDetailController(api: api, messageCacheStore: cache)
        try await controller.enterRoom(roomID: "r1", token: "access-token", currentUserID: "u1")

        do {
            _ = try await controller.sendText(
                "retry me",
                token: "access-token",
                currentUserID: "u1",
                currentUserName: "Me"
            )
            XCTFail("Expected send failure")
        } catch ChatDetailFailure.sendFailed {
            // expected
        }

        let failed = try XCTUnwrap(controller.messages.first)
        XCTAssertTrue(failed.id.hasPrefix("local-"))
        XCTAssertEqual(failed.status, .failed)
        XCTAssertNotNil(controller.errorMessage)

        let resent = try await controller.resendMessage(messageID: failed.id, token: "access-token")

        XCTAssertEqual(resent?.id, "server")
        XCTAssertEqual(controller.messages.map(\.id), ["server"])
        XCTAssertEqual(controller.messages.first?.status, .sent)
    }

    func testToggleReactionUsesAddOrRemoveAndUpdatesMessage() async throws {
        let cache = GRDBMessageCacheStore(
            database: try RedCodeDatabase.makeDatabase(inMemory: true)
        )
        let api = MockChatDetailAPIService(
            messages: [
                ChatMessage(
                    id: "m1",
                    roomID: "r1",
                    senderID: "u2",
                    senderName: "Alice",
                    content: "hello",
                    timestamp: Date(timeIntervalSince1970: 100)
                ),
            ],
            addReactionSummaries: [
                MessageReactionSummary(reactionKey: "👍", count: 1, hasSelf: true),
            ],
            removeReactionSummaries: []
        )
        let controller = ChatDetailController(api: api, messageCacheStore: cache)
        try await controller.enterRoom(roomID: "r1", token: "access-token", currentUserID: "u1")

        try await controller.toggleReaction(messageID: "m1", reactionKey: "👍", token: "access-token")

        XCTAssertEqual(controller.messages.first?.reactions, [
            MessageReactionSummary(reactionKey: "👍", count: 1, hasSelf: true),
        ])

        try await controller.toggleReaction(messageID: "m1", reactionKey: "👍", token: "access-token")

        XCTAssertEqual(controller.messages.first?.reactions, [])
        let calls = await api.calls
        XCTAssertTrue(calls.contains(.addReaction(roomID: "r1", messageID: "m1", reactionKey: "👍", token: "access-token")))
        XCTAssertTrue(calls.contains(.removeReaction(roomID: "r1", messageID: "m1", reactionKey: "👍", token: "access-token")))
    }

    // MARK: 回应计数按服务端汇总（011 T032 观察 O1 的 iOS 核对）

    private func reactionFixture(
        fetched: [MessageReactionSummary] = [MessageReactionSummary(reactionKey: "👍", count: 1, hasSelf: false)]
    ) async throws -> (MockChatDetailAPIService, ChatDetailController) {
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let api = MockChatDetailAPIService(
            messages: [
                ChatMessage(id: "m1", roomID: "r1", senderID: "u2", senderName: "Alice", content: "hola",
                            timestamp: Date(timeIntervalSince1970: 100)),
            ],
            fetchedReactionSummaries: fetched
        )
        let controller = ChatDetailController(api: api, messageCacheStore: cache)
        try await controller.enterRoom(roomID: "r1", token: "access-token", currentUserID: "u1")
        return (api, controller)
    }

    /// 同一条回应的 add 事件重复投递（旧服务端对重复添加也广播）：每次都按服务端汇总覆盖，计数不累加。
    func testRefreshReactionsOverwritesWithServerSummaryInsteadOfAccumulating() async throws {
        let (api, controller) = try await reactionFixture()
        try controller.applyReactionSummaries(messageID: "m1", reactions: [
            MessageReactionSummary(reactionKey: "👍", count: 2, hasSelf: false),
        ])

        try await controller.refreshReactions(messageID: "m1", token: "access-token")
        try await controller.refreshReactions(messageID: "m1", token: "access-token")

        XCTAssertEqual(controller.messages.first?.reactions, [
            MessageReactionSummary(reactionKey: "👍", count: 1, hasSelf: false),
        ], "本地错误的 2 被服务端汇总校正为 1，重复事件不再 +1")
        let fetches = await api.calls.filter { $0 == .fetchReactions(roomID: "r1", messageID: "m1", token: "access-token") }
        XCTAssertEqual(fetches.count, 2)
    }

    func testRefreshReactionsSkipsRequestWhenMessageIsNotLoaded() async throws {
        let (api, controller) = try await reactionFixture()

        try await controller.refreshReactions(messageID: "m-missing", token: "access-token")

        let calls = await api.calls
        XCTAssertFalse(calls.contains { if case .fetchReactions = $0 { return true } else { return false } })
    }

    func testRefreshReactionsFailureKeepsLocalReactions() async throws {
        let (api, controller) = try await reactionFixture()
        let local = [MessageReactionSummary(reactionKey: "❤️", count: 1, hasSelf: true)]
        try controller.applyReactionSummaries(messageID: "m1", reactions: local)
        await api.setFetchReactionsHook { throw NetworkFailure(kind: .server, message: "500", statusCode: 500) }

        do {
            try await controller.refreshReactions(messageID: "m1", token: "access-token")
            XCTFail("请求失败应抛出")
        } catch {}

        XCTAssertEqual(controller.messages.first?.reactions, local)
    }

    /// 请求期间离开房间 / 切换账号：结果丢弃，不写进新账号的页面与缓存。
    func testRefreshReactionsDiscardsResultAfterAccountSwitch() async throws {
        let (api, controller) = try await reactionFixture(fetched: [
            MessageReactionSummary(reactionKey: "👍", count: 5, hasSelf: false),
        ])
        let gate = AsyncGate()
        await api.setFetchReactionsHook { await gate.wait() }

        let refresh = Task { try await controller.refreshReactions(messageID: "m1", token: "access-token") }
        while await !api.calls.contains(.fetchReactions(roomID: "r1", messageID: "m1", token: "access-token")) {
            await Task.yield()
        }
        controller.leaveRoom()
        try await controller.enterRoom(roomID: "r1", token: "other-token", currentUserID: "u9")
        await gate.open()
        try await refresh.value

        XCTAssertEqual(controller.messages.first?.reactions ?? [], [], "上一账号的回应汇总不写入")
    }

    func testSendPreparedMediaUploadsCommitsAndSendsRichMessage() async throws {
        let cache = GRDBMessageCacheStore(
            database: try RedCodeDatabase.makeDatabase(inMemory: true)
        )
        let tempURL = FileManager.default.temporaryDirectory
            .appendingPathComponent("ios-media-test-\(UUID().uuidString).png")
        try Data("image-bytes".utf8).write(to: tempURL)
        defer { try? FileManager.default.removeItem(at: tempURL) }

        let prepared = try MediaUploadPreparer.prepareFile(
            at: tempURL,
            kind: .image,
            fileName: "image.png",
            contentType: "image/png"
        )
        let api = MockChatDetailAPIService(sendOutcomes: [
            .success(
                ChatMessage(
                    id: "server-media",
                    roomID: "r1",
                    senderID: "u1",
                    senderName: "Me",
                    content: "[图片]",
                    messageType: .image,
                    timestamp: Date(timeIntervalSince1970: 300),
                    parts: [
                        ChatMessagePart(
                            position: 0,
                            partType: .image,
                            attachment: ChatMessageAttachment(
                                key: "messages/r1/images_20260704/abc.png",
                                name: "image.png",
                                mimeType: "image/png",
                                size: Int64(Data("image-bytes".utf8).count)
                            )
                        ),
                    ]
                )
            ),
        ])
        let media = MockMediaAPIService()
        let controller = ChatDetailController(
            api: api,
            messageCacheStore: cache,
            mediaAPI: media,
            attachmentCache: AttachmentFileCache(rootURL: FileManager.default.temporaryDirectory)
        )
        try await controller.enterRoom(roomID: "r1", token: "access-token", currentUserID: "u1")

        let sent = try await controller.sendPreparedMedia(
            files: [prepared],
            token: "access-token",
            currentUserID: "u1",
            currentUserName: "Me"
        )

        XCTAssertEqual(sent?.id, "server-media")
        XCTAssertEqual(controller.messages.map(\.id), ["server-media"])
        XCTAssertEqual(controller.messages.first?.attachments.first?.key, "messages/r1/images_20260704/abc.png")
        let calls = await api.calls
        XCTAssertTrue(calls.contains(.sendRich(roomID: "r1", partTypes: [.image], token: "access-token")))
        let mediaCalls = await media.recordedCalls()
        XCTAssertEqual(mediaCalls, [
            .request(roomID: "r1", partType: .image, fileName: "image.png"),
            .upload(contentType: "image/png", byteCount: 11),
            .commit(roomID: "r1", key: "messages/r1/images_20260704/abc.png", byteCount: 11),
        ])
    }

    func testEncryptedAttachmentUploadsCiphertextAndBypassesRichMessageAPI() async throws {
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let tempURL = FileManager.default.temporaryDirectory
            .appendingPathComponent("ios-e2ee-media-\(UUID().uuidString).png")
        let plaintext = Data("image-bytes".utf8)
        try plaintext.write(to: tempURL)
        defer { try? FileManager.default.removeItem(at: tempURL) }
        let preparedFile = try MediaUploadPreparer.prepareFile(
            at: tempURL,
            kind: .image,
            fileName: "image.png",
            contentType: "image/png"
        )
        let media = MockMediaAPIService()
        let attachmentRouter = ChatAttachmentRouterStub(
            encryptedData: Data("opaque-ciphertext-and-tag".utf8),
            sendResult: "encrypted-media-id"
        )
        let resolver = ChatIncomingResolverStub()
        let api = MockChatDetailAPIService()
        let controller = ChatDetailController(
            api: api,
            messageCacheStore: cache,
            mediaAPI: media,
            attachmentCache: AttachmentFileCache(rootURL: FileManager.default.temporaryDirectory),
            incomingResolver: resolver,
            attachmentRouter: attachmentRouter,
            messageRuntime: { MessageRuntimeSettings() }
        )
        try await controller.enterRoom(
            roomID: "r1",
            token: "access-token",
            currentUserID: "u1",
            peerUserID: "u2"
        )

        let sent = try await controller.sendPreparedMedia(
            files: [preparedFile],
            token: "access-token",
            currentUserID: "u1",
            currentUserName: "Me"
        )

        XCTAssertEqual(sent?.id, "encrypted-media-id")
        XCTAssertEqual(sent?.attachments.first?.key, "messages/r1/images_20260704/abc.png")
        XCTAssertEqual(resolver.rememberedMessages.map(\.id), ["encrypted-media-id"])
        let uploaded = await media.uploadedData()
        XCTAssertEqual(uploaded, Data("opaque-ciphertext-and-tag".utf8))
        XCTAssertNotEqual(uploaded, plaintext)
        let committed = await media.committedMetadata()
        XCTAssertEqual(committed?.fileSize, Int64(uploaded?.count ?? 0))
        XCTAssertEqual(committed?.hashValue, uploaded.map(MediaUploadPreparer.sha256Hex(data:)))
        let requested = await media.requestedMetadata()
        XCTAssertNil(requested?.hashValue)
        XCTAssertNil(requested?.hashAlgorithm)
        let apiCalls = await api.calls
        XCTAssertFalse(apiCalls.contains { call in
            if case .sendRich = call { return true }
            return false
        })
    }

    func testEncryptedAttachmentDownloadCachesOnlyDecryptedBytes() async throws {
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let root = FileManager.default.temporaryDirectory
            .appendingPathComponent("ios-e2ee-download-\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: root) }
        let ciphertext = Data("ciphertext".utf8)
        let plaintext = Data("decrypted-file".utf8)
        let media = MockMediaAPIService(downloadData: ciphertext)
        let attachmentRouter = ChatAttachmentRouterStub(decryptedData: plaintext)
        let controller = ChatDetailController(
            api: MockChatDetailAPIService(),
            messageCacheStore: cache,
            mediaAPI: media,
            attachmentCache: AttachmentFileCache(rootURL: root),
            attachmentRouter: attachmentRouter
        )
        try await controller.enterRoom(
            roomID: "r1",
            token: "access-token",
            currentUserID: "u1",
            peerUserID: "u2"
        )
        let attachment = ChatMessageAttachment(
            key: "messages/r1/file.enc",
            name: "file.txt",
            mimeType: "text/plain",
            size: Int64(plaintext.count)
        )

        let fileURL = try await controller.resolveAttachmentFile(
            messageID: "m1",
            attachment: attachment,
            token: "access-token"
        )

        let resolvedURL = try XCTUnwrap(fileURL)
        XCTAssertEqual(try Data(contentsOf: resolvedURL), plaintext)
        XCTAssertEqual(attachmentRouter.decryptedCiphertexts, [ciphertext])
    }

    func testEncryptedAttachmentChecksKeyMaterialBeforeReturningCachedFile() async throws {
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let root = FileManager.default.temporaryDirectory
            .appendingPathComponent("ios-e2ee-cached-download-\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: root) }
        let attachmentCache = AttachmentFileCache(rootURL: root)
        let objectKey = "messages/r1/file.enc"
        _ = try await attachmentCache.save(
            objectKey: objectKey,
            data: Data("cached-plaintext".utf8),
            suggestedExtension: "txt",
            mimeType: "text/plain"
        )
        let attachmentRouter = ChatAttachmentRouterStub(missingEncryptedMaterial: true)
        let controller = ChatDetailController(
            api: MockChatDetailAPIService(),
            messageCacheStore: cache,
            mediaAPI: MockMediaAPIService(),
            attachmentCache: attachmentCache,
            attachmentRouter: attachmentRouter
        )
        try await controller.enterRoom(
            roomID: "r1",
            token: "access-token",
            currentUserID: "u1",
            peerUserID: "u2"
        )

        do {
            _ = try await controller.resolveAttachmentFile(
                messageID: "m1",
                attachment: ChatMessageAttachment(
                    key: objectKey,
                    name: "file.txt",
                    mimeType: "text/plain",
                    size: 16
                ),
                token: "access-token"
            )
            XCTFail("Ready 下密钥材料缺失时不得返回缓存文件")
        } catch let error as E2eeDirectMessageError {
            XCTAssertEqual(error.message, "E2EE 附件密钥材料缺失")
        }
    }

    func testEncryptedAttachmentRuntimeChangeAfterSigningDoesNotUpload() async throws {
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let tempURL = FileManager.default.temporaryDirectory
            .appendingPathComponent("ios-e2ee-runtime-change-\(UUID().uuidString).png")
        try Data("image-bytes".utf8).write(to: tempURL)
        defer { try? FileManager.default.removeItem(at: tempURL) }
        let preparedFile = try MediaUploadPreparer.prepareFile(
            at: tempURL,
            kind: .image,
            fileName: "image.png",
            contentType: "image/png"
        )
        let media = MockMediaAPIService()
        let attachmentRouter = ChatAttachmentRouterStub(encryptionRequiredResults: [true, false])
        let controller = ChatDetailController(
            api: MockChatDetailAPIService(),
            messageCacheStore: cache,
            mediaAPI: media,
            attachmentRouter: attachmentRouter
        )
        try await controller.enterRoom(
            roomID: "r1",
            token: "access-token",
            currentUserID: "u1",
            peerUserID: "u2"
        )

        do {
            _ = try await controller.sendPreparedMedia(
                files: [preparedFile],
                token: "access-token",
                currentUserID: "u1",
                currentUserName: "Me"
            )
            XCTFail("签名等待期间 runtime 变化必须阻断上传")
        } catch let error as E2eeOutgoingMessageError {
            XCTAssertTrue(error.message.contains("runtime 已变化"))
        }
        let mediaCalls = await media.recordedCalls()
        XCTAssertEqual(mediaCalls, [
            .request(roomID: "r1", partType: .image, fileName: "image.png"),
        ])
    }
}

@MainActor
private final class ChatIncomingResolverStub: IncomingChatMessageResolving {
    let result: ChatMessage?
    private(set) var sources: [E2eeMessageSource] = []
    private(set) var rememberedMessages: [ChatMessage] = []

    init(result: ChatMessage? = nil) {
        self.result = result
    }

    func resolve(
        _ message: ChatMessage,
        source: E2eeMessageSource,
        accountID: String,
        token: String,
        cachedMessage: ChatMessage?
    ) async throws -> ChatMessage {
        sources.append(source)
        return result ?? message
    }

    func rememberResolved(_ message: ChatMessage, accountID: String) {
        rememberedMessages.append(message)
    }
}

private struct ChatOutgoingRouterCall: Equatable {
    let roomID: String
    let peerUserID: String?
    let retry: Bool
}

@MainActor
private final class ChatOutgoingRouterStub: OutgoingTextMessageRouting {
    let result: String?
    private(set) var calls: [ChatOutgoingRouterCall] = []

    init(result: String?) {
        self.result = result
    }

    func send(
        roomID: String,
        peerUserID: String?,
        text: String,
        retry: Bool,
        quotedMessageID: String?,
        accountID: String,
        token: String
    ) async throws -> String? {
        calls.append(ChatOutgoingRouterCall(roomID: roomID, peerUserID: peerUserID, retry: retry))
        return result
    }
}

@MainActor
private final class ChatAttachmentRouterStub: AttachmentMessageRouting {
    let encryptedData: Data?
    let sendResult: String?
    let decryptedData: Data?
    let missingEncryptedMaterial: Bool
    private var encryptionRequiredResults: [Bool]
    private(set) var decryptedCiphertexts: [Data] = []
    private(set) var sendRetries: [Bool] = []
    private var sendFailures: Int

    init(
        encryptedData: Data? = nil,
        sendResult: String? = nil,
        decryptedData: Data? = nil,
        missingEncryptedMaterial: Bool = false,
        encryptionRequiredResults: [Bool] = [],
        sendFailures: Int = 0
    ) {
        self.encryptedData = encryptedData
        self.sendResult = sendResult
        self.decryptedData = decryptedData
        self.missingEncryptedMaterial = missingEncryptedMaterial
        self.encryptionRequiredResults = encryptionRequiredResults
        self.sendFailures = sendFailures
    }

    func encryptionRequired(accountID: String) throws -> Bool {
        if !encryptionRequiredResults.isEmpty {
            return encryptionRequiredResults.removeFirst()
        }
        return encryptedData != nil
    }

    func prepareUpload(
        roomID: String,
        objectKey: String,
        name: String,
        mimeType: String,
        size: Int64,
        partPosition: UInt32,
        plaintext: Data,
        accountID: String
    ) throws -> E2eePreparedAttachment? {
        guard let encryptedData else { return nil }
        return E2eePreparedAttachment(
            ciphertext: encryptedData,
            part: E2eeAttachmentPart(
                partKey: "11111111-1111-1111-1111-111111111111",
                objectKey: objectKey,
                name: name,
                mimeType: mimeType,
                size: size,
                partPosition: partPosition,
                nonce: Data(repeating: 2, count: 12),
                dek: Data(repeating: 3, count: 32)
            )
        )
    }

    func send(
        roomID: String,
        peerUserID: String?,
        parts: [E2eeAttachmentPart],
        text: String?,
        retry: Bool,
        quotedMessageID: String?,
        accountID: String,
        token: String
    ) async throws -> String? {
        sendRetries.append(retry)
        if sendFailures > 0 { sendFailures -= 1; throw ChatDetailFailure.sendFailed }
        return sendResult
    }

    func decryptDownload(
        roomID: String,
        messageID: String,
        objectKey: String,
        ciphertext: Data,
        accountID: String
    ) async throws -> Data? {
        decryptedCiphertexts.append(ciphertext)
        return decryptedData
    }

    func downloadIsEncrypted(
        messageID: String,
        objectKey: String,
        accountID: String
    ) async throws -> Bool {
        if missingEncryptedMaterial {
            throw E2eeDirectMessageError("E2EE 附件密钥材料缺失")
        }
        return decryptedData != nil
    }
}

enum ChatDetailCall: Equatable, Sendable {
    case loadMessages(roomID: String, token: String, limit: Int)
    case sendText(roomID: String, content: String, quotedMessageID: String?, token: String)
    case markRead(roomID: String, messageID: String, token: String)
    case addReaction(roomID: String, messageID: String, reactionKey: String, token: String)
    case removeReaction(roomID: String, messageID: String, reactionKey: String, token: String)
    case fetchReactions(roomID: String, messageID: String, token: String)
    case sendRich(roomID: String, partTypes: [ChatMessageType], token: String)
}

enum ChatDetailFailure: Error, Sendable {
    case sendFailed
}

enum SendOutcome: Sendable {
    case success(ChatMessage)
    case failure
}

actor MockChatDetailAPIService: ChatAPIService {
    private(set) var calls: [ChatDetailCall] = []
    private(set) var richParts: [[OutgoingMessagePart]] = []
    private(set) var richContents: [String?] = []

    private let messages: [ChatMessage]
    private let loadError: (any Error)?
    private var sendOutcomes: [SendOutcome]
    private let addReactionSummaries: [MessageReactionSummary]
    private let removeReactionSummaries: [MessageReactionSummary]
    private let fetchedReactionSummaries: [MessageReactionSummary]

    init(
        messages: [ChatMessage] = [],
        loadError: (any Error)? = nil,
        sendOutcomes: [SendOutcome] = [],
        addReactionSummaries: [MessageReactionSummary] = [],
        removeReactionSummaries: [MessageReactionSummary] = [],
        fetchedReactionSummaries: [MessageReactionSummary] = []
    ) {
        self.messages = messages
        self.loadError = loadError
        self.sendOutcomes = sendOutcomes
        self.addReactionSummaries = addReactionSummaries
        self.removeReactionSummaries = removeReactionSummaries
        self.fetchedReactionSummaries = fetchedReactionSummaries
    }

    func fetchChats(token: String) async throws -> [ChatSummary] {
        []
    }

    func loadMessages(
        roomID: String,
        token: String,
        limit: Int,
        beforeID: String?,
        sinceID: String?
    ) async throws -> [ChatMessage] {
        calls.append(.loadMessages(roomID: roomID, token: token, limit: limit))
        if let loadError { throw loadError }
        return messages
    }

    func sendTextMessage(
        roomID: String,
        content: String,
        quotedMessageID: String?,
        token: String
    ) async throws -> ChatMessage {
        calls.append(.sendText(roomID: roomID, content: content, quotedMessageID: quotedMessageID, token: token))
        let outcome = sendOutcomes.isEmpty ? .failure : sendOutcomes.removeFirst()
        switch outcome {
        case .success(let message):
            return message
        case .failure:
            throw ChatDetailFailure.sendFailed
        }
    }

    func sendRichMessage(
        roomID: String,
        content: String?,
        parts: [OutgoingMessagePart],
        quotedMessageID: String?,
        token: String
    ) async throws -> ChatMessage {
        calls.append(.sendRich(roomID: roomID, partTypes: parts.map(\.type), token: token))
        richParts.append(parts)
        richContents.append(content)
        let outcome = sendOutcomes.isEmpty ? .failure : sendOutcomes.removeFirst()
        switch outcome {
        case .success(let message):
            return message
        case .failure:
            throw ChatDetailFailure.sendFailed
        }
    }

    func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {
        calls.append(.markRead(roomID: roomID, messageID: messageID, token: token))
    }

    func deleteChat(roomID: String, token: String) async throws {}

    func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage {
        ChatMessage(
            id: messageID,
            roomID: roomID,
            senderID: "u1",
            senderName: "Me",
            content: "",
            timestamp: Date(timeIntervalSince1970: 1),
            isDeleted: true
        )
    }

    private var pinFailure: Error?

    func setPinFailure(_ failure: Error?) { pinFailure = failure }

    func setMessagePinned(roomID: String, messageID: String, pinned: Bool, token: String) async throws {
        if let pinFailure { throw pinFailure }
    }

    func addMessageReaction(
        roomID: String,
        messageID: String,
        reactionKey: String,
        token: String
    ) async throws -> [MessageReactionSummary] {
        calls.append(.addReaction(roomID: roomID, messageID: messageID, reactionKey: reactionKey, token: token))
        return addReactionSummaries
    }

    func removeMessageReaction(
        roomID: String,
        messageID: String,
        reactionKey: String,
        token: String
    ) async throws -> [MessageReactionSummary] {
        calls.append(.removeReaction(roomID: roomID, messageID: messageID, reactionKey: reactionKey, token: token))
        return removeReactionSummaries
    }

    /// 回应汇总请求的钩子：可抛错模拟失败，或挂起等待测试推进（模拟请求期间切换账号）。
    private var fetchReactionsHook: (@Sendable () async throws -> Void)?

    func setFetchReactionsHook(_ hook: (@Sendable () async throws -> Void)?) {
        fetchReactionsHook = hook
    }

    func fetchMessageReactions(roomID: String, messageID: String, token: String) async throws -> [MessageReactionSummary] {
        calls.append(.fetchReactions(roomID: roomID, messageID: messageID, token: token))
        if let fetchReactionsHook { try await fetchReactionsHook() }
        return fetchedReactionSummaries
    }
}

enum MediaCall: Equatable, Sendable {
    case request(roomID: String, partType: MediaPartType, fileName: String)
    case upload(contentType: String?, byteCount: Int)
    case commit(roomID: String, key: String, byteCount: Int64)
}

actor MockMediaAPIService: MediaAPIService {
    private(set) var calls: [MediaCall] = []
    private var lastUploadedData: Data?
    private var lastCommittedMetadata: MediaUploadMetadata?
    private var lastRequestedMetadata: MediaUploadMetadata?
    private var allRequestedMetadata: [MediaUploadMetadata] = []
    private var downloadFailures = 0
    private let failingCommitKeyContains: String?
    private var commitFailed = false
    private var downloadResponses: [Data]
    private let downloadData: Data
    private var uploadHook: (@Sendable () async throws -> Void)?
    nonisolated let multipart = MultipartMockState()

    func setUploadHook(_ hook: (@Sendable () async throws -> Void)?) { uploadHook = hook }

    init(downloadData: Data = Data(), downloadFailures: Int = 0, failingCommitKeyContains: String? = nil, downloadResponses: [Data] = []) {
        self.downloadData = downloadData
        self.downloadFailures = downloadFailures
        self.failingCommitKeyContains = failingCommitKeyContains
        self.downloadResponses = downloadResponses
    }

    func recordedCalls() -> [MediaCall] {
        calls
    }

    func uploadedData() -> Data? { lastUploadedData }
    func committedMetadata() -> MediaUploadMetadata? { lastCommittedMetadata }
    func requestedMetadata() -> MediaUploadMetadata? { lastRequestedMetadata }
    func requestedMetadatas() -> [MediaUploadMetadata] { allRequestedMetadata }

    func requestUserAvatarUpload(metadata: MediaUploadMetadata, token: String) async throws -> DirectUploadDescriptor {
        DirectUploadDescriptor(key: "avatars/u1.png", signature: nil)
    }

    func commitUserAvatarUpload(key: String, token: String) async throws -> MediaCommitResult {
        MediaCommitResult(success: true, message: "ok", avatarURL: nil)
    }

    func userAvatarDownloadURL(userID: String?, token: String, expiresInSeconds: Int) async throws -> URL? {
        nil
    }

    func requestRoomAvatarUpload(roomID: String, metadata: MediaUploadMetadata, token: String) async throws -> DirectUploadDescriptor {
        DirectUploadDescriptor(key: "room_avatars/\(roomID)/avatar.png", signature: nil)
    }

    func commitRoomAvatarUpload(roomID: String, key: String, token: String) async throws -> MediaCommitResult {
        MediaCommitResult(success: true, message: "ok", avatarURL: nil)
    }

    func roomAvatarDownloadURL(roomID: String, token: String, expiresInSeconds: Int) async throws -> URL? {
        nil
    }

    func requestMessageAttachmentUpload(
        roomID: String,
        partType: MediaPartType,
        metadata: MediaUploadMetadata,
        token: String
    ) async throws -> DirectUploadDescriptor {
        lastRequestedMetadata = metadata
        allRequestedMetadata.append(metadata)
        calls.append(.request(roomID: roomID, partType: partType, fileName: metadata.fileName))
        return DirectUploadDescriptor(
            key: metadata.purpose == "thumbnail" ? "messages/r1/thumbnails_20261027/cover.jpg" : "messages/r1/images_20260704/abc.png",
            signature: DirectUploadSignature(
                url: URL(string: "http://storage.local/mock-bucket/messages/r1/images_20260704/abc.png")!,
                method: .put,
                headers: [:],
                key: "messages/r1/images_20260704/abc.png"
            )
        )
    }

    func commitMessageAttachmentUpload(
        roomID: String,
        key: String,
        metadata: MediaUploadMetadata,
        token: String
    ) async throws {
        lastCommittedMetadata = metadata
        calls.append(.commit(roomID: roomID, key: key, byteCount: metadata.fileSize))
        if let failingCommitKeyContains, key.contains(failingCommitKeyContains), !commitFailed {
            commitFailed = true
            throw ChatDetailFailure.sendFailed
        }
    }

    func messageAttachmentDownloadURL(
        roomID: String,
        key: String,
        token: String,
        expiresInSeconds: Int
    ) async throws -> URL? {
        URL(string: "http://storage.local/mock-bucket/\(key)")
    }

    func upload(data: Data, using signature: DirectUploadSignature, defaultContentType: String?) async throws {
        if let uploadHook { try await uploadHook() }
        lastUploadedData = data
        calls.append(.upload(contentType: defaultContentType, byteCount: data.count))
    }

    func download(from url: URL) async throws -> Data {
        if downloadFailures > 0 { downloadFailures -= 1; throw ChatDetailFailure.sendFailed }
        return downloadResponses.isEmpty ? downloadData : downloadResponses.removeFirst()
    }
}

private actor ThumbnailRuntimeSequence {
    private var calls = 0
    func next() -> MessageRuntimeSettings {
        calls += 1
        return calls >= 5 ? MessageRuntimeSettings(contentAuditMode: "e2ee") : MessageRuntimeSettings()
    }
}

private actor PausedThumbnailRuntime {
    private var entered = false
    private var continuation: CheckedContinuation<MessageRuntimeSettings, Never>?
    func next() async -> MessageRuntimeSettings {
        if entered { return MessageRuntimeSettings() }
        entered = true
        return await withCheckedContinuation { continuation = $0 }
    }
    func waitForEntry() async { while !entered { await Task.yield() } }
    func resume() { continuation?.resume(returning: MessageRuntimeSettings()); continuation = nil }
}


// MARK: - 批次 C：上传取消 / 本地化错误 / 进度状态

private actor UploadGate {
    private(set) var started = false
    func markStarted() { started = true }
    func waitUntilStarted() async { while !started { await Task.yield() } }
}

extension ChatDetailControllerTests {
    func sampleImage() throws -> PreparedUploadFile {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("c-batch-\(UUID().uuidString).png")
        try Data(repeating: 9, count: 2_048).write(to: url)
        return try MediaUploadPreparer.prepareFile(at: url, kind: .image, fileName: "c.png", contentType: "image/png")
    }

    private func makeController(media: MockMediaAPIService, api: MockChatDetailAPIService = MockChatDetailAPIService()) async throws -> ChatDetailController {
        let controller = ChatDetailController(
            api: api,
            messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            mediaAPI: media
        )
        try await controller.enterRoom(roomID: "r1", token: "token", currentUserID: "u1")
        return controller
    }

    // MARK: - 群消息置顶权限

    private func pinMessage() -> ChatMessage {
        ChatMessage(id: "m1", roomID: "r1", senderID: "u2", senderName: "Bob", content: "hi", timestamp: Date(timeIntervalSince1970: 5))
    }

    func testPinForbiddenRollsBackAndShowsLocalizedMessage() async throws {
        let api = MockChatDetailAPIService(messages: [pinMessage()])
        await api.setPinFailure(NetworkFailure.http(statusCode: 403, message: "forbidden"))
        let controller = try await makeController(media: MockMediaAPIService(), api: api)
        XCTAssertEqual(controller.messages.first?.isPinned, false)

        do {
            try await controller.setMessagePinned(messageID: "m1", pinned: true, token: "token")
            XCTFail("expected 403")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .forbidden)
        }
        XCTAssertEqual(controller.messages.first?.isPinned, false, "乐观置顶必须回滚")
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("group_pin_forbidden"))
        XCTAssertNotEqual(controller.errorMessage, "group_pin_forbidden", "key 必须已本地化")
    }

    func testUnpinForbiddenKeepsMessagePinned() async throws {
        var pinned = pinMessage()
        pinned = pinned.replacingPinned(true, pinnedAt: Date(timeIntervalSince1970: 6), pinnedBy: "owner")
        let api = MockChatDetailAPIService(messages: [pinned])
        await api.setPinFailure(NetworkFailure.http(statusCode: 403, message: "forbidden"))
        let controller = try await makeController(media: MockMediaAPIService(), api: api)
        XCTAssertEqual(controller.messages.first?.isPinned, true)
        _ = try? await controller.setMessagePinned(messageID: "m1", pinned: false, token: "token")
        XCTAssertEqual(controller.messages.first?.isPinned, true)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("group_pin_forbidden"))
    }

    func testPinOtherFailureKeepsGenericErrorAndSuccessPins() async throws {
        let api = MockChatDetailAPIService(messages: [pinMessage()])
        await api.setPinFailure(NetworkFailure.http(statusCode: 500, message: "boom"))
        let controller = try await makeController(media: MockMediaAPIService(), api: api)
        _ = try? await controller.setMessagePinned(messageID: "m1", pinned: true, token: "token")
        XCTAssertNotEqual(controller.errorMessage, RedCodeL10n.string("group_pin_forbidden"))
        XCTAssertEqual(controller.messages.first?.isPinned, false)

        await api.setPinFailure(nil)
        try await controller.setMessagePinned(messageID: "m1", pinned: true, token: "token")
        XCTAssertEqual(controller.messages.first?.isPinned, true)
    }

    func testUploadTimeoutShowsLocalizedMessageNotRawTimeout() async throws {
        RedCodeL10n.override = .simplifiedChinese
        defer { RedCodeL10n.override = nil }
        let media = MockMediaAPIService()
        await media.setUploadHook { throw NetworkFailure(kind: .timeout, message: "upload stalled without progress") }
        let controller = try await makeController(media: media)
        _ = try? await controller.sendPreparedMedia(files: [sampleImage()], token: "token", currentUserID: "u1")
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("media_upload_timeout"))
        XCTAssertFalse(controller.errorMessage?.lowercased().contains("timeout") ?? true)
        XCTAssertEqual(controller.uploadState, .failed(message: RedCodeL10n.string("media_upload_timeout")))
        XCTAssertEqual(controller.messages.first?.status, .failed)
    }

    func testCancelUploadStopsInFlightUploadKeepsRetryableFailedMessageAndNoErrorBanner() async throws {
        let gate = UploadGate()
        let media = MockMediaAPIService()
        await media.setUploadHook {
            await gate.markStarted()
            try await Task.sleep(nanoseconds: 60_000_000_000)
        }
        let controller = try await makeController(media: media)
        let file = try sampleImage()
        let send = Task { try await controller.sendPreparedMedia(files: [file], token: "token", currentUserID: "u1") }
        await gate.waitUntilStarted()
        XCTAssertTrue(controller.uploadState.isUploading)
        controller.cancelUpload()
        do {
            _ = try await send.value
            XCTFail("cancelled upload must not succeed")
        } catch { }
        XCTAssertEqual(controller.uploadState, .cancelled)
        XCTAssertNil(controller.errorMessage)
        XCTAssertEqual(controller.messages.first?.status, .failed)
        XCTAssertFalse(controller.isSending)
    }

    func testCancelledUploadCanBeRetriedToSuccess() async throws {
        let gate = UploadGate()
        let media = MockMediaAPIService()
        await media.setUploadHook {
            await gate.markStarted()
            try await Task.sleep(nanoseconds: 60_000_000_000)
        }
        let sent = ChatMessage(id: "sent", roomID: "r1", senderID: "u1", senderName: "Me", content: "", timestamp: Date())
        let controller = try await makeController(media: media, api: MockChatDetailAPIService(sendOutcomes: [.success(sent)]))
        let file = try sampleImage()
        let send = Task { try await controller.sendPreparedMedia(files: [file], token: "token", currentUserID: "u1") }
        await gate.waitUntilStarted()
        controller.cancelUpload()
        _ = try? await send.value
        let failedID = try XCTUnwrap(controller.messages.first?.id)

        await media.setUploadHook(nil)
        _ = try await controller.resendMessage(messageID: failedID, token: "token")
        XCTAssertEqual(controller.messages.map(\.id), ["sent"])
        XCTAssertEqual(controller.uploadState, .idle)
    }

    func testSuccessfulUploadEndsInIdleState() async throws {
        let sent = ChatMessage(id: "sent", roomID: "r1", senderID: "u1", senderName: "Me", content: "", timestamp: Date())
        let controller = try await makeController(media: MockMediaAPIService(), api: MockChatDetailAPIService(sendOutcomes: [.success(sent)]))
        _ = try await controller.sendPreparedMedia(files: [sampleImage()], token: "token", currentUserID: "u1")
        XCTAssertEqual(controller.uploadState, .idle)
    }
}

/// 测试用一次性闸门：`wait()` 挂起直到 `open()`。
actor AsyncGate {
    private var isOpen = false
    private var waiters: [CheckedContinuation<Void, Never>] = []

    func wait() async {
        if isOpen { return }
        await withCheckedContinuation { waiters.append($0) }
    }

    func open() {
        isOpen = true
        waiters.forEach { $0.resume() }
        waiters = []
    }
}


/// 包装真实 GRDB 存储，可让 `saveMessages` 失败（发送链路缓存写失败的测试用）。
@MainActor
private final class SaveFailingCacheStore: MessageCacheStore {
    let inner: GRDBMessageCacheStore
    var failSaves = false
    init(_ inner: GRDBMessageCacheStore) { self.inner = inner }
    func listRoomIDs() throws -> [String] { try inner.listRoomIDs() }
    func loadMessages(roomID: String) throws -> [RedCodeMessageDraft] { try inner.loadMessages(roomID: roomID) }
    func saveMessages(roomID: String, messages: [RedCodeMessageDraft]) throws {
        if failSaves { throw NSError(domain: "test", code: 1) }
        try inner.saveMessages(roomID: roomID, messages: messages)
    }
    func upsertMessages(roomID: String, messages: [RedCodeMessageDraft]) throws {
        try inner.upsertMessages(roomID: roomID, messages: messages)
    }
    func maxRoomSeq(roomID: String) throws -> Int64? { try inner.maxRoomSeq(roomID: roomID) }
    func loadRoomSyncState(roomID: String) throws -> RoomSyncState? { try inner.loadRoomSyncState(roomID: roomID) }
    func saveRoomSyncState(_ state: RoomSyncState) throws { try inner.saveRoomSyncState(state) }
    func deleteMessages(roomID: String, ids: [String]) throws { try inner.deleteMessages(roomID: roomID, ids: ids) }
    func upsertAndDeleteMessages(roomID: String, upserts: [RedCodeMessageDraft], deletingIDs: [String]) throws {
        try inner.upsertAndDeleteMessages(roomID: roomID, upserts: upserts, deletingIDs: deletingIDs)
    }
    func clear(roomID: String) throws { try inner.clear(roomID: roomID) }
    func clearAll() throws { try inner.clearAll() }
    func observeClears(_ handler: @escaping @MainActor (String?) -> Void) { inner.observeClears(handler) }
}
