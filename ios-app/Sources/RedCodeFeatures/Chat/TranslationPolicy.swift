import Foundation
import RedCodeNetworking

// 订阅套餐 zh_customer（取代 v3“中文特供版”）的两项翻译能力的纯判定逻辑（014 T027/T028、019 FR-030）。
// 对照 Android `ChatTranslationPolicy.kt`、桌面 `bridge_tools.c`（resolve_target / br_tools_sync）。
// 全部是 nonisolated 纯函数，便于单测；界面与网络只在 `MessageTranslationController` / `SendTranslationController` 与聊天页里。

/// 一条要自动翻译的消息及语言对。
public struct AutoTranslateCandidate: Equatable, Sendable {
    public let messageID: String
    public let text: String
    public let source: TranslationLanguage
    public let target: TranslationLanguage
    public let context: [TranslationContextMessage]

    public init(
        messageID: String,
        text: String,
        source: TranslationLanguage,
        target: TranslationLanguage,
        context: [TranslationContextMessage] = []
    ) {
        self.messageID = messageID
        self.text = text
        self.source = source
        self.target = target
        self.context = context
    }
}

/// 为待翻译消息组装只读对话上下文（不含任何发送者姓名、ID、房间号或消息 ID）。
public enum TranslationContextBuilder {
    public static let maxPreceding = 3
    public static let maxItemChars = 240

    public nonisolated static func build(
        messages: [ChatMessage],
        target: ChatMessage,
        selfUserID: String
    ) -> [TranslationContextMessage] {
        let quote = target.quotedMessage
        var preceding: [TranslationContextMessage] = []
        if let index = messages.firstIndex(where: { $0.id == target.id }), index > 0 {
            for message in messages[..<index].reversed() {
                if preceding.count >= maxPreceding { break }
                guard isEligible(message) else { continue }
                if let quote, message.id == quote.id { continue }
                guard let text = cap(message.translatableText) else { continue }
                preceding.append(
                    TranslationContextMessage(
                        role: message.senderID == selfUserID ? "self" : "peer",
                        text: text
                    )
                )
            }
            preceding.reverse()
        }
        if let quote, !quote.isDeleted {
            let quotedInWindow = messages.first(where: { $0.id == quote.id })
            let safe = quotedInWindow.map { !$0.isDeleted && $0.encryptionMetadata == nil } ?? true
            if safe, let text = cap(quote.content) {
                preceding.append(TranslationContextMessage(role: "reply", text: text))
            }
        }
        return preceding
    }

    private nonisolated static func isEligible(_ message: ChatMessage) -> Bool {
        guard !message.isDeleted, message.encryptionMetadata == nil, message.pollID == nil,
              message.hasTranslatableKind else { return false }
        switch message.status {
        case nil, .sent?, .read?: return true
        default: return false
        }
    }

    private nonisolated static func cap(_ raw: String) -> String? {
        let trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return nil }
        let scalars = trimmed.unicodeScalars
        if scalars.count <= maxItemChars { return trimmed }
        let truncated = String(String.UnicodeScalarView(scalars.prefix(maxItemChars)))
            .trimmingCharacters(in: .whitespacesAndNewlines)
        return truncated.isEmpty ? nil : truncated
    }
}

/// 接收自动翻译：收到的外文文字消息自动翻成目标语言，译文显示在原文下方。
public enum ReceiveAutoTranslatePolicy {
    /// 只处理最近这么多条符合条件的他人文字消息（与桌面 `BRIDGE_AUTO_TR_RECENT` 一致）。
    public static let recentLimit = 6

    /// 会话级 translate_mode（0 跟随账号、1 开、2 关）优先，否则跟随账号 `translate_receive_auto`。
    /// 该能力按权益显示（`showsAutoTranslationSettings`）：没有权益时用户看不到设置入口，
    /// `translate_receive_auto` 的默认值（true）不应在用户不知情时把对方消息发去翻译，所以按未开通处理。
    public nonisolated static func enabled(roomMode: Int, account: UserSettings?, entitlements: AccountEntitlements) -> Bool {
        guard entitlements.showsAutoTranslationSettings else { return false }
        switch RoomTranslationMode(rawValue: roomMode) ?? .followAccount {
        case .on: return true
        case .off: return false
        case .followAccount:
            guard let account else { return false }
            return AutoTranslationSettingsController.receivesAutoTranslation(roomMode: roomMode, account: account)
        }
    }

    /// 界面语言映射：中文→zh、西语→es，其余→en。
    public nonisolated static func interfaceTarget(uiLanguageTag: String) -> TranslationLanguage {
        let tag = uiLanguageTag.lowercased()
        if tag.hasPrefix("zh") { return .zh }
        if tag.hasPrefix("es") { return .es }
        return .en
    }

