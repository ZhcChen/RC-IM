#if canImport(SwiftUI)
import SwiftUI
import RedCodeNetworking

/// 投票展示的纯计算（对应 Android `pollPercent` / `pollTotalVotes`）。
public enum PollMath {
    /// 选项占比（0...100，四舍五入）；总票数为 0 时返回 0。
    public static func percent(votes: Int, total: Int) -> Int {
        guard total > 0 else { return 0 }
        return min(100, max(0, Int((Double(votes) * 100 / Double(total)).rounded())))
    }

    /// 当前快照的总票数（多选下为各选项票数之和，用作占比分母的近似）。
    public static func totalVotes(_ poll: ChatPoll) -> Int {
        poll.options.reduce(0) { $0 + $1.voteCount }
    }

    /// 创建表单是否有效：问题非空且 ≤500 字，选项 2–12 个且每项非空 ≤200 字。
    public static func isValidDraft(question: String, options: [String]) -> Bool {
        (try? CreatePollRequest(roomID: "draft", question: question, multiple: false, options: options)) != nil
    }
}

/// 创建投票的作答方式：明确二选一（替代原“允许多选”开关），默认单选；映射到请求字段 `multiple`。
public enum PollAnswerMode: String, CaseIterable, Identifiable, Sendable {
    case single
    case multiple

    public static let defaultMode: PollAnswerMode = .single

    public var id: String { rawValue }
    public var isMultiple: Bool { self == .multiple }
    public var titleKey: String { self == .single ? "poll_mode_single" : "poll_mode_multiple" }
    public var hintKey: String { self == .single ? "poll_mode_single_hint" : "poll_mode_multiple_hint" }
}

// MARK: - 聊天内的投票条（ChatPollBar）

/// 附件面板里的“发起投票”条（v4 外观，011 T031 收尾）：胶囊入口；投票不可用时显示“重新加载”与原因提示。
/// 点击“发起投票”会弹出创建页（`CreatePollView`），创建后调用 `refresh` 补拉历史。
public struct ChatPollBar: View {
    @ObservedObject private var controller: PollController
    private let sending: Bool
    private let refresh: () async -> Void
    @State private var presented = false
    @Environment(\.v4Theme) private var theme

    public init(controller: PollController, sending: Bool, refresh: @escaping () async -> Void) {
        _controller = ObservedObject(wrappedValue: controller)
        self.sending = sending
        self.refresh = refresh
    }

    public var body: some View {
        HStack(spacing: 8) {
            pill(icon: "poll", title: RedCodeL10n.string("poll_create"),
                 enabled: controller.available && !controller.creating && !sending) {
                controller.beginCreation()
                presented = true
            }
            .accessibilityIdentifier("create-poll")
            if !controller.available {
                pill(icon: "refresh", title: RedCodeL10n.string("poll_retry"), enabled: true) {
                    Task { await controller.retryAvailability() }
                }
                .accessibilityIdentifier("retry-poll-availability")
                Text(verbatim: RedCodeL10n.string("poll_unavailable_short"))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
                    .frame(maxWidth: .infinity, alignment: .leading)
            } else {
                Spacer(minLength: 0)
            }
        }
        .padding(.vertical, 4)
        .frame(maxWidth: .infinity)
        .sheet(isPresented: $presented) {
            CreatePollView(controller: controller, refresh: refresh)
                .v4Theme(theme)
        }
    }

    private func pill(icon: String, title: String, enabled: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 6) {
                V4Icon(icon, size: .sm)
                Text(verbatim: title).font(theme.font(.sm, weight: .semibold)).lineLimit(1)
            }
            .foregroundColor(theme.accent.accent)
            .padding(.horizontal, 14)
            .frame(minHeight: 36)
            .background(Capsule().fill(theme.accent.accentSoft))
            .contentShape(Capsule())
            .compositingGroup()
            .opacity(enabled ? 1 : 0.4)
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.96))
        .disabled(!enabled)
    }
}

/// 附件面板里的图标按钮（弹出同一个创建页）。
struct PollComposeButton: View {
    @ObservedObject var controller: PollController
    let sending: Bool
    let refresh: () async -> Void
    @State private var presented = false
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Button { controller.beginCreation(); presented = true } label: {
            V4Icon("poll", size: .md).foregroundColor(theme.accent.accent)
        }
        .accessibilityLabel(Text(verbatim: RedCodeL10n.string("poll_create")))
        .disabled(!controller.available || controller.creating || sending)
        .sheet(isPresented: $presented) {
            CreatePollView(controller: controller, refresh: refresh)
                .v4Theme(theme)
        }
    }
}

/// 创建投票页（v4 外观）：关闭钮 + 标题；问题 / 选项（2～12 个）/ 单选或多选；确认创建；结果不确定时给出“返回聊天核对”。
/// 校验与提交沿用 `PollMath` / `PollController`。
struct CreatePollView: View {
    @ObservedObject var controller: PollController
    let refresh: () async -> Void
    @Environment(\.dismiss) private var dismiss
    @State private var question = ""
    @State private var options = ["", ""]
    @State private var answerMode: PollAnswerMode = .defaultMode
    @State private var invalid = false

