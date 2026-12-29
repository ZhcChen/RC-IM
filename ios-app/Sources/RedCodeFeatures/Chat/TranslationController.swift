import Foundation
import Combine
import RedCodeNetworking

// 批次 B：消息翻译（对照 Android MessageTranslationController）。
// 入口判断、首次使用披露、请求与重试、译文状态；E2EE 下既不显示入口也不发请求。

public enum TranslationPhase: Equatable, Sendable {
    case loading
    case success
    case failed
}

/// 一条消息当前的译文状态。`original` 用于判断消息被编辑后译文是否已过期。
public struct MessageTranslation: Equatable, Sendable {
    public var original: String
    public var source: TranslationLanguage
    public var target: TranslationLanguage
    public var phase: TranslationPhase
    public var text: String?
    public var failure: TranslationFailureKind?
    public var collapsed: Bool
    public var context: [TranslationContextMessage]

    public init(
        original: String,
        source: TranslationLanguage,
        target: TranslationLanguage,
        phase: TranslationPhase,
        text: String? = nil,
        failure: TranslationFailureKind? = nil,
        collapsed: Bool = false,
        context: [TranslationContextMessage] = []
    ) {
        self.original = original
        self.source = source
        self.target = target
        self.phase = phase
        self.text = text
        self.failure = failure
        self.collapsed = collapsed
        self.context = context
    }
}

/// 首次使用前需要用户确认的说明；确认前不会向服务器发送任何文字。
public struct PendingTranslationDisclosure: Equatable, Sendable {
    public let messageID: String
    public let original: String
    public let source: TranslationLanguage
    public let target: TranslationLanguage
    public let context: [TranslationContextMessage]

    public init(
        messageID: String,
        original: String,
        source: TranslationLanguage,
        target: TranslationLanguage,
        context: [TranslationContextMessage] = []
    ) {
        self.messageID = messageID
        self.original = original
        self.source = source
        self.target = target
        self.context = context
    }
}

public protocol TranslationConsentStore: AnyObject {
    var disclosureAccepted: Bool { get }
    func setDisclosureAccepted(_ accepted: Bool)
}

public final class UserDefaultsTranslationConsentStore: TranslationConsentStore, @unchecked Sendable {
    public static let defaultsKey = "redcode.translation_disclosure_accepted"
    private let defaults: UserDefaults

    public init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
    }

    public var disclosureAccepted: Bool { defaults.bool(forKey: Self.defaultsKey) }

    public func setDisclosureAccepted(_ accepted: Bool) {
        defaults.set(accepted, forKey: Self.defaultsKey)
    }
}

extension ChatMessage {
    /// 带附件（图片/视频/文件/语音/图文混合）的消息：任何一个分片带附件，或类型不是纯文字。
    var carriesAttachments: Bool {
        !attachments.isEmpty || parts.contains { $0.attachment != nil } || messageType != .text
    }

    /// 可翻译的消息类型：纯文字，或带说明文字的附件消息（图文混合/单附件）；系统消息、未知类型不翻译。
    var hasTranslatableKind: Bool {
        switch messageType {
        case .text, .image, .video, .file, .audio, .mixed: return true
        case .system, .unknown: return false
        }
    }

    /// 附件消息的说明文字：只取不带附件的文本分片（文件名、占位摘要都不是说明文字）。
    var captionText: String {
        parts.filter { $0.attachment == nil && $0.partType == .text && $0.extra?.pollID == nil }
            .compactMap(\.text)
            .joined(separator: "\n")
            .trimmingCharacters(in: .whitespacesAndNewlines)
    }

    /// 可翻译的可见正文：附件消息只取说明文字，不碰文件名；没有说明文字的附件消息为空（`content` 是 `[图片]` 之类的占位摘要）。
    var translatableText: String {
        if isDeleted { return "" }
        if carriesAttachments { return captionText }
        let trimmed = content.trimmingCharacters(in: .whitespacesAndNewlines)
        if !trimmed.isEmpty { return trimmed }
        return captionText
    }
}

@MainActor
public final class MessageTranslationController: ObservableObject {
    @Published public private(set) var available = false
    /// 上一次查询可用性失败（网络错误/服务端异常）。此时入口仍显示，点击后提示“暂不可用”，不静默消失；
    /// 服务端明确返回 `available=false` 不算失败。
    @Published public private(set) var availabilityCheckFailed = false
    /// 首次使用说明是否已确认；确认后让自动翻译的触发条件重新变化，立即翻译当前可见消息。
    @Published public private(set) var disclosureAccepted: Bool
    @Published public private(set) var items: [String: MessageTranslation] = [:]
    @Published public private(set) var pendingDisclosure: PendingTranslationDisclosure?

