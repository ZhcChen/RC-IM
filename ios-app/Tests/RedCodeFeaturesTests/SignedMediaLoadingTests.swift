import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

final class SignedMediaLoadingTests: XCTestCase {
    // MARK: 表情 key 推导

    func testEmojiKeyPrefersObjectKey() {
        XCTAssertEqual(
            EmojiObjectKeyResolver.objectKey(imageObjectKey: " emoji-items/a.gif ", imageURL: "https://x/y.png"),
            "emoji-items/a.gif"
        )
    }

    func testEmojiKeyDerivedFromKnownPrefixPath() {
        XCTAssertEqual(
            EmojiObjectKeyResolver.objectKey(imageObjectKey: nil, imageURL: "https://bucket.cos.example/emoji-items/a%20b.gif?sign=1"),
            "emoji-items/a b.gif"
        )
        XCTAssertEqual(
            EmojiObjectKeyResolver.objectKey(imageObjectKey: "", imageURL: "https://cdn.example/prefix/emoji-packs/icons/x.png"),
            "emoji-packs/icons/x.png"
        )
        XCTAssertEqual(
            EmojiObjectKeyResolver.objectKey(imageObjectKey: nil, imageURL: "emoji-packs/icons/x.png"),
            "emoji-packs/icons/x.png"
        )
        XCTAssertEqual(
            EmojiObjectKeyResolver.objectKey(imageObjectKey: nil, imageURL: "/emoji-items/z.webp?x=1"),
            "emoji-items/z.webp"
        )
    }

    func testEmojiKeyNilForUnknownPathsAndEmpty() {
        XCTAssertNil(EmojiObjectKeyResolver.objectKey(imageObjectKey: nil, imageURL: ""))
        XCTAssertNil(EmojiObjectKeyResolver.objectKey(imageObjectKey: nil, imageURL: "https://cdn.example/images/a.png"))
        XCTAssertNil(EmojiObjectKeyResolver.objectKey(imageObjectKey: nil, imageURL: "https://cdn.example/not-emoji-items/a.png"))
    }

    // MARK: 头像目标选择

    func testAvatarTargetSelection() {
        XCTAssertEqual(
            AvatarImageLoader.target(isGroup: true, roomID: "r1", userID: nil, objectKey: "rooms/r1/a.png", avatarURL: nil),
            .room("r1")
        )
        XCTAssertEqual(
            AvatarImageLoader.target(isGroup: false, roomID: "r1", userID: "u2", objectKey: nil, avatarURL: "https://x/a.png"),
            .user("u2")
        )
        // 无 key 也无 avatarURL：占位
        XCTAssertNil(AvatarImageLoader.target(isGroup: false, roomID: "r1", userID: "u2", objectKey: " ", avatarURL: nil))
        // 私聊缺 userID：占位，不能直连
        XCTAssertNil(AvatarImageLoader.target(isGroup: false, roomID: "r1", userID: nil, objectKey: "k", avatarURL: "https://x"))
        XCTAssertEqual(AvatarImageLoader.versionKey(objectKey: "k", avatarURL: "https://x"), "k")
        XCTAssertEqual(AvatarImageLoader.versionKey(objectKey: nil, avatarURL: "https://x"), "url:https://x")
        XCTAssertNil(AvatarImageLoader.versionKey(objectKey: nil, avatarURL: nil))
    }

    // MARK: 过期重换

    func testFetchResignsOnceOnForbidden() async throws {
        let counter = Counter()
        let result = try await SignedMediaFetcher.fetch(
            sign: {
                let n = await counter.nextSign()
                return URL(string: "https://signed.example/\(n)")
            },
            download: { url in
                if url.lastPathComponent == "1" {
                    throw NetworkFailure.http(statusCode: 403, message: "expired")
                }
                return (Data("ok".utf8), "image/png")
            }
        )
        XCTAssertEqual(result?.data, Data("ok".utf8))
        let signCount = await counter.signCount
        XCTAssertEqual(signCount, 2)
    }

    func testFetchDoesNotLoopWhenSecondAttemptAlsoFails() async {
        let counter = Counter()
        do {
            _ = try await SignedMediaFetcher.fetch(
                sign: {
                    _ = await counter.nextSign()
                    return URL(string: "https://signed.example/a")
                },
                download: { _ in throw NetworkFailure.http(statusCode: 403, message: "denied") }
            )
            XCTFail("应抛出错误")
        } catch {
            XCTAssertTrue(SignedMediaFetcher.isSignatureFailure(error))
        }
        let signCount = await counter.signCount
        XCTAssertEqual(signCount, 2)
    }

