import SwiftUI
import RedCodeNetworking

/// 输入栏上方的“发送自动翻译”条（014 `msg.send_translation`；对照 Android / 桌面）：
/// 可选档（optional）可点开关；锁定档（forced）显示锁，恒为开。样式沿用 `V4ComposerBar`。
struct V4SendTranslationBar: View {
    let source: TranslationLanguage
    let target: TranslationLanguage
    let isOn: Bool
    let isLocked: Bool
    let isBusy: Bool
    /// “翻译到输入框”可用：输入框有文字且没有待发附件。
    var canTranslateToInput = false
    let onToggle: (Bool) -> Void
    var onTranslateToInput: () -> Void = {}

    @Environment(\.v4Theme) private var theme

    private var pairText: String {
        "\(TranslationStrings.languageName(source)) → \(TranslationStrings.languageName(target))"
    }

    var body: some View {
        HStack(spacing: 10) {
            V4Icon("translate", size: .md).foregroundColor(isOn ? theme.accent.accent : theme.colors.icon)
            VStack(alignment: .leading, spacing: 0) {
                Text(verbatim: RedCodeL10n.string("chat_send_translation_bar"))
                    .font(theme.font(.sm, weight: .semibold))
                    .foregroundColor(isOn ? theme.accent.accent : theme.colors.textSecondary)
                    .lineLimit(1)
                Text(verbatim: pairText)
                    .font(theme.font(.xs))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            if isBusy {
                ProgressView().controlSize(.small)
            }
            // 译文填回输入框（原文暂存），改完再发。
            Button(action: onTranslateToInput) {
                Text(verbatim: RedCodeL10n.string("chat_send_translation_to_input"))
                    .font(theme.font(.sm, weight: .semibold))
                    .foregroundColor(canTranslateToInput && !isBusy ? theme.accent.accent : theme.colors.textTertiary)
                    .lineLimit(1)
                    .frame(minHeight: 34)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .disabled(!canTranslateToInput || isBusy)
            .accessibilityIdentifier("composer-send-translation-to-input")
            if isLocked {
                V4Icon("lock", size: .sm).foregroundColor(theme.colors.icon)
                    .frame(width: 34, height: 34)
            } else {
                Button { onToggle(!isOn) } label: {
                    V4ToggleTrack(isOn: isOn, theme: theme)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityIdentifier("composer-send-translation-toggle")
                .accessibilityValue(Text(verbatim: isOn ? "1" : "0"))
            }
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 6)
        .frame(minHeight: 44)
        .background(V4GlassBackground(RoundedRectangle(cornerRadius: 16, style: .continuous), style: .bar))
        .accessibilityIdentifier("composer-send-translation")
    }
}
