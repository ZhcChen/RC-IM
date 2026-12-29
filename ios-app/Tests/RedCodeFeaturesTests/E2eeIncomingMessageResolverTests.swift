import Foundation
import RedCodeCore
import RedCodeNetworking
import XCTest
@testable import RedCodeFeatures

@MainActor
final class E2eeIncomingMessageResolverTests: XCTestCase {
    func testPlaintextMessagePassesThroughWithoutDecrypting() async throws {
        let decryptor = IncomingDecryptorStub()
        let resolver = makeResolver(decryptor: decryptor)
        let message = makeMessage(content: "plain")

        let resolved = try await resolver.resolve(
            message,
            source: .history,
            accountID: "u1",
            token: "token"
        )

        XCTAssertEqual(resolved, message)
        let calls = await decryptor.callCount()
        XCTAssertEqual(calls, 0)
    }

    func testEncryptedMessageDecryptsAndValidatesEpoch() async throws {
        let decryptor = IncomingDecryptorStub(
            result: E2eeDecryptedMessage(
                messageID: "m1",
                roomID: "r1",
                text: "secret",
                epoch: 7,
                encrypted: true
            )
        )
        let resolver = makeResolver(decryptor: decryptor)

        let resolved = try await resolver.resolve(
            makeEncryptedMessage(),
            source: .webSocket,
            accountID: "u1",
            token: "token"
        )

        XCTAssertEqual(resolved.content, "secret")
        XCTAssertEqual(resolved.encryptedContent, "Y2lwaGVydGV4dA==")
        XCTAssertEqual(resolved.encryptionMetadata?.protocolName, "mls")
        let calls = await decryptor.callCount()
        XCTAssertEqual(calls, 1)
    }

    func testCachedResolvedMessageAvoidsDuplicateDecrypt() async throws {
        let decryptor = IncomingDecryptorStub()
        let resolver = makeResolver(decryptor: decryptor)
        let cached = makeMessage(content: "cached")

        let resolved = try await resolver.resolve(
            makeEncryptedMessage(),
            source: .history,
            accountID: "u1",
            token: "token",
            cachedMessage: cached
        )

        XCTAssertEqual(resolved.content, "cached")
        let calls = await decryptor.callCount()
        XCTAssertEqual(calls, 0)
    }

    func testEmptyLegacyCacheDoesNotBypassDecrypt() async throws {
        let decryptor = IncomingDecryptorStub(
            result: E2eeDecryptedMessage(
                messageID: "m1",
                roomID: "r1",
                text: "recovered",
                epoch: 7,
                encrypted: true
            )
        )
        let resolver = makeResolver(decryptor: decryptor)

        let resolved = try await resolver.resolve(
            makeEncryptedMessage(),
            source: .history,
            accountID: "u1",
            token: "token",
            cachedMessage: makeMessage(content: "")
        )

        XCTAssertEqual(resolved.content, "recovered")
        let calls = await decryptor.callCount()
        XCTAssertEqual(calls, 1)
    }

    func testAttachmentPayloadMapsDisplayPartsWithoutKeyMaterial() async throws {
        let part = E2eeAttachmentPart(
            partKey: "11111111-1111-1111-1111-111111111111",
            objectKey: "messages/r1/image.enc",
            name: "image.png",
            mimeType: "image/png",
            size: 128,
            partPosition: 0,
            nonce: Data(repeating: 2, count: 12),
            dek: Data(repeating: 3, count: 32)
        )
        let decryptor = IncomingDecryptorStub(
            result: E2eeDecryptedMessage(
                messageID: "m1",
                roomID: "r1",
                text: "[加密附件]",
                epoch: 7,
                encrypted: true,
                attachmentParts: [part]
            )
        )
        let resolver = makeResolver(decryptor: decryptor)

        let resolved = try await resolver.resolve(
            makeEncryptedMessage(),
            source: .history,
            accountID: "u1",
            token: "token"
        )

        XCTAssertEqual(resolved.parts.count, 1)
        XCTAssertEqual(resolved.parts.first?.partType, .image)
        XCTAssertEqual(resolved.parts.first?.attachment?.key, part.objectKey)
        XCTAssertEqual(resolved.parts.first?.attachment?.size, part.size)
    }

    func testIncompleteEnvelopeAndInvalidMetadataFailClosed() async {
        let resolver = makeResolver(decryptor: IncomingDecryptorStub())
        let incomplete = makeMessage(encryptedContent: "YQ==", metadata: nil)
        let invalid = makeEncryptedMessage(protocolName: "unknown")

        await assertResolverError("E2EE 消息密文与 metadata 不完整") {
            _ = try await resolver.resolve(incomplete, source: .history, accountID: "u1", token: "token")
        }
        await assertResolverError("E2EE 消息 metadata 无效") {
            _ = try await resolver.resolve(invalid, source: .history, accountID: "u1", token: "token")
        }
    }