    func testFetchDoesNotResignOnServerError() async {
        let counter = Counter()
        do {
            _ = try await SignedMediaFetcher.fetch(
                sign: {
                    _ = await counter.nextSign()
                    return URL(string: "https://signed.example/a")
                },
                download: { _ in throw NetworkFailure.http(statusCode: 500, message: "boom") }
            )
            XCTFail("应抛出错误")
        } catch {}
        let signCount = await counter.signCount
        XCTAssertEqual(signCount, 1)
    }

    func testFetchReturnsNilWhenSignUnavailable() async throws {
        let result = try await SignedMediaFetcher.fetch(
            sign: { nil },
            download: { _ in XCTFail("不应下载"); return (Data(), nil) }
        )
        XCTAssertNil(result)
    }

    // MARK: AvatarImageLoader（无 key 走用户/房间签名接口，且缓存命中不再请求）

    func testAvatarLoaderUsesUserSignEndpointWithoutKeyAndCaches() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("avatar-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: root) }
        let api = AvatarMediaStub(downloadFailuresBeforeSuccess: 1)
        let loader = AvatarImageLoader(mediaAPI: api, cache: AvatarFileCache(rootURL: root))

        let first = await loader.resolve(target: .user("u2"), versionKey: "url:https://x/a.png", token: "t")
        XCTAssertNotNil(first)
        let second = await loader.resolve(target: .user("u2"), versionKey: "url:https://x/a.png", token: "t")
        XCTAssertEqual(first, second)
        let room = await loader.resolve(target: .room("r1"), versionKey: "rooms/r1/a.png", token: "t")
        XCTAssertNotNil(room)

        let calls = await api.calls
        // 首次：签名 -> 403 -> 重新签名 -> 成功；第二次缓存命中；群组走房间接口
        XCTAssertEqual(calls, ["user:u2", "user:u2", "room:r1"])
    }
}

private actor Counter {
    private(set) var signCount = 0
    func nextSign() -> Int {
        signCount += 1
        return signCount
    }
}

private actor AvatarMediaStub: MediaAPIService {
    private(set) var calls: [String] = []
    private var failuresLeft: Int

    init(downloadFailuresBeforeSuccess: Int) {
        failuresLeft = downloadFailuresBeforeSuccess
    }

    func userAvatarDownloadURL(userID: String?, token: String, expiresInSeconds: Int) async throws -> URL? {
        calls.append("user:\(userID ?? "me")")
        return URL(string: "https://signed.example/user")
    }

    func roomAvatarDownloadURL(roomID: String, token: String, expiresInSeconds: Int) async throws -> URL? {
        calls.append("room:\(roomID)")
        return URL(string: "https://signed.example/room")
    }

    func download(from url: URL) async throws -> Data {
        if failuresLeft > 0 {
            failuresLeft -= 1
            throw NetworkFailure.http(statusCode: 403, message: "expired")
        }
        return Data("img".utf8)
    }

    func requestUserAvatarUpload(metadata: MediaUploadMetadata, token: String) async throws -> DirectUploadDescriptor { fatalError() }
    func commitUserAvatarUpload(key: String, token: String) async throws -> MediaCommitResult { fatalError() }
    func requestRoomAvatarUpload(roomID: String, metadata: MediaUploadMetadata, token: String) async throws -> DirectUploadDescriptor { fatalError() }
    func commitRoomAvatarUpload(roomID: String, key: String, token: String) async throws -> MediaCommitResult { fatalError() }
    func requestMessageAttachmentUpload(roomID: String, partType: MediaPartType, metadata: MediaUploadMetadata, token: String) async throws -> DirectUploadDescriptor { fatalError() }
    func commitMessageAttachmentUpload(roomID: String, key: String, metadata: MediaUploadMetadata, token: String) async throws { fatalError() }
    func messageAttachmentDownloadURL(roomID: String, key: String, token: String, expiresInSeconds: Int) async throws -> URL? { fatalError() }
    func upload(data: Data, using signature: DirectUploadSignature, defaultContentType: String?) async throws { fatalError() }
}