    var body: some View {
        V4SheetPage(title: RedCodeL10n.string("poll_create"), onClose: close, closeIdentifier: "poll-cancel") {
            V4CreatePollContent(
                question: $question,
                options: $options,
                answerMode: $answerMode,
                uncertain: controller.createUncertain,
                invalid: invalid,
                errorMessage: controller.createError,
                available: controller.available,
                creating: controller.creating,
                onSubmit: submit,
                onBackToChat: close
            )
        }
        .disabled(controller.creating)
        .interactiveDismissDisabled(controller.creating)
    }

    private func submit() {
        guard PollMath.isValidDraft(question: question, options: options) else {
            invalid = true
            return
        }
        invalid = false
        Task {
            let shouldRefresh = await controller.create(question: question, options: options, multiple: answerMode.isMultiple)
            if shouldRefresh { await refresh() }
            if shouldRefresh && !controller.createUncertain { dismiss() }
        }
    }

    private func close() {
        guard !controller.creating else { return }
        if controller.createUncertain { Task { await refresh() } }
        dismiss()
    }
}

struct V4CreatePollContent: View {
    @Binding var question: String
    @Binding var options: [String]
    @Binding var answerMode: PollAnswerMode
    let uncertain: Bool
    let invalid: Bool
    let errorMessage: String?
    let available: Bool
    let creating: Bool
    let onSubmit: () -> Void
    let onBackToChat: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        if uncertain {
            V4EmptyState(
                icon: "help",
                title: RedCodeL10n.string("poll_uncertain_title"),
                message: RedCodeL10n.string("poll_uncertain")
            )
            V4NoteBar(icon: "info", text: RedCodeL10n.string("poll_uncertain_note"))
            V4ButtonStack {
                V4WideButton(title: RedCodeL10n.string("poll_back_to_chat"), identifier: "poll-back-to-chat", action: onBackToChat)
            }
        } else {
            form
        }
    }

    private var form: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            V4FormField(
                label: RedCodeL10n.string("poll_question"),
                placeholder: RedCodeL10n.string("poll_question"),
                text: $question,
                identifier: "poll-question",
                submitLabel: .next
            )
            .padding(.bottom, 14)
            V4Section {
                ForEach(options.indices, id: \.self) { index in
                    HStack(spacing: 8) {
                        optionField(index)
                        if options.count > 2 {
                            Button { options.remove(at: index) } label: {
                                V4Icon("close", size: .sm)
                                    .foregroundColor(.white)
                                    .frame(width: 22, height: 22)
                                    .background(Circle().fill(theme.colors.danger))
                                    .frame(width: 36, height: 36)
                            }
                            .buttonStyle(.plain)
                            .accessibilityLabel(Text(verbatim: RedCodeL10n.string("poll_remove_option")))
                        }
                    }
                    .padding(.horizontal, 14)
                    .frame(minHeight: 48)
                    .overlay(alignment: .top) {
                        if index > 0 { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 14) }
                    }
                }
                if options.count < 12 {
                    V4SettingsRow(
                        RedCodeL10n.string("poll_add_option"),
                        leading: .icon("plus"),
                        tone: .accent,
                        separator: true
                    ) { options.append("") }
                    .accessibilityIdentifier("poll-add-option")
                }
            }
            V4Section(RedCodeL10n.string("poll_mode_title"), footer: RedCodeL10n.string(answerMode.hintKey)) {
                ForEach(Array(PollAnswerMode.allCases.enumerated()), id: \.element) { index, mode in
                    V4SettingsRow(
                        RedCodeL10n.string(mode.titleKey),
                        trailing: .check(answerMode == mode),
                        separator: index > 0
                    ) { answerMode = mode }
                    .accessibilityAddTraits(answerMode == mode ? .isSelected : [])
                    .accessibilityIdentifier("poll-answer-mode-\(mode.rawValue)")
                }
            }
            V4NoteBar(icon: "info", text: RedCodeL10n.string("poll_create_note"))
            if invalid { V4InlineNotice(text: RedCodeL10n.string("poll_invalid"), isError: true, identifier: "poll-invalid") }
            if let errorMessage { V4InlineNotice(text: errorMessage, isError: true, identifier: "poll-error") }
            V4ButtonStack {
                V4WideButton(
                    title: RedCodeL10n.string(creating ? "poll_submitting" : "poll_create"),
                    busy: creating,
                    identifier: "poll-submit",
                    action: onSubmit
                )
                .disabled(!available || creating)
            }
        }
    }

    @ViewBuilder
    private func optionField(_ index: Int) -> some View {
        let placeholder = RedCodeL10n.format("poll_option", Int32(index + 1))
        V4PlainTextInput(placeholder: placeholder, text: $options[index], identifier: "poll-option-\(index)")
    }
}
#endif
