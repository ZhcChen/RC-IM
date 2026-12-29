import SwiftUI
import RedCodeNetworking

// v4 聊天页交互部件（011 T027 第二部分 2a）：消息长按菜单、多选、置顶条与置顶列表、会话内搜索。
// 尺寸取自原型 `ui-v4/shared/components.css`（`.ctx-*`、`.rd-stack`）、`ui-v4/mobile/app.css`（`.ctx-focus`、
// `.selbox`、`.selbar`、`.pinned-bar`）与 `ui-v4/mobile/pages/chat.css`（`.pin2`、`.sbar`、`.csearch`、`mark.hl`）。

// MARK: - 长按菜单

/// 菜单里的一项（文案、可选的已读头像堆叠、动作）。
struct V4MessageMenuEntry: Identifiable {
    let id: String
    let icon: String
    let title: String
    var isDanger = false
    var readStack: V4ReadStackModel? = nil
    let action: () -> Void

    init(item: V4MessageMenuItem, title: String? = nil, readStack: V4ReadStackModel? = nil, action: @escaping () -> Void) {
        self.id = item.rawValue
        self.icon = item.icon
        self.title = title ?? RedCodeL10n.string(item.titleKey)
        self.isDanger = item.isDanger
        self.readStack = readStack
        self.action = action
    }

    init(id: String, icon: String, title: String, action: @escaping () -> Void) {
        self.id = id
        self.icon = icon
        self.title = title
        self.action = action
    }
}

/// 长按菜单浮层（原型 `.dim` + `.ctx-focus`）：背景模糊变暗，被选消息浮在中间，上方快捷回应条、下方菜单；
/// 己方消息靠右、对方靠左。点空白处关闭。
struct V4MessageMenuOverlay<Preview: View>: View {
    let isOutgoing: Bool
    let reactions: [String]
    let entries: [V4MessageMenuEntry]
    var avatarContext: ChatAvatarContext = .empty
    let onReaction: (String) -> Void
    let onDismiss: () -> Void
    @ViewBuilder let preview: () -> Preview

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering
    @State private var appeared = false

    var body: some View {
        ZStack {
            dim
            if staticRendering {
                focus.frame(maxHeight: .infinity)
            } else {
                GeometryReader { proxy in
                    ScrollView(.vertical, showsIndicators: false) {
                        focus.frame(minHeight: proxy.size.height)
                    }
                }
            }
        }
        .accessibilityIdentifier("message-action-sheet")
        .onAppear {
            withAnimation(V4Motion.pop) { appeared = true }
        }
    }

    private var dim: some View {
        ZStack {
            Rectangle().fill(.ultraThinMaterial)
            theme.colors.overlay
        }
        .ignoresSafeArea()
        .contentShape(Rectangle())
        .onTapGesture(perform: onDismiss)
        .accessibilityAddTraits(.isButton)
        .accessibilityLabel(Text(verbatim: RedCodeL10n.string("chat_close")))
    }

    private var focus: some View {
        VStack(alignment: isOutgoing ? .trailing : .leading, spacing: 8) {
            if !reactions.isEmpty { reactionBar }
            preview()
                .allowsHitTesting(false)
                .frame(maxWidth: .infinity, alignment: isOutgoing ? .trailing : .leading)
            menuCard
        }
        .padding(EdgeInsets(top: 12, leading: 12, bottom: 24, trailing: 12))
        .frame(maxWidth: .infinity, alignment: isOutgoing ? .trailing : .leading)
        .scaleEffect(appeared || staticRendering ? 1 : 0.92, anchor: isOutgoing ? .trailing : .leading)
        .opacity(appeared || staticRendering ? 1 : 0)
    }

    /// 快捷回应条（原型 `.ctx-reactions.glass`）：胶囊、内边距 4/6，每个 42pt。
    private var reactionBar: some View {
        HStack(spacing: 2) {
            ForEach(reactions, id: \.self) { emoji in
                Button {
                    onDismiss()
                    onReaction(emoji)
                } label: {
                    V4ReactionGlyph(key: emoji, size: 30)
                        .frame(width: 42, height: 42)
                        .contentShape(Circle())
                }
                .buttonStyle(V4PressScaleStyle(scale: 0.86))
                .accessibilityIdentifier("message-reaction-\(emoji)")
            }
        }
        .padding(.vertical, 4)
        .padding(.horizontal, 6)
        .background(
            Capsule().fill(theme.colors.bgElevated)
                .shadow(color: theme.colors.shadowPop.color, radius: theme.colors.shadowPop.blur / 2, y: theme.colors.shadowPop.offsetY)
        )
    }