    /// 目标语言：设置里选了 en/es 直接用；zh 需 `i18n.translation_zh` 权益，否则回落界面语言；未设置跟随界面语言。
    public nonisolated static func targetLanguage(
        account: UserSettings?,
        entitlements: AccountEntitlements,
        uiLanguageTag: String
    ) -> TranslationLanguage {
        let chosen = account?.translateTargetLang?.trimmingCharacters(in: .whitespaces).lowercased() ?? ""
        switch chosen {
        case "en": return .en
        case "es": return .es
        case "zh" where entitlements.translationZh: return .zh
        default: return interfaceTarget(uiLanguageTag: uiLanguageTag)
        }
    }

    /// 某条消息本身是否是该自动翻译的“对方文字消息”：别人发的、已送达、未加密、非投票、纯文字（无附件）、有可翻译内容。
    public nonisolated static func isIncomingText(_ message: ChatMessage, selfUserID: String) -> Bool {
        guard message.senderID != selfUserID, !message.isDeleted else { return false }
        switch message.status {
        case nil, .sent?, .read?: break
        default: return false
        }
        guard message.encryptionMetadata == nil, message.pollID == nil, message.hasTranslatableKind else { return false }
        // 纯文字取正文；带附件的消息只取说明文字（文本分片），不取文件名也不取 `[图片]` 之类的占位摘要。
        let text = message.translatableText
        return !text.isEmpty && TranslationText.hasTranslatableText(text) && !TranslationText.isOnlyProtectedSpans(text)
    }

    /// 本次要自动翻译的消息（含己方直发外语且无发送前翻译 `originalText` 的消息）。
    public nonisolated static func isAutoTranslatableText(_ message: ChatMessage, selfUserID: String) -> Bool {
        if message.senderID == selfUserID && !(message.originalText?.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ?? true) {
            return false
        }
        guard !message.isDeleted else { return false }
        switch message.status {
        case nil, .sent?, .read?: break
        default: return false
        }
        guard message.encryptionMetadata == nil, message.pollID == nil, message.hasTranslatableKind else { return false }
        let text = message.translatableText
        return !text.isEmpty && TranslationText.hasTranslatableText(text) && !TranslationText.isOnlyProtectedSpans(text)
    }

    /// 账号“不翻译的语言”是否命中原文语言（两边都取前两位小写比较）。
    public nonisolated static func skips(_ language: TranslationLanguage, account: UserSettings?) -> Bool {
        account?.translateSkipLangs.contains { String($0.lowercased().prefix(2)) == language.code } ?? false
    }

    /// 本次要自动翻译的消息。
    /// - 收藏 / 被屏蔽 / E2EE 会话、翻译服务不可用、开关未开：空。
    /// - 只看最近 `recentLimit` 条符合条件的他人文字消息；`hasRecord`（已有译文记录或在途）的占名额但不重复翻译。
    /// - 原文语言（会话设置的对方语言，缺省按文字识别）命中账号“不翻译的语言”或等于目标语言：跳过。
    public nonisolated static func candidates(
        messages: [ChatMessage],
        selfUserID: String,
        roomType: ChatType,
        roomMode: Int,
        peerLang: String?,
        account: UserSettings?,
        entitlements: AccountEntitlements,
        uiLanguageTag: String,
        isBlocked: Bool,
        isEndToEndEncrypted: Bool,
        serviceAvailable: Bool,
        hasRecord: (String) -> Bool
    ) -> [AutoTranslateCandidate] {
        guard serviceAvailable, !isBlocked, !isEndToEndEncrypted, roomType != .favorite,
              enabled(roomMode: roomMode, account: account, entitlements: entitlements) else { return [] }
        let target = targetLanguage(account: account, entitlements: entitlements, uiLanguageTag: uiLanguageTag)
        let knownPeer = peerLang.flatMap { TranslationLanguage(code: String($0.lowercased().prefix(2))) }
        var result: [AutoTranslateCandidate] = []
        var seen = 0
        for message in messages.reversed() {
            if seen >= recentLimit { break }
            guard isAutoTranslatableText(message, selfUserID: selfUserID) else { continue }
            seen += 1
            if hasRecord(message.id) { continue }
            let text = message.translatableText
            // 关键：仅对方消息使用会话指定的 peerLang；己方直发消息一律按正文识别语言，避免中文被误当成西语送翻。
            let source: TranslationLanguage =
                message.senderID != selfUserID
                ? (knownPeer ?? TranslationText.guessLanguage(text))
                : TranslationText.guessLanguage(text)
            if source == target || skips(source, account: account) { continue }
            let context = TranslationContextBuilder.build(messages: messages, target: message, selfUserID: selfUserID)
            result.append(
                AutoTranslateCandidate(
                    messageID: message.id,
                    text: text,
                    source: source,
                    target: target,
                    context: context
                )
            )
        }
        return result
    }
}

