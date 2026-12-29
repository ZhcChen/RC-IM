import Foundation
import Combine
import RedCodeNetworking

// 发送前翻译（014 `msg.send_translation`，019 FR-030；对照 Android `ChatDetailViewModel.sendDraftTranslated`）。
// 判定规则在 `SendTranslationPolicy`（纯函数）；这里只管状态（可选档开关、翻译中、失败原因、首次使用说明）与网络。

/// 一次“发送前翻译”的结果，由聊天页决定如何发出。
public enum SendTranslationResult: Equatable, Sendable {
    /// 发出这段载荷（可能就是原文：无可翻译内容、本身已是目标语言，此时不带 `originalText`）。
    case send(SendTranslationPayload)
    /// 不发送：正文留在输入框，原因已写入 `failure`。
    case blocked
    /// 首次使用说明尚未确认：等用户确认后由聊天页重新发送。
    case needsDisclosure
}

@MainActor
public final class SendTranslationController: ObservableObject {
    /// 可选档（optional）的开关，本次运行内有效。
    @Published public var optionalOn = false
    /// 正在翻译（发送在等译文）。
    @Published public private(set) var isBusy = false
    /// 最近一次发送前翻译失败的原因。
    @Published public private(set) var failure: TranslationFailureKind?
    @Published public var pendingDisclosure = false

    private let api: (any TranslationAPIService)?
    private let consent: (any TranslationConsentStore)?
    private let isEndToEndEncrypted: @MainActor () -> Bool

    public init(
        api: (any TranslationAPIService)?,
        consent: (any TranslationConsentStore)?,
        isEndToEndEncrypted: @escaping @MainActor () -> Bool = { false }
    ) {
        self.api = api
        self.consent = consent
        self.isEndToEndEncrypted = isEndToEndEncrypted
    }

    public var hasService: Bool { api != nil }

    public func tier(_ entitlements: AccountEntitlements, isFavoriteRoom: Bool = false) -> SendTranslationTier {
        SendTranslationPolicy.effectiveTier(
            entitlements, hasService: hasService, isEndToEndEncrypted: isEndToEndEncrypted(), isFavoriteRoom: isFavoriteRoom
        )
    }

    public func isActive(_ entitlements: AccountEntitlements, isFavoriteRoom: Bool = false) -> Bool {
        SendTranslationPolicy.isActive(tier: tier(entitlements, isFavoriteRoom: isFavoriteRoom), optionalOn: optionalOn)
    }

    public func setOptionalOn(_ on: Bool) {
        optionalOn = on
        failure = nil
    }

    public func clearFailure() { failure = nil }

    public func confirmDisclosure() {
        consent?.setDisclosureAccepted(true)
        pendingDisclosure = false
    }

    public func dismissDisclosure() { pendingDisclosure = false }

    /// 翻译 `original` 并给出要发送的内容。翻译失败（含离线、服务端未启用、E2EE、超长）一律不发原文。
    public func prepare(
        original: String,
        target: TranslationLanguage,
        keepOriginal: Bool,
        token: String
    ) async -> SendTranslationResult {
        guard !isBusy else { return .blocked }
        failure = nil
        if isEndToEndEncrypted() {
            failure = .e2eeDisabled
            return .blocked
        }
        switch SendTranslationPolicy.decide(original: original, target: target) {
        case .tooLong:
            failure = .textTooLong
            return .blocked
        case .sendOriginal:
            return .send(SendTranslationPayload(content: original.trimmingCharacters(in: .whitespacesAndNewlines)))
        case .translate(let source, let target):
            guard let api else { return .blocked }
            // 确认首次使用说明前不向服务器发送任何文字。
            guard consent?.disclosureAccepted == true else {
                pendingDisclosure = true
                return .needsDisclosure
            }
            isBusy = true
            defer { isBusy = false }
            let translated: Result<String, Error>
            do {
                let response = try await api.translate(
                    text: original.trimmingCharacters(in: .whitespacesAndNewlines),
                    source: source.code, target: target.code, token: token
                )
                translated = .success(response.text)
            } catch {
                translated = .failure(error)
            }
            switch SendTranslationPolicy.outcome(original: original, translated: translated, keepOriginal: keepOriginal) {
            case .send(let payload):
                return .send(payload)
            case .blocked(let kind):
                failure = kind
                return .blocked
            }
        }
    }
}