    /// 菜单卡片（原型 `.ctx-menu`）：宽 230、圆角 12、--bg-elevated + 弹出阴影，行内边距 8/16、图标 20、间距 14。
    private var menuCard: some View {
        VStack(spacing: 0) {
            ForEach(entries) { entry in
                Button {
                    onDismiss()
                    entry.action()
                } label: {
                    V4MessageMenuRow(entry: entry, avatarContext: avatarContext)
                }
                .buttonStyle(V4RowPressStyle())
                .accessibilityIdentifier("message-action-\(entry.id)")
            }
        }
        .padding(.vertical, 4)
        // 原型宽 230；“N 人已读 + 头像”在西语等较长文案下放不下时按内容加宽，不截断文字。
        .fixedSize(horizontal: true, vertical: false)
        .background(
            RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous)
                .fill(theme.colors.bgElevated)
                .shadow(color: theme.colors.shadowPop.color, radius: theme.colors.shadowPop.blur / 2, y: theme.colors.shadowPop.offsetY)
        )
        .clipShape(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous))
    }
}

struct V4MessageMenuRow: View {
    let entry: V4MessageMenuEntry
    var avatarContext: ChatAvatarContext = .empty

    @Environment(\.v4Theme) private var theme

    var body: some View {
        let tint = entry.isDanger ? theme.colors.danger : theme.colors.text
        HStack(spacing: 14) {
            V4Icon(entry.icon, size: .sm)
                .foregroundColor(entry.isDanger ? theme.colors.danger : theme.colors.icon)
            Text(verbatim: entry.title)
                .font(theme.font(.md))
                .foregroundColor(tint)
                .lineLimit(1)
                .fixedSize()
                .frame(maxWidth: .infinity, alignment: .leading)
            if let stack = entry.readStack, !stack.avatars.isEmpty {
                V4ReadStackView(model: stack, context: avatarContext)
            }
        }
        .padding(.vertical, 8)
        .padding(.horizontal, 16)
        .frame(minWidth: 230, maxWidth: .infinity, minHeight: 40)
        .contentShape(Rectangle())
    }
}

/// 已读头像堆叠（原型 `ChatlyRender.readStack` / `.rd-stack`）：22pt 头像、2pt 底色描边、后一个左移 7pt，前面的压在上面。
struct V4ReadStackView: View {
    let model: V4ReadStackModel
    var context: ChatAvatarContext = .empty

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: -7) {
            ForEach(Array(model.avatars.enumerated()), id: \.element.userID) { index, reader in
                V4ChatAvatarView(
                    subject: .user(id: reader.userID),
                    objectKey: nil,
                    avatarURL: reader.avatarURL,
                    name: reader.nickname?.isEmpty == false ? reader.nickname! : reader.username,
                    colorSeed: reader.userID,
                    size: 22,
                    context: context
                )
                .padding(2)
                .background(Circle().fill(theme.colors.bgElevated))
                .zIndex(Double(model.avatars.count - index))
            }
        }
        .padding(.leading, 6)
        .accessibilityHidden(true)
        .accessibilityIdentifier("message-read-stack")
    }
}

// MARK: - 多选

/// 消息左侧的选择圈（原型 `.selbox`）：24 圆、1.6 白描边、浅黑底；选中主色底白勾。
struct V4SelectionCircle: View {
    let isOn: Bool
    @Environment(\.v4Theme) private var theme

    var body: some View {
        ZStack {
            Circle().fill(isOn ? theme.accent.accent : Color.black.opacity(0.12))
            Circle().strokeBorder(isOn ? theme.accent.accent : Color.white.opacity(0.9), lineWidth: 1.6)
            if isOn {
                V4Icon("check", points: 14).foregroundColor(.white)
            }
        }
        .frame(width: 24, height: 24)
        .animation(V4Motion.eased(0.16), value: isOn)
    }
}