    private let api: (any TranslationAPIService)?
    private let consent: (any TranslationConsentStore)?
    private let isEndToEndEncrypted: @MainActor () -> Bool
    private let clock: () -> Date
    private var availabilityCheckedAt: Date?
    private var cache: [String: TranslationResult] = [:]
    /// 已自动请求过的消息（消息 ID + 原文）：失败的不重试，原文被编辑后才会再翻。
    private var autoRequested: Set<String> = []
    private let cacheCapacity = 200
    private static let availabilityTTL: TimeInterval = 60

    public init(
        api: (any TranslationAPIService)?,
        consent: (any TranslationConsentStore)? = UserDefaultsTranslationConsentStore(),
        isEndToEndEncrypted: @escaping @MainActor () -> Bool = { false },
        clock: @escaping () -> Date = Date.init
    ) {
        self.api = api
        self.consent = consent
        self.disclosureAccepted = consent?.disclosureAccepted ?? false
        self.isEndToEndEncrypted = isEndToEndEncrypted
        self.clock = clock
    }

    /// 查询服务端是否可用。失败时入口仍显示（`availabilityCheckFailed`），点击给出提示；除非 `force`，一分钟内不重复查询。
    public func refreshAvailability(token: String?, force: Bool = false) async {
        guard let api, let token else { return }
        if !force, let checked = availabilityCheckedAt, clock().timeIntervalSince(checked) < Self.availabilityTTL {
            return
        }
        availabilityCheckedAt = clock()
        do {
            available = try await api.fetchStatus(token: token).available
            availabilityCheckFailed = false
        } catch {
            available = false
            availabilityCheckFailed = true
        }
    }

    /// 这条消息是否应显示“翻译”入口。
    public func canOffer(_ message: ChatMessage) -> Bool {
        guard api != nil, available || availabilityCheckFailed, !isEndToEndEncrypted() else { return false }
        guard !message.isDeleted, message.pollID == nil, message.encryptionMetadata == nil else { return false }
        let text = message.translatableText
        return !text.isEmpty
            && TranslationText.hasTranslatableText(text)
            && !TranslationText.isOnlyProtectedSpans(text)
    }

    /// 当前有效的译文；消息被编辑（原文变化）后视为过期。
    public func translation(for message: ChatMessage) -> MessageTranslation? {
        // 已删除且不按原文显示（权益收窄、撤回后只剩占位）：内存里的译文不再画出（保留原文的展示副本 `isDeleted` 为 false）。
        guard !message.isDeleted else { return nil }
        guard let item = items[message.id], item.original == message.translatableText else { return nil }
        return item
    }

    public func request(
        message: ChatMessage,
        source: TranslationLanguage,
        target: TranslationLanguage,
        token: String,
        context: [TranslationContextMessage] = []
    ) async {
        let original = message.translatableText
        guard !original.isEmpty else { return }
        if consent?.disclosureAccepted != true {
            pendingDisclosure = PendingTranslationDisclosure(
                messageID: message.id, original: original, source: source, target: target, context: context
            )
            return
        }
        await start(messageID: message.id, original: original, source: source, target: target, context: context, token: token)
    }

    /// 用户确认首次使用说明：记住选择并执行被挂起的那次请求。
    public func confirmDisclosure(token: String) async {
        guard let pending = pendingDisclosure else { return }
        consent?.setDisclosureAccepted(true)
        disclosureAccepted = true
        pendingDisclosure = nil
        await start(
            messageID: pending.messageID,
            original: pending.original,
            source: pending.source,
            target: pending.target,
            context: pending.context,
            token: token
        )
    }

    /// 同步版本：在 alert 按钮回调里立即取走挂起的请求。
    /// 否则 alert 关闭时绑定的 setter 会先调用 `dismissDisclosure()` 清空挂起状态，之后再起的 Task 取不到请求，译文永远不会出现。
    public func confirmDisclosureNow(token: String) {
        guard let pending = pendingDisclosure else { return }
        consent?.setDisclosureAccepted(true)
        disclosureAccepted = true
        pendingDisclosure = nil
        Task { [weak self] in
            await self?.start(
                messageID: pending.messageID,
                original: pending.original,
                source: pending.source,
                target: pending.target,
                context: pending.context,
                token: token
            )
        }
    }

    /// 用户不同意：不发送任何文字，也不记住选择。
    public func dismissDisclosure() {
        pendingDisclosure = nil
    }