    func testInvalidBase64AndMismatchedEpochFailClosed() async {
        let invalidBase64Resolver = makeResolver(decryptor: IncomingDecryptorStub())
        await assertResolverError("E2EE 消息密文 Base64 无效") {
            _ = try await invalidBase64Resolver.resolve(
                makeEncryptedMessage(ciphertext: "%%%"),
                source: .history,
                accountID: "u1",
                token: "token"
            )
        }

        let mismatch = IncomingDecryptorStub(
            result: E2eeDecryptedMessage(
                messageID: "m1",
                roomID: "r1",
                text: "secret",
                epoch: 8,
                encrypted: true
            )
        )
        let mismatchResolver = makeResolver(decryptor: mismatch)
        await assertResolverError("E2EE 解密结果与消息不匹配") {
            _ = try await mismatchResolver.resolve(
                makeEncryptedMessage(),
                source: .webSocket,
                accountID: "u1",
                token: "token"
            )
        }
    }

    func testSignedOutAndAccountMismatchFailClosed() async {
        let signedOut = SessionStatusStub(status: .signedOut)
        let signedOutResolver = E2eeIncomingMessageResolver(
            sessionStatus: signedOut,
            decryptor: IncomingDecryptorStub(),
            deviceLabel: "iPhone"
        )
        await assertResolverError("E2EE 会话未登录") {
            _ = try await signedOutResolver.resolve(
                makeEncryptedMessage(),
                source: .history,
                accountID: "u1",
                token: "token"
            )
        }

        let mismatch = SessionStatusStub(status: .ready(accountID: "u2", deviceID: "d2"))
        let mismatchResolver = E2eeIncomingMessageResolver(
            sessionStatus: mismatch,
            decryptor: IncomingDecryptorStub(),
            deviceLabel: "iPhone"
        )
        await assertResolverError("E2EE 消息账号与当前会话不匹配") {
            _ = try await mismatchResolver.resolve(
                makeEncryptedMessage(),
                source: .history,
                accountID: "u1",
                token: "token"
            )
        }
    }

    // MARK: - 017：永久失败与瞬时失败的区分（补拉据此决定是否按条降级）

    private func failure(_ operation: () async throws -> Void) async -> E2eeIncomingMessageResolverError? {
        do { try await operation() } catch let error as E2eeIncomingMessageResolverError { return error } catch {}
        return nil
    }

    func testSessionStateErrorsAreNotPermanent() async {
        for status in [E2eeSessionStatus.signedOut, .blocked(message: "设备未就绪"), .ready(accountID: "u2", deviceID: "d2")] {
            let resolver = E2eeIncomingMessageResolver(
                sessionStatus: SessionStatusStub(status: status), decryptor: IncomingDecryptorStub(), deviceLabel: "iPhone"
            )
            let error = await failure { _ = try await resolver.resolve(makeEncryptedMessage(), source: .history, accountID: "u1", token: "t") }
            XCTAssertEqual(error?.isPermanent, false, "会话状态类错误可能恢复，不能当作永久失败：\(status)")
        }
    }

    func testMalformedEnvelopeIsPermanent() async {
        let resolver = makeResolver(decryptor: IncomingDecryptorStub())
        let invalid = await failure { _ = try await resolver.resolve(makeEncryptedMessage(protocolName: "unknown"), source: .history, accountID: "u1", token: "t") }
        XCTAssertEqual(invalid?.isPermanent, true)
        let base64 = await failure { _ = try await resolver.resolve(makeEncryptedMessage(ciphertext: "%%%"), source: .history, accountID: "u1", token: "t") }
        XCTAssertEqual(base64?.isPermanent, true)
    }

