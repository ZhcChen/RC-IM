import Foundation
import RedCodeCore
import RedCodeNetworking

public struct E2eeIncomingMessageResolverError: Error, Equatable, LocalizedError, Sendable {
    public let message: String
    /// 确定的永久失败（密文/元数据损坏、MLS 解密失败）：重试不会成功，调用方可按条降级。
    /// 会话状态（未就绪、被阻断、账号不符）与网络类错误为 false，应整体失败并重试。
    public let isPermanent: Bool
    /// 非永久失败里，只有 E2EE 自身的失败（会话状态、协议状态缺失等）才会在持续存在时让补拉降级；
    /// 解密调用中的网络/传输类错误只退避重试，不计入降级次数。
    public let isTransport: Bool

    public init(_ message: String, isPermanent: Bool = false, isTransport: Bool = false) {
        self.message = message
        self.isPermanent = isPermanent
        self.isTransport = isTransport
    }

    public var errorDescription: String? { message }
}

public protocol E2eeIncomingMessageDecrypting: Sendable {
    func decryptIncoming(
        accountID: String,
        deviceLabel: String,
        input: E2eeIncomingMessage,
        token: String
    ) async throws -> E2eeDecryptedMessage
}

extension E2eeDirectMessageCoordinator: E2eeIncomingMessageDecrypting {}

@MainActor
public protocol E2eeSessionStatusProviding: AnyObject {
    var status: E2eeSessionStatus { get }
}

extension E2eeSessionLifecycle: E2eeSessionStatusProviding {}

@MainActor
public protocol IncomingChatMessageResolving: AnyObject {
    func resolve(
        _ message: ChatMessage,
        source: E2eeMessageSource,
        accountID: String,
        token: String,
        cachedMessage: ChatMessage?
    ) async throws -> ChatMessage

    func rememberResolved(_ message: ChatMessage, accountID: String)
}

@MainActor
public final class PlaintextIncomingMessageResolver: IncomingChatMessageResolving {
    public init() {}

    public func resolve(
        _ message: ChatMessage,
        source: E2eeMessageSource,
        accountID: String,
        token: String,
        cachedMessage: ChatMessage?
    ) async throws -> ChatMessage {
        message
    }

    public func rememberResolved(_ message: ChatMessage, accountID: String) {}
}

@MainActor
public final class E2eeIncomingMessageResolver: IncomingChatMessageResolving {
    private let sessionStatus: any E2eeSessionStatusProviding
    private let decryptor: any E2eeIncomingMessageDecrypting
    private let deviceLabel: String
    private var resolvedMessages: [String: ChatMessage] = [:]
    private var resolvedMessageOrder: [String] = []

    public init(
        sessionStatus: any E2eeSessionStatusProviding,
        decryptor: any E2eeIncomingMessageDecrypting,
        deviceLabel: String
    ) {
        self.sessionStatus = sessionStatus
        self.decryptor = decryptor
        self.deviceLabel = deviceLabel
    }

    public func resolve(
        _ message: ChatMessage,
        source: E2eeMessageSource,
        accountID: String,
        token: String,
        cachedMessage: ChatMessage? = nil
    ) async throws -> ChatMessage {
        if message.isDeleted { return message }

        let encryptedContent = message.encryptedContent
        let metadata = message.encryptionMetadata
        if encryptedContent == nil, metadata == nil { return message }
        guard let encryptedContent, !encryptedContent.isEmpty, let metadata else {
            throw E2eeIncomingMessageResolverError("E2EE 消息密文与 metadata 不完整", isPermanent: true)
        }
        guard metadata.protocolName == "mls",
              metadata.version == 1,
              metadata.epoch > 0,
              !metadata.senderDeviceID.isEmpty,
              metadata.contentType == "application" else {
            throw E2eeIncomingMessageResolverError("E2EE 消息 metadata 无效", isPermanent: true)
        }

        if let cachedMessage,
           cachedMessage.id == message.id,
           isReusableResolvedMessage(cachedMessage) {
            let resolved = message.replacingDecryptedContent(
                cachedMessage.content,
                parts: cachedMessage.parts,
                messageType: cachedMessage.messageType
            )
            rememberResolved(resolved, accountID: accountID)
            return resolved
        }

        let key = cacheKey(accountID: accountID, messageID: message.id)
        if let cached = resolvedMessages[key], isReusableResolvedMessage(cached) {
            return message.replacingDecryptedContent(cached.content, parts: cached.parts, messageType: cached.messageType)
        }

        // 已有可复用的明文不需要会话；只有真要解密时才校验会话。
        try validateSession(accountID: accountID)

        guard let ciphertext = Data(base64Encoded: encryptedContent), !ciphertext.isEmpty else {
            throw E2eeIncomingMessageResolverError("E2EE 消息密文 Base64 无效", isPermanent: true)
        }

        let decrypted: E2eeDecryptedMessage
        do {
            decrypted = try await decryptor.decryptIncoming(
                accountID: accountID,
                deviceLabel: deviceLabel,
                input: E2eeIncomingMessage(
                    messageID: message.id,
                    roomID: message.roomID,
                    ciphertext: ciphertext,
                    source: source
                ),
                token: token
            )
        } catch {
            // 只有解密本身确定失败（MLS 解密失败、负载损坏、已处理过）才是永久失败；
            // 会话/设备/网络类错误可能恢复，不能降级。
            let permanent = (error as? E2eeDirectMessageError)?.isPermanent ?? false
            throw E2eeIncomingMessageResolverError(
                "E2EE 消息解密失败", isPermanent: permanent, isTransport: Self.isTransportError(error)
            )
        }

        guard decrypted.messageID == message.id,
              decrypted.roomID == message.roomID,
              decrypted.epoch == metadata.epoch,
              decrypted.encrypted else {
            throw E2eeIncomingMessageResolverError("E2EE 解密结果与消息不匹配", isPermanent: true)
        }

        let parts = decrypted.attachmentParts.map { part in
            ChatMessagePart(
                position: Int(part.partPosition),
                partType: messageType(for: part.mimeType),
                attachment: ChatMessageAttachment(
                    key: part.objectKey,
                    name: part.name,
                    mimeType: part.mimeType,
                    size: part.size
                )
            )
        }
        // 明文负载类型不认识：保留原始类型为 `.unknown`，有降级正文显示正文，否则展示层占位（FR-050）。
        let resolvedType: ChatMessageType = decrypted.unsupportedPayloadType.map {
            .unknown(Self.unsupportedTypePrefix + $0)
        } ?? message.messageType
        let resolved = message.replacingDecryptedContent(decrypted.text, parts: parts, messageType: resolvedType)
        rememberResolved(resolved, accountID: accountID)
        return resolved
    }