/// 发送前翻译（`msg.send_translation`）：先把输入翻成对方语言再发。
public enum SendTranslationPolicy {
    /// 缺省语对 zh → es（与 Android / 桌面一致）。
    public static let defaultPair: (source: TranslationLanguage, target: TranslationLanguage) = (.zh, .es)

    /// 语对：`default_pair` 里两端都认识且不同才采用，否则缺省。
    public nonisolated static func pair(_ entitlements: AccountEntitlements) -> (source: TranslationLanguage, target: TranslationLanguage) {
        guard let raw = entitlements.sendTranslationDefaultPair,
              let source = TranslationLanguage(code: raw.source.lowercased()),
              let target = TranslationLanguage(code: raw.target.lowercased()),
              source != target else { return defaultPair }
        return (source, target)
    }

    /// 生效档位：没有翻译通道时关闭；E2EE 下服务端拒绝云翻译——可选档不提供入口，锁定档保持锁定（发送时给出原因，不发原文）。
    /// 收藏夹（自己的会话）没有“对方”，发送前翻译不生效（接收自动翻译同样排除）。
    public nonisolated static func effectiveTier(
        _ entitlements: AccountEntitlements, hasService: Bool, isEndToEndEncrypted: Bool, isFavoriteRoom: Bool = false
    ) -> SendTranslationTier {
        if !hasService || isFavoriteRoom { return .off }
        if isEndToEndEncrypted && entitlements.sendTranslation == .optional { return .off }
        return entitlements.sendTranslation
    }

    /// 发送前是否翻译：forced 恒开，optional 看用户开关。
    public nonisolated static func isActive(tier: SendTranslationTier, optionalOn: Bool) -> Bool {
        tier == .forced || (tier == .optional && optionalOn)
    }

    public enum Decision: Equatable, Sendable {
        /// 不翻译，按原文发送（文字没有可翻译内容，或本身已是目标语言）。
        case sendOriginal
        /// 超过服务端单条上限，不发送。
        case tooLong
        case translate(source: TranslationLanguage, target: TranslationLanguage)
    }

    public nonisolated static func decide(original: String, target: TranslationLanguage) -> Decision {
        let text = original.trimmingCharacters(in: .whitespacesAndNewlines)
        if text.unicodeScalars.count > maxTranslationCharacters { return .tooLong }
        if !TranslationText.hasTranslatableText(text) || TranslationText.isOnlyProtectedSpans(text) { return .sendOriginal }
        let source = TranslationText.guessLanguage(text)
        return source == target ? .sendOriginal : .translate(source: source, target: target)
    }

    public enum Outcome: Equatable, Sendable {
        /// 发出这段载荷（译文 + 发送人原文）。
        case send(SendTranslationPayload)
        /// 不发送：正文保留在输入框，提示原因。
        case blocked(TranslationFailureKind)
    }

    /// 翻译结果 → 发送内容。失败（含离线、服务端未启用、E2EE）一律不发原文；
    /// 译文为空或与原文相同时发原文（`SendTranslationComposer` 的规则）。
    public nonisolated static func outcome(
        original: String, translated: Result<String, Error>, keepOriginal: Bool
    ) -> Outcome {
        switch translated {
        case .success(let text):
            return .send(SendTranslationComposer.compose(original: original, translated: text, keepOriginal: keepOriginal))
        case .failure(let error):
            return .blocked(TranslationFailure.classify(error).kind)
        }
    }
}

/// “翻译到输入框”暂存（阿文建议）：译文填回输入框后，原文暂存在内存里；发送人可以小改译文再发，
/// 发送时 content = 输入框内容、`original_text` = 暂存原文。清空或大改输入框则视为不再相关，丢弃暂存。
public struct TranslationDraftStash: Equatable, Sendable {
    public let original: String
    public let translated: String

    /// 公共前缀 + 公共后缀至少占较长一方的这个比例才算“小改”。
    public static let relatedRatio = 0.5

    public init(original: String, translated: String) {
        self.original = original
        self.translated = translated
    }

    /// 输入框当前内容是否仍是这条译文的小改（空内容、整段重写都不算）。
    public func isRelated(to draft: String) -> Bool {
        let current = Array(draft.trimmingCharacters(in: .whitespacesAndNewlines))
        let base = Array(translated.trimmingCharacters(in: .whitespacesAndNewlines))
        guard !current.isEmpty, !base.isEmpty else { return false }
        if current == base { return true }
        let shortest = min(current.count, base.count)
        var prefix = 0
        while prefix < shortest, current[prefix] == base[prefix] { prefix += 1 }
        var suffix = 0
        while suffix < shortest - prefix, current[current.count - 1 - suffix] == base[base.count - 1 - suffix] { suffix += 1 }
        return Double(prefix + suffix) >= Double(max(current.count, base.count)) * Self.relatedRatio
    }
}
