import XCTest
import RedCodeNetworking
import RedCodeStorage
@testable import RedCodeFeatures

final class ChatMediaPreferencesTests: XCTestCase {
    func testAutoDownloadDefaultsOnAndPersists() {
        let suite = UserDefaults.testSuiteName("redcode-media-prefs-")
        let defaults = UserDefaults(suiteName: suite)!
        defer { UserDefaults.removeTestSuite(suite) }
        let first = ChatMediaPreferences(defaults: defaults)
        XCTAssertTrue(first.autoDownloadMedia)
        first.setAutoDownloadMedia(false)
        XCTAssertFalse(first.autoDownloadMedia)
        XCTAssertFalse(ChatMediaPreferences(defaults: defaults).autoDownloadMedia, "重新创建后仍保持关闭")
    }

    func testFormatCacheBytes() {
        XCTAssertEqual(formatCacheBytes(0), "0 B")
        XCTAssertEqual(formatCacheBytes(-5), "0 B")
        XCTAssertEqual(formatCacheBytes(512), "512.0 B")
        XCTAssertEqual(formatCacheBytes(1_536), "1.5 KB")
        XCTAssertEqual(formatCacheBytes(5 * 1024 * 1024), "5.0 MB")
        XCTAssertEqual(formatCacheBytes(3 * 1024 * 1024 * 1024), "3.0 GB")
        XCTAssertEqual(formatCacheBytes(5 * 1024 * 1024 * 1024 * 1024), "5120.0 GB")
    }
}

@MainActor
final class ChatSettingsCacheTests: XCTestCase {
    func testCacheSizeIsReportedClearedAndConfirmedWithMessage() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("chat-settings-cache-\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: root) }
        let suite = UserDefaults.testSuiteName("redcode-media-prefs-")
        let defaults = UserDefaults(suiteName: suite)!
        defer { UserDefaults.removeTestSuite(suite) }
        let attachments = AttachmentFileCache(rootURL: root)
        let avatars = AvatarFileCache(rootURL: root)
        let emoji = EmojiFileCache(rootURL: root)
        _ = try await attachments.save(objectKey: "messages/r/a.bin", data: Data(repeating: 1, count: 1_000))
        _ = try await avatars.saveUserAvatar(userID: "u", objectKey: "users/u/a.png", data: Data(repeating: 2, count: 500))
        _ = try await emoji.save(objectKey: "emoji-items/e.png", data: Data(repeating: 3, count: 250))

        let controller = ChatSettingsController(
            preferencesStore: UserDefaultsChatPreferencesStore(key: "k-\(UUID().uuidString)"),
            messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            attachmentCache: attachments, avatarCache: avatars, emojiCache: emoji,
            mediaPreferences: ChatMediaPreferences(defaults: defaults)
        )
        await controller.load()
        XCTAssertEqual(controller.cacheSizeBytes, 1_750)
        XCTAssertTrue(controller.autoDownloadMedia)

        controller.setAutoDownloadMedia(false)
        XCTAssertFalse(controller.autoDownloadMedia)

        await controller.clearAllCaches()
        XCTAssertEqual(controller.cacheSizeBytes, 0)
        XCTAssertEqual(controller.cacheMessage, RedCodeL10n.string("chat_cache_cleared"))
        XCTAssertNil(controller.errorMessage)
        controller.dismissMessages()
        XCTAssertNil(controller.cacheMessage)
    }
}

private actor MiniPollAPI: PollAPIService {
    var mode = MessageRuntimeSettings.defaults
    var createError: Error?
    func setMode(_ value: MessageRuntimeSettings) { mode = value }
    func setCreateError(_ error: Error?) { createError = error }
    func create(_ request: CreatePollRequest, token: String) async throws -> ChatPoll {
        if let createError { throw createError }
        throw NetworkFailure(kind: .decoding, message: "n/a")
    }
    func get(id: String, token: String) async throws -> ChatPoll { throw NetworkFailure(kind: .notFound, message: "n/a") }
    func vote(id: String, optionIDs: [String], token: String) async throws {}
    func clear(id: String, token: String) async throws {}
    func close(id: String, token: String) async throws {}
    func runtime() async throws -> MessageRuntimeSettings { mode }
}

