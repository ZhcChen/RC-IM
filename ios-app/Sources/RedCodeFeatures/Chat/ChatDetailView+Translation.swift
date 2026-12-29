import SwiftUI
import Combine
import RedCodeCore
import RedCodeNetworking

// 订阅套餐（zh_customer，取代 v3“中文特供版”）的两项聊天翻译能力在聊天页里的接线：
// 1) 接收自动翻译：对方发来的外文文字自动翻成目标语言，译文显示在原文下方（沿用 `MessageTranslationController` 与气泡译文块）；
// 2) 发送前翻译：`msg.send_translation` 为 optional / forced 时输入栏出现开关，发送前先翻成对方语言。
// 判定规则全部在 `TranslationPolicy.swift`（纯函数，有单测）。

/// 自动翻译需要重新判定的输入变化。
struct ChatAutoTranslateTrigger: Equatable {
    var recentMessages: [String]
    var serviceAvailable: Bool
    var entitlements: AccountEntitlements
    var accountSettings: UserSettings?
    var roomMode: Int
    var peerLang: String?
    var disclosureAccepted: Bool
}

/// 把环境里的权益 / 账号设置同步成聊天页的快照，并在输入变化时触发自动翻译。
struct ChatTranslationWiring: ViewModifier {
    let gaps: MessagingGapsEnvironment
    @Binding var entitlements: AccountEntitlements
    @Binding var accountSettings: UserSettings?
    let trigger: ChatAutoTranslateTrigger
    let run: () -> Void

    func body(content: Content) -> some View {
        content
            .onReceive(entitlementsPublisher) { entitlements = $0 }
            .onReceive(settingsPublisher) { accountSettings = $0 }
            .onChange(of: trigger) { _ in run() }
            .onAppear { run() }
    }

    private var entitlementsPublisher: AnyPublisher<AccountEntitlements, Never> {
        gaps.entitlements?.$entitlements.eraseToAnyPublisher() ?? Empty().eraseToAnyPublisher()
    }

    private var settingsPublisher: AnyPublisher<UserSettings?, Never> {
        gaps.userSettings?.$settings.eraseToAnyPublisher() ?? Empty().eraseToAnyPublisher()
    }
}

extension ChatDetailView {
    // MARK: 接收自动翻译

    var autoTranslateTrigger: ChatAutoTranslateTrigger {
        ChatAutoTranslateTrigger(
            recentMessages: controller.displayedMessages.suffix(40).map { "\($0.id)\u{0}\($0.content)" },
            serviceAvailable: translation.available,
            entitlements: entitlementsSnapshot,
            accountSettings: accountSettingsSnapshot,
            roomMode: liveChat.translateMode,
            peerLang: liveChat.translatePeerLang,
            disclosureAccepted: translation.disclosureAccepted
        )
    }

    func runAutoTranslate() {
        guard let session = authController.session else { return }
        let candidates = ReceiveAutoTranslatePolicy.candidates(
            messages: controller.displayedMessages,
            selfUserID: session.user.id,
            roomType: chat.roomType,
            roomMode: liveChat.translateMode,
            peerLang: liveChat.translatePeerLang,
            account: accountSettingsSnapshot,
            entitlements: entitlementsSnapshot,
            uiLanguageTag: RedCodeL10n.effectiveLanguage.languageTag,
            // 聊天页没有“对方是否被我屏蔽”的本地状态：被屏蔽方的消息服务端不投递，这里按未屏蔽处理。
            isBlocked: false,
            isEndToEndEncrypted: chatServices?.isEndToEndEncrypted() ?? false,
            serviceAvailable: translation.available,
            hasRecord: { translation.items[$0] != nil }
        )
        guard !candidates.isEmpty else { return }
        translation.autoTranslate(candidates, token: session.token)
    }

    // MARK: 发送前翻译

    /// 收藏夹没有“对方”：发送前翻译不生效（接收自动翻译同样排除）。
    var sendTranslationTier: SendTranslationTier {
        sendTranslation.tier(entitlementsSnapshot, isFavoriteRoom: chat.roomType == .favorite)
    }

    var keepOriginalOnSend: Bool { accountSettingsSnapshot?.translateKeepOriginal ?? true }

    /// 这段输入发送前要不要走翻译：翻译开启，或者输入框仍是“翻译到输入框”那条译文的小改。
    func shouldTranslateOnSend(_ text: String) -> Bool {
        guard !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { return false }
        if let translationStash, translationStash.isRelated(to: text) { return true }
        return SendTranslationPolicy.isActive(tier: sendTranslationTier, optionalOn: sendTranslation.optionalOn)
    }