    public func rememberResolved(_ message: ChatMessage, accountID: String) {
        let key = cacheKey(accountID: accountID, messageID: message.id)
        if resolvedMessages[key] == nil {
            resolvedMessageOrder.append(key)
        }
        resolvedMessages[key] = message
        while resolvedMessageOrder.count > 2_000 {
            let oldest = resolvedMessageOrder.removeFirst()
            resolvedMessages.removeValue(forKey: oldest)
        }
    }

    private func validateSession(accountID: String) throws {
        switch sessionStatus.status {
        case .plaintext:
            return
        case .ready(let activeAccountID, _):
            guard activeAccountID == accountID else {
                throw E2eeIncomingMessageResolverError("E2EE 消息账号与当前会话不匹配")
            }
        case .blocked(let message):
            throw E2eeIncomingMessageResolverError(message)
        case .signedOut:
            throw E2eeIncomingMessageResolverError("E2EE 会话未登录")
        }
    }

    private func cacheKey(accountID: String, messageID: String) -> String {
        "\(accountID):\(messageID)"
    }

    /// E2EE 明文负载类型不认识时写入 `ChatMessageType.unknown` 的前缀，便于和服务端未知类型区分。
    static let unsupportedTypePrefix = "e2ee:"

    /// 只有网络/传输类错误（`URLError`、`NetworkFailure`）与取消不计入降级次数；其余（本地存储、FFI、E2EE 自身错误）
    /// 都按 E2EE 瞬时失败计数，否则这类错误永远不会降级、补拉一直卡住。
    static func isTransportError(_ error: Error) -> Bool {
        error is URLError || error is NetworkFailure || error is CancellationError
    }

    private func isReusableResolvedMessage(_ message: ChatMessage) -> Bool {
        // 不支持的明文类型已解密过一次（MLS 消息不能重复解密），即使正文为空也复用。
        !message.content.isEmpty || !message.parts.isEmpty || isUnsupportedE2eeResult(message)
    }

    private func isUnsupportedE2eeResult(_ message: ChatMessage) -> Bool {
        if case .unknown(let raw) = message.messageType { return raw.hasPrefix(Self.unsupportedTypePrefix) }
        return false
    }

    private func messageType(for mimeType: String) -> ChatMessageType {
        if mimeType.hasPrefix("image/") { return .image }
        if mimeType.hasPrefix("video/") { return .video }
        if mimeType.hasPrefix("audio/") { return .audio }
        return .file
    }
}

extension ChatMessage {
    func replacingDecryptedContent(_ content: String, parts: [ChatMessagePart], messageType: ChatMessageType) -> ChatMessage {
        ChatMessage(
            id: id,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: content,
            encryptedContent: encryptedContent,
            encryptionMetadata: encryptionMetadata,
            messageType: messageType,
            status: status,
            timestamp: timestamp,
            isDeleted: isDeleted,
            recalledByAdmin: recalledByAdmin,
            isPinned: isPinned,
            pinnedAt: pinnedAt,
            pinnedBy: pinnedBy,
            quotedMessage: quotedMessage,
            parts: parts,
            attachments: parts.filter(\.isSupported).compactMap(\.attachment),
            reactions: reactions,
            meta: meta,
            rawPayload: rawPayload,
            roomSeq: roomSeq,
            originalText: originalText
        )
    }
}