/// 多选底栏（原型 `.selbar.glass`）：左右 12、底 26、高 60 的玻璃胶囊，三个按钮（转发 / 复制 / 删除）。
struct V4SelectionBar: View {
    let actions: V4MessageSelection.Actions
    let onForward: () -> Void
    let onCopy: () -> Void
    let onDelete: () -> Void
    /// 019：多选撤回（双方）；nil 时不显示。
    var onRecall: (() -> Void)? = nil

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 0) {
            button("forward", RedCodeL10n.string("chat_forward"), enabled: actions.forward, id: "chat.select.forward", action: onForward)
            button("copy", RedCodeL10n.string("chat_copy"), enabled: actions.copy, id: "chat.select.copy", action: onCopy)
            if let onRecall {
                button("recall", RedCodeL10n.string("v4_chat_menu_recall"), enabled: actions.recall, danger: true, id: "chat.select.recall", action: onRecall)
            }
            button("trash", RedCodeL10n.string("v4_chat_menu_delete_for_me"), enabled: actions.delete, danger: true, id: "chat.select.delete", action: onDelete)
        }
        .padding(4)
        .frame(height: 60)
        .background(V4GlassBackground(Capsule(), style: .bar))
        .padding(.horizontal, 12)
        .padding(.bottom, 10)
    }

    private func button(
        _ icon: String, _ title: String, enabled: Bool, danger: Bool = false, id: String, action: @escaping () -> Void
    ) -> some View {
        let color = !enabled ? theme.colors.textTertiary : danger ? theme.colors.danger : theme.accent.accent
        return Button(action: action) {
            VStack(spacing: 1) {
                V4Icon(icon, size: .md)
                Text(verbatim: title)
                    .font(.system(size: 10.5, weight: .semibold))
                    .lineLimit(1)
            }
            .foregroundColor(color)
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .contentShape(Capsule())
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.94))
        .disabled(!enabled)
        .accessibilityIdentifier(id)
    }
}

// MARK: - 置顶条