    func testDecryptFailureClassifiedByUnderlyingError() async {
        let mls = makeResolver(decryptor: IncomingDecryptorStub(error: E2eeDirectMessageError("MLS decrypt failed (any wording)", isPermanent: true)))
        let permanent = await failure { _ = try await mls.resolve(makeEncryptedMessage(), source: .history, accountID: "u1", token: "t") }
        XCTAssertEqual(permanent?.isPermanent, true, "MLS 解密失败是永久失败")
        let network = makeResolver(decryptor: IncomingDecryptorStub(error: URLError(.notConnectedToInternet)))
        let transient = await failure { _ = try await network.resolve(makeEncryptedMessage(), source: .history, accountID: "u1", token: "t") }
        XCTAssertEqual(transient?.isPermanent, false, "网络类错误可恢复")
        // 按显式标志而不是文案判定：同样的文案不带标志就不是永久失败。
        let sameWording = makeResolver(decryptor: IncomingDecryptorStub(error: E2eeDirectMessageError("E2EE 消息解密失败")))
        let unflagged = await failure { _ = try await sameWording.resolve(makeEncryptedMessage(), source: .history, accountID: "u1", token: "t") }
        XCTAssertEqual(unflagged?.isPermanent, false)
        let device = makeResolver(decryptor: IncomingDecryptorStub(error: E2eeDirectMessageError("E2EE 设备未批准或已撤销")))
        let notReady = await failure { _ = try await device.resolve(makeEncryptedMessage(), source: .history, accountID: "u1", token: "t") }
        XCTAssertEqual(notReady?.isPermanent, false)
    }

    func testCachedPlaintextIsReusableWhileSessionNotReady() async throws {
        let decryptor = IncomingDecryptorStub()
        let resolver = E2eeIncomingMessageResolver(
            sessionStatus: SessionStatusStub(status: .signedOut), decryptor: decryptor, deviceLabel: "iPhone"
        )
        // 没有缓存明文时仍然需要会话。
        let uncached = await failure { _ = try await resolver.resolve(makeEncryptedMessage(), source: .history, accountID: "u1", token: "t") }
        XCTAssertEqual(uncached?.isPermanent, false)
        XCTAssertNotNil(uncached)
        let resolved = try await resolver.resolve(
            makeEncryptedMessage(), source: .history, accountID: "u1", token: "t", cachedMessage: makeMessage(content: "cached")
        )
        XCTAssertEqual(resolved.content, "cached", "缓存明文可复用时不需要会话")
        let calls = await decryptor.callCount()
        XCTAssertEqual(calls, 0)
    }

    /// 固定行为：缓存明文复用先于会话校验，所以会话账号与请求账号不一致时，带缓存明文的消息仍直接复用缓存
    /// （缓存来自当前控制器自己的消息列表）；没有缓存明文时仍然因账号不符失败。
    func testCachedPlaintextIsReusedEvenWhenSessionBelongsToAnotherAccount() async throws {
        let decryptor = IncomingDecryptorStub()
        let resolver = E2eeIncomingMessageResolver(
            sessionStatus: SessionStatusStub(status: .ready(accountID: "other", deviceID: "d2")), decryptor: decryptor, deviceLabel: "iPhone"
        )
        let uncached = await failure { _ = try await resolver.resolve(makeEncryptedMessage(), source: .history, accountID: "u1", token: "t") }
        XCTAssertNotNil(uncached, "无缓存明文时账号不符仍然失败")
        let resolved = try await resolver.resolve(
            makeEncryptedMessage(), source: .history, accountID: "u1", token: "t", cachedMessage: makeMessage(content: "cached")
        )
        XCTAssertEqual(resolved.content, "cached")
        let calls = await decryptor.callCount()
        XCTAssertEqual(calls, 0)
    }

    func testTransportErrorsFromDecryptorAreFlaggedAndDoNotCountAsE2eeFailure() async {
        let network = makeResolver(decryptor: IncomingDecryptorStub(error: URLError(.notConnectedToInternet)))
        let transport = await failure { _ = try await network.resolve(makeEncryptedMessage(), source: .history, accountID: "u1", token: "t") }
        XCTAssertEqual(transport?.isTransport, true)
        let e2ee = makeResolver(decryptor: IncomingDecryptorStub(error: E2eeDirectMessageError("E2EE 协议状态缺失")))
        let state = await failure { _ = try await e2ee.resolve(makeEncryptedMessage(), source: .history, accountID: "u1", token: "t") }
        XCTAssertEqual(state?.isTransport, false)
        XCTAssertEqual(state?.isPermanent, false)
    }

    private struct LocalStoreError: Error {}

    func testOnlyNetworkAndCancellationErrorsAreTransport() async {
        let cases: [(Error, Bool)] = [
            (URLError(.timedOut), true),
            (NetworkFailure(kind: .offline, message: "offline"), true),
            (CancellationError(), true),
            (LocalStoreError(), false),
            (E2eeDirectMessageError("E2EE 协议状态缺失"), false)
        ]
        for (underlying, expected) in cases {
            let resolver = makeResolver(decryptor: IncomingDecryptorStub(error: underlying))
            let error = await failure { _ = try await resolver.resolve(makeEncryptedMessage(), source: .history, accountID: "u1", token: "t") }
            XCTAssertEqual(error?.isTransport, expected, "\(underlying)")
            XCTAssertEqual(error?.isPermanent, false)
        }
    }