    /// 接收自动翻译（对照 Android `autoTranslate`）：首次使用说明没确认前不发送任何文字；
    /// 失败静默丢弃、不自动重试（用户仍可从消息菜单手动翻译）；服务端未启用 / E2EE 时整体停用。
    public func autoTranslate(_ candidates: [AutoTranslateCandidate], token: String?) {
        guard api != nil, available, !isEndToEndEncrypted(), let token, consent?.disclosureAccepted == true else { return }
        for candidate in candidates {
            let key = candidate.messageID + "\u{0}" + candidate.text
            guard items[candidate.messageID] == nil, !autoRequested.contains(key) else { continue }
            autoRequested.insert(key)
            Task { [weak self] in
                await self?.start(
                    messageID: candidate.messageID, original: candidate.text,
                    source: candidate.source, target: candidate.target,
                    context: candidate.context, token: token, silent: true
                )
            }
        }
    }

    public func retry(messageID: String, token: String) async {
        guard let item = items[messageID], item.phase == .failed else { return }
        await start(
            messageID: messageID,
            original: item.original,
            source: item.source,
            target: item.target,
            context: item.context,
            token: token
        )
    }

    public func toggleCollapsed(messageID: String) {
        guard var item = items[messageID] else { return }
        item.collapsed.toggle()
        items[messageID] = item
    }

    /// 失败后的重试在 Disabled / E2eeDisabled 下没有意义。
    public static func isRetryable(_ kind: TranslationFailureKind) -> Bool {
        kind != .disabled && kind != .e2eeDisabled
    }

    private func start(
        messageID: String,
        original: String,
        source: TranslationLanguage,
        target: TranslationLanguage,
        context: [TranslationContextMessage] = [],
        token: String,
        silent: Bool = false
    ) async {
        if isEndToEndEncrypted() {
            if !silent { fail(messageID, original, source, target, .e2eeDisabled, context: context) }
            return
        }
        guard let api else { return }
        let trimmed = original.trimmingCharacters(in: .whitespacesAndNewlines)
        if trimmed.isEmpty {
            if silent { return }
            fail(messageID, original, source, target, .invalidRequest, context: context)
            return
        }
        if trimmed.unicodeScalars.count > maxTranslationCharacters {
            if silent { return }
            fail(messageID, original, source, target, .textTooLong, context: context)
            return
        }
        if source == target {
            succeed(messageID, original, source, target, trimmed, context: context)
            return
        }
        let key: String
        if context.isEmpty {
            key = "\(source.code)|\(target.code)|\(trimmed)"
        } else {
            let ctxPart = context.map { "\($0.role.utf8.count):\($0.role)\($0.text.utf8.count):\($0.text)" }.joined(separator: ",")
            key = "\(source.code)|\(target.code)|\(trimmed)|ctx:\(ctxPart)"
        }
        if let hit = cache[key] {
            succeed(messageID, original, source, target, hit.text, context: context)
            return
        }
        items[messageID] = MessageTranslation(
            original: original, source: source, target: target, phase: .loading, context: context
        )
        do {
            let response = try await api.translate(
                text: trimmed, source: source.code, target: target.code, context: context, token: token
            )
            // 请求期间用户又对同一条消息发起了新的语对：丢弃过期结果。
            guard let current = items[messageID], current.phase == .loading,
                  current.source == source, current.target == target, current.original == original else { return }
            if silent && response.text.trimmingCharacters(in: .whitespacesAndNewlines) == trimmed {
                items.removeValue(forKey: messageID)
                return
            }
            if cache.count >= cacheCapacity { cache.removeAll() }
            cache[key] = TranslationResult(
                text: response.text, source: source, target: target, cached: response.cached
            )
            succeed(messageID, original, source, target, response.text, context: context)
        } catch is CancellationError {
            return
        } catch {
            let kind = TranslationFailure.classify(error).kind
            if silent {
                // 自动翻译失败：不在气泡里留错误；服务端未启用 / E2EE 时关闭入口。
                if kind == .disabled || kind == .e2eeDisabled { available = false }
                if items[messageID]?.phase == .loading { items[messageID] = nil }
            } else {
                fail(messageID, original, source, target, kind, context: context)
            }
        }
    }

    private func succeed(
        _ messageID: String, _ original: String, _ source: TranslationLanguage,
        _ target: TranslationLanguage, _ text: String, context: [TranslationContextMessage] = []
    ) {
        items[messageID] = MessageTranslation(
            original: original, source: source, target: target, phase: .success, text: text, context: context
        )
    }

    private func fail(
        _ messageID: String, _ original: String, _ source: TranslationLanguage,
        _ target: TranslationLanguage, _ kind: TranslationFailureKind,
        context: [TranslationContextMessage] = []
    ) {
        // 服务端未启用或处于 E2EE 时，入口对所有消息都不再可用。
        if kind == .disabled || kind == .e2eeDisabled { available = false }
        items[messageID] = MessageTranslation(
            original: original, source: source, target: target, phase: .failed, failure: kind, context: context
        )
    }
}
