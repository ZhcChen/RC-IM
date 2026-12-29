import SwiftUI
import RedCodeNetworking

enum TranslationStrings {
    static func languageName(_ language: TranslationLanguage) -> String {
        RedCodeL10n.string("chat_translation_language_\(language.code)")
    }

    static func failureText(_ kind: TranslationFailureKind) -> String {
        let key: String
        switch kind {
        case .disabled: key = "chat_translation_error_disabled"
        case .rateLimited: key = "chat_translation_error_rate_limited"
        case .invalidRequest: key = "chat_translation_error_invalid"
        case .textTooLong: key = "chat_translation_error_too_long"
        case .e2eeDisabled: key = "chat_translation_error_e2ee"
        case .upstream: key = "chat_translation_error_upstream"
        case .network: key = "chat_translation_error_network"
        case .timeout: key = "chat_translation_error_timeout"
        case .signedOut: key = "chat_translation_error_signed_out"
        case .unknown: key = "chat_translation_error_unknown"
        }
        return RedCodeL10n.string(key)
    }
}

/// 选择原文语言与目标语言（v4 外观，011 T031 收尾）；默认原文按文字识别，目标跟随界面语言（对照 Android TranslationPairDialog）。
/// 气泡里的译文块见 v4 `V4TranslationBlock`。
struct TranslationPairSheet: View {
    let message: ChatMessage
    let entitlements: AccountEntitlements
    private let uiLanguageTag: String
    let onConfirm: (TranslationLanguage, TranslationLanguage) -> Void
    let onCancel: () -> Void

    @State private var source: TranslationLanguage
    @State private var target: TranslationLanguage

    init(
        message: ChatMessage,
        uiLanguageTag: String,
        entitlements: AccountEntitlements = .none,
        onConfirm: @escaping (TranslationLanguage, TranslationLanguage) -> Void,
        onCancel: @escaping () -> Void
    ) {
        self.message = message
        self.entitlements = entitlements
        self.uiLanguageTag = uiLanguageTag
        self.onConfirm = onConfirm
        self.onCancel = onCancel
        let guessed = TranslationText.guessLanguage(message.translatableText)
        _source = State(initialValue: guessed)
        _target = State(initialValue: TranslationText.defaultTarget(
            uiLanguageTag: uiLanguageTag, source: guessed, translationZhAllowed: entitlements.translationZh
        ))
    }

    var body: some View {
        V4TranslationPairContent(
            source: $source,
            target: $target,
            targetOptions: TranslationLanguage.targetOptions(entitlements: entitlements),
            onConfirm: {
                // 弹层打开期间权益被撤销：已选的中文不再可选，回落为界面语言对应的默认目标。
                let options = TranslationLanguage.targetOptions(entitlements: entitlements)
                let effective = options.contains(target) ? target : TranslationText.defaultTarget(
                    uiLanguageTag: uiLanguageTag, source: source, translationZhAllowed: entitlements.translationZh
                )
                onConfirm(source, effective)
            },
            onCancel: onCancel
        )
    }
}

struct V4TranslationPairContent: View {
    @Binding var source: TranslationLanguage
    @Binding var target: TranslationLanguage
    var targetOptions: [TranslationLanguage] = TranslationLanguage.selectable
    let onConfirm: () -> Void
    let onCancel: () -> Void

    @Environment(\.v4Theme) private var theme

    private var same: Bool { source == target }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(verbatim: RedCodeL10n.string("chat_translation_dialog_title"))
                .font(theme.font(.lg, weight: .bold))
                .foregroundColor(theme.colors.text)
                .frame(maxWidth: .infinity)
                .padding(.top, 20)
                .padding(.bottom, 8)
            V4Section(RedCodeL10n.string("chat_translation_source_label")) {
                chips(TranslationLanguage.selectable, selected: source, prefix: "translation-source") { source = $0 }
            }
            V4Section(RedCodeL10n.string("chat_translation_target_label")) {
                chips(targetOptions, selected: target, prefix: "translation-target") { target = $0 }
            }
            if same {
                V4InlineNotice(text: RedCodeL10n.string("chat_translation_same_language"), isError: true, identifier: "translation-same-language")
            }
            HStack(spacing: 10) {
                V4Button(RedCodeL10n.string("chat_cancel"), kind: .secondary, size: .alert, action: onCancel)
                    .accessibilityIdentifier("translation-cancel")
                V4Button(RedCodeL10n.string("chat_translation_action"), size: .alert, action: onConfirm)
                    .disabled(same)
                    .accessibilityIdentifier("translation-confirm")
            }
            .padding(.horizontal, 16)
            .padding(.bottom, 16)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(theme.surfaces.grouped.ignoresSafeArea())
        .accessibilityIdentifier("translation-pair-dialog")
    }

    private func chips(
        _ options: [TranslationLanguage],
        selected: TranslationLanguage,
        prefix: String,
        onSelect: @escaping (TranslationLanguage) -> Void
    ) -> some View {
        HStack(spacing: 8) {
            ForEach(options, id: \.self) { language in
                let on = selected == language
                Button {
                    onSelect(language)
                } label: {
                    Text(verbatim: TranslationStrings.languageName(language))
                        .font(theme.font(.sm, weight: .semibold))
                        .foregroundColor(on ? .white : theme.accent.accent)
                        .lineLimit(1)
                        .minimumScaleFactor(0.8)
                        .padding(.horizontal, 12)
                        .frame(maxWidth: .infinity, minHeight: 34)
                        .background(Capsule().fill(on ? theme.accent.accent : theme.accent.accentSoft))
                }
                .buttonStyle(V4PressScaleStyle(scale: 0.96))
                .accessibilityAddTraits(on ? .isSelected : [])
                .accessibilityIdentifier("\(prefix)-\(language.code)")
            }
        }
        .padding(12)
    }
}

/// 首次使用说明：确认前不会向服务器发送任何文字。文案为中性的“外部翻译服务（AI 模型）”表述。
extension View {
    func translationDisclosureAlert(
        isPresented: Binding<Bool>,
        onConfirm: @escaping () -> Void,
        onDismiss: @escaping () -> Void
    ) -> some View {
        alert(
            RedCodeL10n.string("chat_translation_disclosure_title"),
            isPresented: isPresented,
            actions: {
                Button(RedCodeL10n.string("chat_cancel"), role: .cancel, action: onDismiss)
                Button(RedCodeL10n.string("chat_translation_disclosure_confirm"), action: onConfirm)
            },
            message: {
                Text(RedCodeL10n.string("chat_translation_disclosure_body"))
            }
        )
    }
}