    // MARK: - T022：E2EE 未知明文类型

    func testUnsupportedPlaintextTypeResolvesToUnsupportedPlaceholderMessage() async throws {
        let decryptor = IncomingDecryptorStub(
            result: E2eeDecryptedMessage(
                messageID: "m1", roomID: "r1", text: "", epoch: 7, encrypted: true,
                unsupportedPayloadType: "sticker"
            )
        )
        let resolver = makeResolver(decryptor: decryptor)

        let resolved = try await resolver.resolve(makeEncryptedMessage(), source: .webSocket, accountID: "u1", token: "token")

        XCTAssertEqual(resolved.messageType, .unknown("e2ee:sticker"))
        XCTAssertEqual(resolved.content, "")
        XCTAssertEqual(resolved.unsupportedPlaceholderIfNeeded, RedCodeL10n.string("chat_unsupported_message"))
        XCTAssertEqual(resolved.previewText, "[\(RedCodeL10n.string("chat_unsupported_message"))]")

        // 已解密的不支持消息即使正文为空也复用缓存，不再重复解密（MLS 不能重复解密）。
        let again = try await resolver.resolve(makeEncryptedMessage(), source: .history, accountID: "u1", token: "token", cachedMessage: resolved)
        XCTAssertEqual(again.messageType, .unknown("e2ee:sticker"))
        let calls = await decryptor.callCount()
        XCTAssertEqual(calls, 1)
    }

    func testUnsupportedPlaintextTypeWithFallbackTextShowsText() async throws {
        let decryptor = IncomingDecryptorStub(
            result: E2eeDecryptedMessage(
                messageID: "m1", roomID: "r1", text: "fallback", epoch: 7, encrypted: true,
                unsupportedPayloadType: "poll_v2"
            )
        )
        let resolved = try await makeResolver(decryptor: decryptor)
            .resolve(makeEncryptedMessage(), source: .webSocket, accountID: "u1", token: "token")

        XCTAssertEqual(resolved.content, "fallback")
        XCTAssertNil(resolved.unsupportedPlaceholderIfNeeded)
        XCTAssertEqual(resolved.previewText, "fallback")
    }

    private func makeResolver(decryptor: IncomingDecryptorStub) -> E2eeIncomingMessageResolver {
        E2eeIncomingMessageResolver(
            sessionStatus: SessionStatusStub(status: .ready(accountID: "u1", deviceID: "d1")),
            decryptor: decryptor,
            deviceLabel: "iPhone"
        )
    }

    private func makeEncryptedMessage(
        ciphertext: String = "Y2lwaGVydGV4dA==",
        protocolName: String = "mls"
    ) -> ChatMessage {
        makeMessage(
            encryptedContent: ciphertext,
            metadata: ChatEncryptionMetadata(
                protocolName: protocolName,
                version: 1,
                epoch: 7,
                senderDeviceID: "d2",
                contentType: "application",
                controlMessageID: "c7"
            )
        )
    }

    private func makeMessage(
        content: String = "",
        encryptedContent: String? = nil,
        metadata: ChatEncryptionMetadata? = nil
    ) -> ChatMessage {
        ChatMessage(
            id: "m1",
            roomID: "r1",
            senderID: "u2",
            senderName: "Alice",
            content: content,
            encryptedContent: encryptedContent,
            encryptionMetadata: metadata,
            timestamp: Date(timeIntervalSince1970: 1)
        )
    }

    private func assertResolverError(
        _ expected: String,
        operation: () async throws -> Void
    ) async {
        do {
            try await operation()
            XCTFail("预期 resolver 拒绝消息")
        } catch let error as E2eeIncomingMessageResolverError {
            XCTAssertEqual(error.message, expected)
        } catch {
            XCTFail("错误类型不匹配：\(error)")
        }
    }
}

@MainActor
private final class SessionStatusStub: E2eeSessionStatusProviding {
    let status: E2eeSessionStatus

    init(status: E2eeSessionStatus) {
        self.status = status
    }
}

private actor IncomingDecryptorStub: E2eeIncomingMessageDecrypting {
    private let result: E2eeDecryptedMessage?
    private let error: Error?
    private var calls = 0

    init(result: E2eeDecryptedMessage? = nil, error: Error? = nil) {
        self.result = result
        self.error = error
    }

    func decryptIncoming(
        accountID: String,
        deviceLabel: String,
        input: E2eeIncomingMessage,
        token: String
    ) async throws -> E2eeDecryptedMessage {
        calls += 1
        if let error { throw error }
        guard let result else {
            throw E2eeDirectMessageError("unexpected decrypt")
        }
        return result
    }

    func callCount() -> Int { calls }
}