/// 置顶条（原型 `.pinned-bar.pin2`）：左侧分段指示（最多 4 段，当前段主色）、标题“置顶消息 i/n”、单行预览，
/// 右侧 40pt 圆钮打开置顶列表。点条本身跳到当前这条并轮换到下一条。
struct V4PinnedBar: View {
    let title: String
    let preview: String
    let segmentCount: Int
    let activeSegment: Int
    let isMultiple: Bool
    let isJumping: Bool
    let onTap: () -> Void
    let onList: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 10) {
            Button(action: onTap) {
                HStack(spacing: 10) {
                    segments
                    VStack(alignment: .leading, spacing: 1) {
                        Text(verbatim: title)
                            .font(theme.font(.sm, weight: .semibold))
                            .foregroundColor(theme.accent.accent)
                            .lineLimit(1)
                        Text(verbatim: preview)
                            .font(theme.font(.sm))
                            .foregroundColor(theme.colors.textSecondary)
                            .lineLimit(1)
                            .truncationMode(.tail)
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityElement(children: .combine)
            .accessibilityHint(Text(verbatim: RedCodeL10n.string("chat_pinned_open_hint")))
            .accessibilityIdentifier("chat.pinned-bar")
            Button(action: onList) {
                Group {
                    if isJumping {
                        V4Spinner(size: 18)
                    } else {
                        V4Icon(isMultiple ? "list_pin" : "pin", size: .sm)
                    }
                }
                .foregroundColor(theme.colors.icon)
                .frame(width: 40, height: 40)
                .contentShape(Circle())
            }
            .buttonStyle(V4PressScaleStyle(scale: 0.9))
            .accessibilityLabel(Text(verbatim: RedCodeL10n.string("v4_chat_pinned_all")))
            .accessibilityIdentifier("chat.pinned-list-button")
        }
        .padding(EdgeInsets(top: 6, leading: 12, bottom: 6, trailing: 4))
        .frame(minHeight: 48)
        .background(theme.colors.bg)
        .overlay(alignment: .bottom) {
            Rectangle().fill(theme.colors.separator).frame(height: 1)
        }
    }

    private var segments: some View {
        VStack(spacing: 2) {
            ForEach(0..<max(segmentCount, 1), id: \.self) { index in
                RoundedRectangle(cornerRadius: 2, style: .continuous)
                    .fill(index == activeSegment ? theme.accent.accent : theme.accent.accent.opacity(0.3))
            }
        }
        .frame(width: 3, height: 34)
    }
}

/// 置顶列表面板（原型 `pinsSheet`）：标题“n 条置顶消息”、可“全部取消”；壁纸上按气泡样式列出（最新在上），点按跳转。
struct V4PinnedListSheet<Bubble: View>: View {
    let messages: [ChatMessage]
    let canUnpin: Bool
    let onSelect: (ChatMessage) -> Void
    let onUnpin: (ChatMessage) -> Void
    let onUnpinAll: () -> Void
    let onClose: () -> Void
    @ViewBuilder let bubble: (ChatMessage) -> Bubble

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering
    @State private var confirmUnpinAll = false

    var body: some View {
        VStack(spacing: 0) {
            Capsule()
                .fill(theme.colors.textTertiary.opacity(0.5))
                .frame(width: 36, height: 5)
                .padding(.top, 6)
                .accessibilityHidden(true)
            // 原型 `.sheet-head`：左标题、右“全部取消”；系统面板下滑关闭，另有无障碍关闭动作。
            HStack(spacing: 8) {
                Text(verbatim: messages.count > 1
                    ? RedCodeL10n.format("v4_chat_pinned_sheet_title", messages.count)
                    : RedCodeL10n.string("chat_pinned_label"))
                    .font(theme.font(.lg, weight: .semibold))
                    .foregroundColor(theme.colors.text)
                    .lineLimit(1)
                    .minimumScaleFactor(0.8)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .accessibilityAddTraits(.isHeader)
                    .accessibilityAction(named: Text(verbatim: RedCodeL10n.string("chat_close")), onClose)
                if canUnpin, !messages.isEmpty {
                    Button { confirmUnpinAll = true } label: {
                        Text(verbatim: RedCodeL10n.string("v4_chat_unpin_all"))
                            .font(theme.font(.sm, weight: .medium))
                            .foregroundColor(theme.colors.danger)
                            .lineLimit(1)
                            .padding(.horizontal, 14)
                            .frame(height: 36)
                            .background(Capsule().fill(theme.surfaces.barButtonFill))
                    }
                    .buttonStyle(V4PressScaleStyle())
                    .accessibilityIdentifier("chat.pinned-unpin-all")
                }
            }
            .padding(.horizontal, 16)
            .frame(height: 50)
            Group {
                if staticRendering {
                    list.frame(maxHeight: .infinity, alignment: .top).clipped()
                } else {
                    ScrollView { list }
                }
            }
            .background(V4ChatWallpaper().ignoresSafeArea())
        }
        .background(theme.colors.bg.ignoresSafeArea())
        .accessibilityIdentifier("chat.pinned-list")
        .alert(
            RedCodeL10n.string("v4_chat_unpin_all_title"),
            isPresented: $confirmUnpinAll
        ) {
            Button(RedCodeL10n.string("chat_cancel"), role: .cancel) {}
            Button(RedCodeL10n.string("v4_chat_unpin_all"), role: .destructive, action: onUnpinAll)
        } message: {
            Text(verbatim: RedCodeL10n.format("v4_chat_unpin_all_body", messages.count))
        }
    }

    private var list: some View {
                VStack(spacing: 0) {
                    ForEach(messages) { message in
                        Button { onSelect(message) } label: {
                            bubble(message)
                                .allowsHitTesting(false)
                                .padding(.horizontal, 10)
                                .padding(.vertical, 4)
                                .frame(maxWidth: .infinity)
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(V4RowPressStyle())
                        .accessibilityIdentifier("chat.pinned-row.\(message.id)")
                        .contextMenu {
                            if canUnpin {
                                Button { onUnpin(message) } label: {
                                    Label(RedCodeL10n.string("chat_unpin"), systemImage: "pin.slash")
                                }
                            }
                        }
                    }
                }
                .padding(.top, 6)
                .padding(.bottom, 30)
    }
}

// MARK: - 会话内搜索

/// 搜索模式顶栏（原型 `.topbar.chat-search`）：40 高、圆角 20 的搜索框 + 右侧“取消”。
struct V4ChatSearchTopBar: View {
    @Binding var query: String
    let onSubmit: () -> Void
    let onCancel: () -> Void

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        HStack(spacing: 8) {
            HStack(spacing: 6) {
                V4Icon("search", size: .sm).foregroundColor(theme.colors.textSecondary)
                ZStack(alignment: .leading) {
                    if query.isEmpty {
                        Text(verbatim: RedCodeL10n.string("v4_chat_search_placeholder"))
                            .foregroundColor(theme.colors.textSecondary)
                            .lineLimit(1)
                    }
                    if staticRendering {
                        Text(verbatim: query).foregroundColor(theme.colors.text).lineLimit(1)
                    } else {
                        TextField("", text: $query)
                            .textFieldStyle(.plain)
                            .foregroundColor(theme.colors.text)
                            .submitLabel(.search)
                            .onSubmit(onSubmit)
                            .accessibilityLabel(Text(verbatim: RedCodeL10n.string("v4_chat_search_placeholder")))
                            .accessibilityIdentifier("chat.search.field")
                    }
                }
                .font(theme.font(.md))
                .frame(maxWidth: .infinity, alignment: .leading)
                if !query.isEmpty {
                    Button { query = "" } label: {
                        V4Icon("x_circle", size: .xs).foregroundColor(theme.colors.textTertiary)
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(Text(verbatim: RedCodeL10n.string("chat_clear")))
                }
            }
            .padding(.horizontal, 12)
            .frame(height: 40)
            .background(Capsule().fill(theme.surfaces.field))
            V4BarButton(.text(RedCodeL10n.string("chat_cancel")), action: onCancel)
                .accessibilityIdentifier("chat.search.cancel")
        }
        .padding(.horizontal, V4Spacing.topBarPadding)
        .frame(height: V4Spacing.topBarHeight)
        .frame(maxWidth: .infinity)
        .background(theme.colors.bg.ignoresSafeArea(edges: .top))
        .overlay(alignment: .bottom) {
            Rectangle().fill(theme.colors.separator).frame(height: 1)
        }
    }
}

/// 搜索结果条（原型 `.sbar.glass`）：高 52、圆角 26，左侧“第 i 条，共 n 条”，右侧上一条（更早）/下一条（更新）。
struct V4ChatSearchDock: View {
    let state: V4ChatSearchState
    let onOlder: () -> Void
    let onNewer: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 4) {
            Text(verbatim: state.statusText)
                .font(theme.font(.md, weight: .medium))
                .foregroundColor(theme.colors.text)
                .lineLimit(1)
                .frame(maxWidth: .infinity, alignment: .leading)
                .accessibilityIdentifier("chat.search.status")
            arrow("arrow_up", enabled: state.canGoOlder, label: "v4_chat_search_older", id: "chat.search.older", action: onOlder)
            arrow("down", enabled: state.canGoNewer, label: "v4_chat_search_newer", id: "chat.search.newer", action: onNewer)
        }
        .padding(.leading, 18)
        .padding(.trailing, 4)
        .frame(height: 52)
        .background(V4GlassBackground(Capsule(), style: .bar))
        .padding(.horizontal, 10)
        .padding(.top, 6)
        .padding(.bottom, 10)
    }

    private func arrow(_ icon: String, enabled: Bool, label: String, id: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            V4Icon(icon, size: .md)
                .foregroundColor(enabled ? theme.accent.accent : theme.colors.textTertiary)
                .frame(width: 44, height: 44)
                .contentShape(Circle())
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.9))
        .disabled(!enabled)
        .accessibilityLabel(Text(verbatim: RedCodeL10n.string(label)))
        .accessibilityIdentifier(id)
    }
}