final class PollMathTests: XCTestCase {
    private func poll(_ counts: [Int]) throws -> ChatPoll {
        let options = counts.enumerated().map { #"{"id":"o\#($0.offset)","label":"L\#($0.offset)","position":\#($0.offset),"vote_count":\#($0.element)}"# }
        return try JSONDecoder().decode(ChatPoll.self, from: Data(
            #"{"poll":{"id":"p","room_id":"r","creator_id":"u","question":"q","multiple":true,"closed_at":null},"options":[\#(options.joined(separator: ","))],"my_option_ids":[]}"#.utf8
        ))
    }

    func testPercentRoundsAndHandlesZeroTotal() throws {
        XCTAssertEqual(PollMath.percent(votes: 1, total: 3), 33)
        XCTAssertEqual(PollMath.percent(votes: 2, total: 3), 67)
        XCTAssertEqual(PollMath.percent(votes: 5, total: 0), 0)
        XCTAssertEqual(PollMath.percent(votes: 9, total: 3), 100)
        XCTAssertEqual(PollMath.totalVotes(try poll([2, 3, 0])), 5)
    }

    func testDraftValidationBounds() {
        XCTAssertTrue(PollMath.isValidDraft(question: "开会？", options: ["周一", "周二"]))
        XCTAssertFalse(PollMath.isValidDraft(question: " ", options: ["a", "b"]))
        XCTAssertFalse(PollMath.isValidDraft(question: "q", options: ["a"]))
        XCTAssertFalse(PollMath.isValidDraft(question: "q", options: ["a", " "]))
        XCTAssertFalse(PollMath.isValidDraft(question: "q", options: Array(repeating: "x", count: 13)))
        XCTAssertFalse(PollMath.isValidDraft(question: String(repeating: "问", count: 501), options: ["a", "b"]))
        XCTAssertTrue(PollMath.isValidDraft(question: "q", options: Array(repeating: "x", count: 12)))
    }

    func testCreationUncertaintyRules() {
        XCTAssertTrue(PollController.isCreationUncertain(NetworkFailure(kind: .timeout, message: "")))
        XCTAssertTrue(PollController.isCreationUncertain(NetworkFailure.http(statusCode: 500, message: "")))
        XCTAssertTrue(PollController.isCreationUncertain(NetworkFailure(kind: .decoding, message: "")))
        XCTAssertTrue(PollController.isCreationUncertain(URLError(.timedOut)))
        XCTAssertFalse(PollController.isCreationUncertain(NetworkFailure.http(statusCode: 400, message: "bad")))
        XCTAssertFalse(PollController.isCreationUncertain(NetworkFailure.http(statusCode: 403, message: "no")))
    }
}

@MainActor
final class PollControllerStyleTests: XCTestCase {
    func testRetryAvailabilityRechecksRuntime() async {
        let api = MiniPollAPI()
        await api.setMode(MessageRuntimeSettings(serverStorageMode: "relay_only"))
        let controller = PollController(api: api)
        await controller.configure(roomID: "r", token: "t", userID: "u")
        XCTAssertFalse(controller.available)
        await api.setMode(MessageRuntimeSettings.defaults)
        await controller.retryAvailability()
        XCTAssertTrue(controller.available)
    }

    func testInvalidDraftShowsLocalizedMessageWithoutCallingServer() async {
        RedCodeL10n.override = .simplifiedChinese
        defer { RedCodeL10n.override = nil }
        let controller = PollController(api: MiniPollAPI())
        await controller.configure(roomID: "r", token: "t", userID: "u")
        let refresh = await controller.create(question: "", options: ["a", "b"], multiple: false)
        XCTAssertFalse(refresh)
        XCTAssertEqual(controller.createError, RedCodeL10n.string("poll_invalid"))
        XCTAssertFalse(controller.createUncertain)
    }

    func testUncertainFailureUsesLocalizedUncertainCopyAndBlocksRetry() async {
        RedCodeL10n.override = .simplifiedChinese
        defer { RedCodeL10n.override = nil }
        let api = MiniPollAPI()
        await api.setCreateError(NetworkFailure(kind: .timeout, message: "timeout"))
        let controller = PollController(api: api)
        await controller.configure(roomID: "r", token: "t", userID: "u")
        let shouldRefresh = await controller.create(question: "q", options: ["a", "b"], multiple: false)
        XCTAssertTrue(shouldRefresh)
        XCTAssertTrue(controller.createUncertain)
        XCTAssertEqual(controller.createError, RedCodeL10n.string("poll_uncertain"))
        let again = await controller.create(question: "q", options: ["a", "b"], multiple: false)
        XCTAssertFalse(again, "结果不确定后不允许直接重复创建")
    }

    func testDefinitiveRejectionShowsServerMessage() async {
        let api = MiniPollAPI()
        await api.setCreateError(NetworkFailure.http(statusCode: 403, message: "仅群主可发起"))
        let controller = PollController(api: api)
        await controller.configure(roomID: "r", token: "t", userID: "u")
        _ = await controller.create(question: "q", options: ["a", "b"], multiple: false)
        XCTAssertFalse(controller.createUncertain)
        XCTAssertEqual(controller.createError, RedCodeL10n.string("error_forbidden"))
    }
}