    /// 输入栏上方的“发送自动翻译”条；没有权益、编辑态、对方已注销时不显示。
    @ViewBuilder
    var sendTranslationBar: some View {
        let tier = sendTranslationTier
        if tier != .off, messageActions.editingMessage == nil, !isPeerAccountDeleted {
            let pair = SendTranslationPolicy.pair(entitlementsSnapshot)
            V4SendTranslationBar(
                source: pair.source,
                target: pair.target,
                isOn: SendTranslationPolicy.isActive(tier: tier, optionalOn: sendTranslation.optionalOn),
                isLocked: tier == .forced,
                isBusy: sendTranslation.isBusy,
                canTranslateToInput: !draftText.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty && pendingFiles.isEmpty,
                onToggle: { sendTranslation.setOptionalOn($0) },
                onTranslateToInput: { translateDraftIntoInput() }
            )
        }
    }

    /// 取得要发出的载荷：输入框仍是“翻译到输入框”译文的小改时直接用（不重复翻译），否则现场翻译。
    /// 返回 nil = 不发送（失败原因已提示 / 等用户确认首次使用说明），正文保留在输入框。
    func translatedPayload(for text: String, session: AuthSession, allowStash: Bool = true) async -> SendTranslationPayload? {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        if allowStash, let translationStash, translationStash.isRelated(to: text) {
            return SendTranslationPayload(content: trimmed, originalText: keepOriginalOnSend ? translationStash.original : nil)
        }
        let target = SendTranslationPolicy.pair(entitlementsSnapshot).target
        let result = await sendTranslation.prepare(
            original: text, target: target, keepOriginal: keepOriginalOnSend, token: session.token
        )
        switch result {
        case .needsDisclosure:
            return nil
        case .blocked:
            if let kind = sendTranslation.failure { toastMessage = TranslationStrings.failureText(kind) }
            return nil
        case .send(let payload):
            return payload
        }
    }

    /// “翻译到输入框”：把译文填回输入框，原文暂存在内存里，发送人可以改完再发。
    func translateDraftIntoInput() {
        guard let session = authController.session else { return }
        let text = draftText
        guard !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty, !sendTranslation.isBusy else { return }
        let target = SendTranslationPolicy.pair(entitlementsSnapshot).target
        Task {
            // 暂存总是要原文（keepOriginal: true）；发送时再按账号设置决定带不带。
            let result = await sendTranslation.prepare(original: text, target: target, keepOriginal: true, token: session.token)
            switch result {
            case .needsDisclosure:
                return
            case .blocked:
                if let kind = sendTranslation.failure { toastMessage = TranslationStrings.failureText(kind) }
            case .send(let payload):
                // 没有译文（已是目标语言/无可翻译内容）：保持输入框不动。
                guard let original = payload.originalText, draftText == text else { return }
                translationStash = TranslationDraftStash(original: original, translated: payload.content)
                draftText = payload.content
            }
        }
    }

    /// 带发送前翻译的纯文字发送：译文回来之前输入框保持原样；失败一律不发原文，正文留在输入框并提示原因。
    func sendTranslated(text: String, session: AuthSession) {
        Task {
            guard let payload = await translatedPayload(for: text, session: session) else { return }
            // 等译文期间用户又改了输入框：译文照发，输入框保持用户当前的样子。
            let unchanged = draftText == text
            let linkPreviewToken = unchanged ? linkPreviewDraft.tokenForSending(text: text) : nil
            if unchanged {
                linkPreviewDraft.reset()
                draftText = ""
                translationStash = nil
                showEmojiPalette = false
                showMorePanel = false
            }
            do {
                _ = try await controller.sendText(
                    payload.content,
                    token: session.token,
                    currentUserID: session.user.id,
                    currentUserName: session.user.displayName,
                    linkPreviewToken: linkPreviewToken,
                    originalText: payload.originalText
                )
            } catch {
                // pending message 会保留为 failed，用户可通过上下文重试。
            }
        }
    }

    /// 编辑已发消息时的发送前翻译：译文进 content、原文进 `original_text`；按当前输入重新翻译，不把旧原文拼回去。
    func translateForEdit() -> (@MainActor (String) async -> SendTranslationPayload?)? {
        guard let session = authController.session,
              SendTranslationPolicy.isActive(tier: sendTranslationTier, optionalOn: sendTranslation.optionalOn) else { return nil }
        return { text in await translatedPayload(for: text, session: session, allowStash: false) }
    }
}