/// 没有命中时浮在消息区上的提示（原型 `.search-none.glass`）。
struct V4ChatSearchNoneCard: View {
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 2) {
            Text(verbatim: RedCodeL10n.string("v4_chat_search_none"))
                .font(theme.font(.md, weight: .semibold))
                .foregroundColor(theme.colors.text)
            Text(verbatim: RedCodeL10n.string("v4_chat_search_none_hint"))
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.textSecondary)
        }
        .padding(.vertical, 14)
        .padding(.horizontal, 22)
        .background(V4GlassBackground(RoundedRectangle(cornerRadius: 20, style: .continuous), style: .panel))
    }
}

// MARK: - 搜索高亮

private struct V4SearchHighlightKey: EnvironmentKey {
    static let defaultValue: String? = nil
}

extension EnvironmentValues {
    /// 会话内搜索的关键词：消息正文里的命中加底色（原型 `mark.hl`）。
    var v4SearchHighlight: String? {
        get { self[V4SearchHighlightKey.self] }
        set { self[V4SearchHighlightKey.self] = newValue }
    }
}

enum V4SearchHighlightStyle {
    /// 命中片段底色：普通命中为主色 22%，当前结果所在消息为主色实底（文字用主色上的文字色）。
    static func apply(
        to attributed: inout AttributedString,
        source: String,
        query: String?,
        isCurrent: Bool,
        theme: V4Theme
    ) {
        guard let query else { return }
        for range in V4SearchHighlighter.ranges(of: query, in: source) {
            guard let target = Range<AttributedString.Index>(range, in: attributed) else { continue }
            attributed[target].backgroundColor = isCurrent ? theme.accent.accent : theme.accent.accent.opacity(0.22)
            if isCurrent { attributed[target].foregroundColor = theme.accent.accentText }
        }
    }
}
