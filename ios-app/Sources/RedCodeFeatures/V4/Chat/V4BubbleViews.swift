import SwiftUI
import RedCodeNetworking

#if canImport(UIKit)
import UIKit
#endif

// v4 聊天气泡的部件（011 T027）：配色、气泡形状、内容排版、时间与状态、引用、转发来源、译文、
// 表情回应、语音条、文件行、投票卡片、日期 / 系统胶囊、未读分隔线、壁纸。
// 尺寸取自原型 `ui-v4/shared/components.css`。

// MARK: - 配色

extension V4Theme {
    /// 气泡底色（--bubble-in / --bubble-out）。
    func bubbleFill(outgoing: Bool) -> Color {
        outgoing ? accent.bubbleOut : colors.bubbleIn
    }

    /// 气泡正文色：深色主题下己方气泡为白字，其余用 --text。
    func bubbleText(outgoing: Bool) -> Color {
        outgoing && isDark ? .white : colors.text
    }

    /// 时间与状态色（--bubble-in-meta / --bubble-out-meta）。
    func bubbleMeta(outgoing: Bool) -> Color {
        outgoing ? accent.bubbleOutMeta : colors.bubbleInMeta
    }

    /// 次要文字（文件大小、译文、引用正文）：对方用 --text-secondary，己方用正文色降透明度。
    func bubbleSecondary(outgoing: Bool) -> Color {
        outgoing ? bubbleText(outgoing: true).opacity(0.72) : colors.textSecondary
    }

    /// 气泡内的强调色（引用竖线与名字、转发来源、文件图标底）：对方主色，己方 --bubble-out-meta（深色下白色文字）。
    func bubbleAccent(outgoing: Bool) -> Color {
        outgoing ? accent.bubbleOutMeta : accent.accent
    }

    func bubbleAccentText(outgoing: Bool) -> Color {
        outgoing ? (isDark ? .white : accent.bubbleOutMeta) : accent.accent
    }
}

// MARK: - 尺寸环境

private struct V4ChatContentWidthKey: EnvironmentKey {
    /// 未测量时的兜底（iPhone 常见宽度）。聊天页用 `v4MeasuresChatContentWidth()` 按实际宽度覆盖，
    /// 不读 `UIScreen.main`：iPad 分栏、台前调度小窗口里屏幕宽度不等于聊天区宽度（021 FR-003）。
    static let defaultValue: CGFloat = 390
}

extension EnvironmentValues {
    /// 聊天页内容宽度（聊天区实际宽度；快照里指定）。气泡最大宽度按它计算。
    var v4ChatContentWidth: CGFloat {
        get { self[V4ChatContentWidthKey.self] }
        set { self[V4ChatContentWidthKey.self] = newValue }
    }
}

extension View {
    /// 测量自身宽度写入 `v4ChatContentWidth`，供内部气泡计算最大宽度；测到之前沿用外部注入值。
    func v4MeasuresChatContentWidth() -> some View {
        modifier(V4ChatContentWidthReader())
    }
}

private struct V4ChatContentWidthReader: ViewModifier {
    @State private var width: CGFloat?

    func body(content: Content) -> some View {
        content
            .transformEnvironment(\.v4ChatContentWidth) { value in
                if let width, width > 0 { value = width }
            }
            .background(
                GeometryReader { proxy in
                    Color.clear
                        .onAppear { width = proxy.size.width }
                        .onChange(of: proxy.size.width) { width = $0 }
                }
                .accessibilityHidden(true)
            )
    }
}

enum V4BubbleMetrics {
    /// 消息列表左右内边距（`.messages { padding: 8px 10px 12px }`）。
    static let listPadding: CGFloat = 10
    static let avatarSize: CGFloat = 34
    static let avatarGap: CGFloat = 6
    /// 图片 / 投票气泡的固定宽度（原型 300）。
    static let mediaWidth: CGFloat = 300
    /// 贴纸消息的图片边长（原型 `ChatlyStickers.art(key, 150)`）。
    static let stickerSize: CGFloat = 150

    /// 气泡最大宽度：行宽的 78%，不超过 480（`.bubble { max-width: min(78%, 480px) }`）。
    static func maxWidth(contentWidth: CGFloat) -> CGFloat {
        min((contentWidth - listPadding * 2) * 0.78, 480)
    }

    static func mediaWidth(contentWidth: CGFloat) -> CGFloat {
        min(mediaWidth, maxWidth(contentWidth: contentWidth))
    }

    /// 单张图片的显示高度：按原图宽高比，限制在 120...360；没有尺寸信息时用原型的 3:2（300×200）。
    static func coverHeight(width: CGFloat, pixelWidth: Int?, pixelHeight: Int?) -> CGFloat {
        guard let pixelWidth, let pixelHeight, pixelWidth > 0, pixelHeight > 0 else {
            return (width * 2 / 3).rounded()
        }
        let height = width * CGFloat(pixelHeight) / CGFloat(pixelWidth)
        return min(max(height.rounded(), 120), 360)
    }
}

/// 相册排版（原型 `.album.n2…n5`）：2 张并排、3 张一大两小、4 张田字、更多三列。
struct V4AlbumLayout: Equatable {
    let frames: [CGRect]
    let size: CGSize

    static let gap: CGFloat = 2

    init(count: Int, width: CGFloat) {
        let gap = Self.gap
        switch count {
        case ...1:
            size = CGSize(width: width, height: 200)
            frames = count == 1 ? [CGRect(origin: .zero, size: size)] : []
        case 2:
            let w = (width - gap) / 2
            size = CGSize(width: width, height: 170)
            frames = [CGRect(x: 0, y: 0, width: w, height: 170), CGRect(x: w + gap, y: 0, width: w, height: 170)]
        case 3:
            let height: CGFloat = 220
            let small = (width - gap) / 3
            let big = width - gap - small
            let half = (height - gap) / 2
            size = CGSize(width: width, height: height)
            frames = [
                CGRect(x: 0, y: 0, width: big, height: height),
                CGRect(x: big + gap, y: 0, width: small, height: half),
                CGRect(x: big + gap, y: half + gap, width: small, height: half),
            ]
        case 4:
            let w = (width - gap) / 2
            let h: CGFloat = (260 - gap) / 2
            size = CGSize(width: width, height: 260)
            frames = (0..<4).map { index in
                CGRect(x: CGFloat(index % 2) * (w + gap), y: CGFloat(index / 2) * (h + gap), width: w, height: h)
            }
        default:
            let w = (width - gap * 2) / 3
            let h: CGFloat = 100
            let rows = (count + 2) / 3
            size = CGSize(width: width, height: CGFloat(rows) * h + CGFloat(rows - 1) * gap)
            frames = (0..<count).map { index in
                CGRect(x: CGFloat(index % 3) * (w + gap), y: CGFloat(index / 3) * (h + gap), width: w, height: h)
            }
        }
    }
}

// MARK: - 气泡形状

/// 气泡形状（原型 `.bubble` + `.tail::before`）：圆角 18；带尾巴时靠头像一侧的下角收成 4，
/// 并在气泡外侧画一个 10×16 的尾巴（向外伸出 6pt）。
struct V4BubbleShape: Shape {
    let isOutgoing: Bool
    let hasTail: Bool
    /// 图片气泡不画尾巴（只收下角）。
    var drawsTail = true
    var radius: CGFloat = V4Tokens.Radius.bubble

    func path(in rect: CGRect) -> Path {
        let r = min(radius, min(rect.width, rect.height) / 2)
        let small = min(4, r)
        let bottomLeft = hasTail && !isOutgoing ? small : r
        let bottomRight = hasTail && isOutgoing ? small : r

        var path = Path()
        path.move(to: CGPoint(x: rect.minX + r, y: rect.minY))
        path.addLine(to: CGPoint(x: rect.maxX - r, y: rect.minY))
        path.addArc(
            center: CGPoint(x: rect.maxX - r, y: rect.minY + r), radius: r,
            startAngle: .degrees(-90), endAngle: .degrees(0), clockwise: false
        )
        path.addLine(to: CGPoint(x: rect.maxX, y: rect.maxY - bottomRight))
        path.addArc(
            center: CGPoint(x: rect.maxX - bottomRight, y: rect.maxY - bottomRight), radius: bottomRight,
            startAngle: .degrees(0), endAngle: .degrees(90), clockwise: false
        )
        path.addLine(to: CGPoint(x: rect.minX + bottomLeft, y: rect.maxY))
        path.addArc(
            center: CGPoint(x: rect.minX + bottomLeft, y: rect.maxY - bottomLeft), radius: bottomLeft,
            startAngle: .degrees(90), endAngle: .degrees(180), clockwise: false
        )
        path.addLine(to: CGPoint(x: rect.minX, y: rect.minY + r))
        path.addArc(
            center: CGPoint(x: rect.minX + r, y: rect.minY + r), radius: r,
            startAngle: .degrees(180), endAngle: .degrees(270), clockwise: false
        )
        path.closeSubpath()

        guard hasTail, drawsTail else { return path }
        // 尾巴：clip-path path("M10 0 V16 H0 C5 14 9 10 10 0 Z")（对方，left: -6）及其水平镜像（己方，right: -6）。
        let top = rect.maxY - 16
        var tail = Path()
        if isOutgoing {
            let x = rect.maxX - 4
            // 绕向须与气泡主体一致（顺时针）：尾巴与主体有 4pt 重叠，绕向相反时非零环绕填充会把重叠处挖空。
            tail.move(to: CGPoint(x: x, y: top))
            tail.addCurve(
                to: CGPoint(x: x + 10, y: top + 16),
                control1: CGPoint(x: x + 1, y: top + 10),
                control2: CGPoint(x: x + 5, y: top + 14)
            )
            tail.addLine(to: CGPoint(x: x, y: top + 16))
        } else {
            let x = rect.minX - 6
            tail.move(to: CGPoint(x: x + 10, y: top))
            tail.addLine(to: CGPoint(x: x + 10, y: top + 16))
            tail.addLine(to: CGPoint(x: x, y: top + 16))
            tail.addCurve(
                to: CGPoint(x: x + 10, y: top),
                control1: CGPoint(x: x + 5, y: top + 14),
                control2: CGPoint(x: x + 9, y: top + 10)
            )
        }
        tail.closeSubpath()
        path.addPath(tail)
        return path
    }
}

// MARK: - 内容排版

private struct V4BubbleStretchKey: LayoutValueKey {
    static let defaultValue = false
}

extension View {
    /// 气泡内需要撑满气泡宽度的部件（引用、译文、时间行、发送者行）。
    /// 气泡宽度 = 各部件自然宽度的最大值（不超过上限），标记的部件再被拉到这个宽度。
    @ViewBuilder
    func v4BubbleStretch() -> some View {
        if #available(iOS 16.0, macOS 13.0, *) {
            layoutValue(key: V4BubbleStretchKey.self, value: true)
                .frame(maxWidth: .infinity, alignment: .leading)
        } else {
            self
        }
    }
}

/// 气泡内容的纵向排版：宽度收紧到内容（CSS 的 shrink-to-fit），标记了 `v4BubbleStretch()` 的部件撑满。
/// iOS 15 没有 `Layout` 协议，退回普通 `VStack`（各部件按自身宽度，不撑满）。
struct V4BubbleStack<Content: View>: View {
    @ViewBuilder let content: () -> Content

    var body: some View {
        if #available(iOS 16.0, macOS 13.0, *) {
            V4BubbleStackLayout { content() }
        } else {
            VStack(alignment: .leading, spacing: 0) { content() }
        }
    }
}

@available(iOS 16.0, macOS 13.0, *)
private struct V4BubbleStackLayout: Layout {
    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout Void) -> CGSize {
        let width = resolvedWidth(proposal: proposal, subviews: subviews)
        let height = subviews.reduce(CGFloat(0)) { total, subview in
            total + subview.sizeThatFits(ProposedViewSize(width: width, height: nil)).height
        }
        return CGSize(width: width, height: height)
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout Void) {
        var y = bounds.minY
        for subview in subviews {
            let size = subview.sizeThatFits(ProposedViewSize(width: bounds.width, height: nil))
            subview.place(
                at: CGPoint(x: bounds.minX, y: y),
                anchor: .topLeading,
                proposal: ProposedViewSize(width: bounds.width, height: size.height)
            )
            y += size.height
        }
    }

    /// 撑满的部件按自然宽度（不换行）量，其余按上限量；取最大值并不超过上限。
    private func resolvedWidth(proposal: ProposedViewSize, subviews: Subviews) -> CGFloat {
        let limit = proposal.width ?? .infinity
        var width: CGFloat = 0
        for subview in subviews {
            let measured: CGFloat
            if subview[V4BubbleStretchKey.self] {
                measured = subview.sizeThatFits(.unspecified).width
            } else {
                measured = subview.sizeThatFits(ProposedViewSize(width: proposal.width, height: nil)).width
            }
            if measured.isFinite { width = max(width, measured) }
        }
        return min(width, limit)
    }
}

// MARK: - 时间与状态

/// 气泡右下角的时间与状态（原型 `.meta`）：11.5pt，已置顶 / 已编辑 + 时间 + 送达勾（发送中时钟、已送达单勾、已读双勾）。
struct V4BubbleMeta: View {
    let time: String
    var isEdited = false
    var isPinned = false
    var delivery: MessageDeliveryIcon = .none
    var isRead = false
    var color: Color
    /// 群聊里点送达勾查看已读详情。
    var onOpenReads: (() -> Void)? = nil
    var messageID: String = ""

    static let fontSize: CGFloat = 11.5

    /// 正文末尾预留的空白：与时间行等宽的透明文字，放不下时自动换到下一行（等价于 CSS 的 float: right）。
    static func reserveText(time: String, isEdited: Bool, isPinned: Bool, hasTick: Bool, theme: V4Theme) -> Text {
        var label = time
        if isEdited { label = RedCodeL10n.string("chat_message_edited") + "\u{00A0}" + label }
        if isPinned { label = "\u{2007}\u{2007}\u{2007}" + label }
        if hasTick { label += "\u{2007}\u{2007}\u{2007}" }
        // 两个不换行空格 ≈ 原型的 10pt 左间距。
        return Text(verbatim: "\u{00A0}\u{00A0}\u{00A0}" + label.replacingOccurrences(of: " ", with: "\u{00A0}"))
            .font(.system(size: theme.fontScale.scaled(fontSize)))
            .foregroundColor(.clear)
    }

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4MessageTapGuard) private var shouldSuppressTap

    var body: some View {
        HStack(spacing: 2) {
            if isPinned {
                V4Icon("pin", points: 12)
                    .accessibilityLabel(Text(verbatim: RedCodeL10n.string("chat_message_pinned")))
            }
            if isEdited {
                Text(verbatim: RedCodeL10n.string("chat_message_edited"))
            }
            Text(verbatim: time)
                .accessibilityIdentifier("message-time-\(messageID)")
            tick
        }
        .font(.system(size: theme.fontScale.scaled(Self.fontSize)))
        .foregroundColor(color)
        .lineLimit(1)
        .fixedSize()
    }

    @ViewBuilder
    private var tick: some View {
        switch delivery {
        case .none, .failed:
            EmptyView()
        case .sending:
            V4Icon("clock", size: .xs)
                .accessibilityIdentifier("message-sending-\(messageID)")
        case .delivered:
            let glyph = V4Icon(isRead ? "checks" : "check", size: .xs)
            if let onOpenReads {
                Button {
                    if !shouldSuppressTap() { onOpenReads() }
                } label: {
                    glyph.contentShape(Rectangle().inset(by: -6))
                }
                .buttonStyle(.plain)
                .accessibilityLabel(RedCodeL10n.string("chat_read_details"))
                .accessibilityIdentifier("message-reads-\(messageID)")
            } else {
                glyph
                    .accessibilityLabel(Text(verbatim: RedCodeL10n.string("chat_message_delivered")))
                    .accessibilityIdentifier("message-delivered-\(messageID)")
            }
        }
    }
}

// MARK: - 引用、转发来源、回应

/// 引用回复（原型 `.quote`）：左侧 3pt 竖线 + 浅底，名字 600，正文一行。
struct V4QuoteView: View {
    let name: String
    let text: String
    let isOutgoing: Bool

    @Environment(\.v4Theme) private var theme

    var body: some View {
        let accentColor = theme.bubbleAccent(outgoing: isOutgoing)
        VStack(alignment: .leading, spacing: 0) {
            Text(verbatim: name)
                .font(theme.font(.sm, weight: .semibold))
                .foregroundColor(theme.bubbleAccentText(outgoing: isOutgoing))
                .lineLimit(1)
            V4InlineEmoji.text(text, fontSize: theme.fontScale.scaled(V4TextSize.sm.points))
                .font(theme.font(.sm))
                .foregroundColor(isOutgoing ? theme.bubbleText(outgoing: true).opacity(0.8) : theme.colors.textSecondary)
                .lineLimit(1)
        }
        .padding(.vertical, 3)
        .padding(.leading, 11)
        .padding(.trailing, 8)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(
            (isOutgoing ? accentColor.opacity(0.14) : theme.accent.accentSoft)
                .overlay(alignment: .leading) { accentColor.frame(width: 3) }
        )
        .clipShape(V4QuoteShape())
        .padding(.top, 2)
        .padding(.bottom, 4)
    }
}

/// 引用块圆角：左 4、右 6（`border-radius: 4px 6px 6px 4px`）。
private struct V4QuoteShape: Shape {
    func path(in rect: CGRect) -> Path {
        var path = Path()
        let left: CGFloat = 4
        let right: CGFloat = 6
        path.move(to: CGPoint(x: rect.minX + left, y: rect.minY))
        path.addLine(to: CGPoint(x: rect.maxX - right, y: rect.minY))
        path.addArc(center: CGPoint(x: rect.maxX - right, y: rect.minY + right), radius: right,
                    startAngle: .degrees(-90), endAngle: .degrees(0), clockwise: false)
        path.addLine(to: CGPoint(x: rect.maxX, y: rect.maxY - right))
        path.addArc(center: CGPoint(x: rect.maxX - right, y: rect.maxY - right), radius: right,
                    startAngle: .degrees(0), endAngle: .degrees(90), clockwise: false)
        path.addLine(to: CGPoint(x: rect.minX + left, y: rect.maxY))
        path.addArc(center: CGPoint(x: rect.minX + left, y: rect.maxY - left), radius: left,
                    startAngle: .degrees(90), endAngle: .degrees(180), clockwise: false)
        path.addLine(to: CGPoint(x: rect.minX, y: rect.minY + left))
        path.addArc(center: CGPoint(x: rect.minX + left, y: rect.minY + left), radius: left,
                    startAngle: .degrees(180), endAngle: .degrees(270), clockwise: false)
        path.closeSubpath()
        return path
    }
}

/// 转发来源（原型 `.fwd`）：转发图标 + “转发自 X”。
struct V4ForwardHeader: View {
    let text: String
    let isOutgoing: Bool

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 4) {
            V4Icon("forward", points: 14)
            Text(verbatim: text)
                .font(theme.font(.sm, weight: .medium))
                .lineLimit(1)
        }
        .foregroundColor(theme.bubbleAccentText(outgoing: isOutgoing))
        .padding(.bottom, 2)
        .accessibilityElement(children: .combine)
    }
}

/// 表情回应（原型 `.reactions` / `.reaction`）：26 高胶囊，自己回应过的为主色实底。
struct V4ReactionRow: View {
    let reactions: [MessageReactionSummary]
    let onTap: ((String) -> Void)?

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4MessageTapGuard) private var shouldSuppressTap

    var body: some View {
        HStack(spacing: 4) {
            ForEach(reactions) { reaction in
                Button {
                    if !shouldSuppressTap() { onTap?(reaction.reactionKey) }
                } label: {
                    HStack(spacing: 4) {
                        V4ReactionGlyph(key: reaction.reactionKey, size: 18)
                        Text(verbatim: "\(reaction.count)")
                            .font(theme.font(.sm, weight: .semibold).monospacedDigit())
                    }
                    .foregroundColor(reaction.hasSelf ? .white : theme.accent.accent)
                    .padding(.leading, 6)
                    .padding(.trailing, 9)
                    .frame(height: 26)
                    .background(Capsule().fill(reaction.hasSelf ? theme.accent.accent : theme.accent.accentSoft))
                    .contentShape(Capsule())
                }
                .buttonStyle(.plain)
            }
        }
        .padding(.top, 5)
    }
}

// MARK: - 译文

/// 译文块（原型 `.tr`）：虚线分隔 + 主色小标签（点按收起 / 展开）+ 译文；翻译中与失败可重试沿用现有状态。
struct V4TranslationBlock: View {
    let item: MessageTranslation
    let isOutgoing: Bool
    let messageID: String
    let onToggle: () -> Void
    let onRetry: () -> Void

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4MessageTapGuard) private var shouldSuppressTap

    var body: some View {
        let secondary = theme.bubbleSecondary(outgoing: isOutgoing)
        let labelColor: Color = isOutgoing && theme.isDark ? Color.white.opacity(0.8) : theme.accent.accent
        VStack(alignment: .leading, spacing: 2) {
            Button(action: { if !shouldSuppressTap(), item.phase == .success { onToggle() } }) {
                HStack(spacing: 2) {
                    V4Icon("translate", points: 13)
                    Text(verbatim: label)
                        .font(theme.font(11))
                        .lineLimit(1)
                }
                .foregroundColor(labelColor)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("translation-toggle-\(messageID)")
            switch item.phase {
            case .loading:
                EmptyView()
            case .success:
                if !item.collapsed {
                    Text(verbatim: item.text ?? "")
                        .font(theme.font(.sm))
                        .foregroundColor(secondary)
                        .fixedSize(horizontal: false, vertical: true)
                        .accessibilityIdentifier("translation-text-\(messageID)")
                }
            case .failed:
                let kind = item.failure ?? .unknown
                Text(verbatim: TranslationStrings.failureText(kind))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.danger)
                    .fixedSize(horizontal: false, vertical: true)
                if MessageTranslationController.isRetryable(kind) {
                    Button(action: { if !shouldSuppressTap() { onRetry() } }) {
                        Text(verbatim: RedCodeL10n.string("chat_retry"))
                            .font(theme.font(.sm, weight: .semibold))
                            .foregroundColor(labelColor)
                            .frame(minHeight: 28, alignment: .leading)
                    }
                    .buttonStyle(.plain)
                    .accessibilityIdentifier("translation-retry-\(messageID)")
                }
            }
        }
        .padding(.top, 5)
        .frame(maxWidth: .infinity, alignment: .leading)
        .overlay(alignment: .top) {
            V4DashedLine()
                .stroke(theme.colors.textTertiary.opacity(0.55), style: StrokeStyle(lineWidth: 1, dash: [3, 3]))
                .frame(height: 1)
        }
        .padding(.top, 5)
        .accessibilityIdentifier("translation-block-\(messageID)")
    }

    private var label: String {
        switch item.phase {
        case .loading:
            return RedCodeL10n.string("chat_translation_in_progress")
        case .success, .failed:
            let base = RedCodeL10n.format("chat_translation_result_label", TranslationStrings.languageName(item.target))
            guard item.phase == .success, item.collapsed else { return base }
            return "\(base) · \(RedCodeL10n.string("chat_translation_expand"))"
        }
    }
}

/// 发送人自己看到的原文（发送前翻译，`original_text`）：虚线分隔 + 小号次要色的“原文”标签与正文；对方的消息不会出现。
struct V4OriginalTextBlock: View {
    let text: String
    let isOutgoing: Bool
    let messageID: String

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(verbatim: RedCodeL10n.string("chat_original_text_label"))
                .font(theme.font(11))
                .foregroundColor(theme.bubbleSecondary(outgoing: isOutgoing))
                .lineLimit(1)
            Text(verbatim: text)
                .font(theme.font(.sm))
                .foregroundColor(theme.bubbleSecondary(outgoing: isOutgoing))
                .fixedSize(horizontal: false, vertical: true)
                .accessibilityIdentifier("original-text-\(messageID)")
        }
        .padding(.top, 5)
        .frame(maxWidth: .infinity, alignment: .leading)
        .overlay(alignment: .top) {
            V4DashedLine()
                .stroke(theme.colors.textTertiary.opacity(0.55), style: StrokeStyle(lineWidth: 1, dash: [3, 3]))
                .frame(height: 1)
        }
        .padding(.top, 5)
        .accessibilityIdentifier("original-block-\(messageID)")
    }
}

private struct V4DashedLine: Shape {
    func path(in rect: CGRect) -> Path {
        var path = Path()
        path.move(to: CGPoint(x: rect.minX, y: rect.midY))
        path.addLine(to: CGPoint(x: rect.maxX, y: rect.midY))
        return path
    }
}

// MARK: - 语音与文件

/// 语音条（原型 `.voice`）：42pt 主色圆形播放键 + 34 根波形柱 + 时长。
struct V4VoiceRow: View {
    let seed: String
    let duration: String
    let isPlaying: Bool
    let isLoading: Bool
    let isOutgoing: Bool
    /// 播放进度 0...1：已播部分的波形柱用主色，未播部分是淡色，边界随进度平滑推进（同 Telegram）。
    var progress: Double = 0

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 10) {
            ZStack {
                Circle().fill(theme.accent.accent)
                if isLoading {
                    ProgressView().progressViewStyle(CircularProgressViewStyle(tint: .white))
                } else {
                    V4Icon(isPlaying ? "pause" : "play", size: .md).foregroundColor(.white)
                }
            }
            .frame(width: 42, height: 42)
            .accessibilityLabel(Text(verbatim: RedCodeL10n.string(isPlaying ? "v4_voice_pause" : "v4_voice_play")))
            VStack(alignment: .leading, spacing: 3) {
                waveform
                    .frame(height: 22, alignment: .bottom)
                    .accessibilityHidden(true)
                Text(verbatim: duration)
                    .font(theme.font(.xs).monospacedDigit())
                    .foregroundColor(isOutgoing && theme.isDark ? .white.opacity(0.85) : theme.accent.accent)
            }
        }
        .padding(.vertical, 2)
    }

    private func bars(_ color: Color) -> some View {
        HStack(alignment: .bottom, spacing: 2) {
            ForEach(Array(V4VoiceWaveform.bars(seed: seed).enumerated()), id: \.offset) { _, height in
                RoundedRectangle(cornerRadius: 2, style: .continuous)
                    .fill(color)
                    .frame(width: 3, height: height)
            }
        }
    }

    /// 淡色底波形 + 主色波形按进度裁剪：边界连续推进，不是逐根跳变。
    private var waveform: some View {
        let count = CGFloat(V4VoiceWaveform.barCount)
        let total = count * 3 + (count - 1) * 2
        return ZStack(alignment: .leading) {
            bars(theme.accent.accent.opacity(0.35))
            bars(theme.accent.accent)
                .mask(alignment: .leading) {
                    Rectangle().frame(width: total * CGFloat(min(max(progress, 0), 1)))
                }
        }
        .frame(width: total, alignment: .leading)
    }

    /// 时长 m:ss（至少 0:01）。
    static func durationText(milliseconds: Int?) -> String {
        let seconds = max(1, (milliseconds ?? 0) / 1_000)
        return String(format: "%d:%02d", seconds / 60, seconds % 60)
    }
}

/// 文件行（原型 `.file`）：46pt 圆形图标底 + 文件名 600 + 大小。
struct V4FileRow<Trailing: View>: View {
    let name: String
    let detail: String
    let isOutgoing: Bool
    var iconName = "file"
    @ViewBuilder let trailing: () -> Trailing

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 10) {
            V4Icon(iconName, size: .md)
                .foregroundColor(.white)
                .frame(width: 46, height: 46)
                .background(Circle().fill(theme.bubbleAccent(outgoing: isOutgoing)))
            VStack(alignment: .leading, spacing: 1) {
                Text(verbatim: name)
                    .font(theme.font(.md, weight: .semibold))
                    .foregroundColor(theme.bubbleText(outgoing: isOutgoing))
                    .lineLimit(1)
                    .truncationMode(.middle)
                if !detail.isEmpty {
                    Text(verbatim: detail)
                        .font(theme.font(.xs))
                        .foregroundColor(theme.bubbleSecondary(outgoing: isOutgoing))
                        .lineLimit(1)
                }
            }
            trailing()
        }
        .padding(.vertical, 2)
    }
}

extension V4FileRow where Trailing == EmptyView {
    init(name: String, detail: String, isOutgoing: Bool, iconName: String = "file") {
        self.init(name: name, detail: detail, isOutgoing: isOutgoing, iconName: iconName) { EmptyView() }
    }
}

// MARK: - 投票

/// 投票卡片（原型 `.poll`，画在气泡里）：问题、类型说明、选项（未投票显示单选圈 / 多选框，投票后显示百分比与进度条）、
/// 总票数。操作沿用现有控制器：点选项只是选中，按“投票”提交；可撤销投票，发起人可结束投票（二次确认）。
struct V4PollCard<Footer: View>: View {
    @ObservedObject var controller: PollController
    let id: String
    let isOutgoing: Bool
    @ViewBuilder let footer: () -> Footer

    @State private var confirmClose = false
    @Environment(\.v4Theme) private var theme
    @Environment(\.v4MessageTapGuard) private var shouldSuppressTap

    var body: some View {
        let text = theme.bubbleText(outgoing: isOutgoing)
        VStack(alignment: .leading, spacing: 0) {
            if !controller.available {
                Text(verbatim: RedCodeL10n.string("poll_unavailable_short"))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.bubbleSecondary(outgoing: isOutgoing))
                footerRow(total: nil)
            } else if let poll = controller.polls[id] {
                loaded(poll)
            } else if controller.errors[id] != nil {
                Text(verbatim: RedCodeL10n.string("poll_error_title"))
                    .font(theme.font(.md, weight: .semibold))
                Text(verbatim: RedCodeL10n.string("poll_error_body"))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.bubbleSecondary(outgoing: isOutgoing))
                    .padding(.bottom, 6)
                textButton(RedCodeL10n.string("poll_retry")) { Task { await controller.load(id) } }
                footerRow(total: nil)
            } else {
                HStack { Spacer(); V4Spinner(size: 22); Spacer() }
                    .padding(.vertical, 12)
                footerRow(total: nil)
            }
        }
        .foregroundColor(text)
        .frame(maxWidth: .infinity, alignment: .leading)
        .task(id: id) { await controller.load(id) }
        .accessibilityIdentifier("poll-\(id)")
        .alert(
            Text(verbatim: RedCodeL10n.string("poll_close_confirm_title")),
            isPresented: $confirmClose
        ) {
            Button(RedCodeL10n.string("poll_close"), role: .destructive) { Task { await controller.perform(.close, id: id) } }
            Button(RedCodeL10n.string("cancel"), role: .cancel) {}
        } message: {
            Text(verbatim: RedCodeL10n.string("poll_close_confirm_body"))
        }
    }

    @ViewBuilder
    private func loaded(_ poll: ChatPoll) -> some View {
        let closed = poll.poll.closedAt != nil
        let total = PollMath.totalVotes(poll)
        let busy = controller.busy.contains(id)
        let actionable = controller.available && !busy && !closed
        let selected = controller.selected[id] ?? []
        let voted = !poll.myOptionIDs.isEmpty
        let showsResults = voted || closed
        let pendingChange = actionable && !selected.isEmpty && selected != Set(poll.myOptionIDs)

        Text(verbatim: poll.poll.question)
            .font(theme.font(.md, weight: .semibold))
            .fixedSize(horizontal: false, vertical: true)
        Text(verbatim: RedCodeL10n.string(
            closed ? "poll_kind_closed" : (poll.poll.multiple ? "poll_kind_multiple" : "poll_kind_single")
        ))
        .font(theme.font(.xs))
        .opacity(0.7)
        .padding(.bottom, 8)
        ForEach(poll.options.sorted { $0.position < $1.position }) { option in
            optionRow(
                option,
                multiple: poll.poll.multiple,
                isSelected: selected.contains(option.id),
                isMine: poll.myOptionIDs.contains(option.id),
                percent: PollMath.percent(votes: option.voteCount, total: total),
                showsResults: showsResults,
                actionable: actionable
            )
        }
        if !closed {
            HStack(spacing: 14) {
                if pendingChange {
                    textButton(RedCodeL10n.string("poll_vote"), weight: .semibold) {
                        Task { await controller.perform(.vote, id: id) }
                    }
                }
                if voted {
                    textButton(RedCodeL10n.string("poll_clear"), enabled: actionable) {
                        Task { await controller.perform(.clear, id: id) }
                    }
                }
                if poll.poll.creatorID == controller.userID {
                    // 结束入口仅对投票发起人可见，结束前二次确认。
                    textButton(RedCodeL10n.string("poll_close"), danger: true, enabled: actionable) { confirmClose = true }
                }
                if busy { V4Spinner(size: 16) }
            }
        }
        if controller.errors[id] != nil {
            HStack(spacing: 10) {
                Text(verbatim: RedCodeL10n.string("poll_failed"))
                    .font(theme.font(.xs))
                    .foregroundColor(theme.colors.danger)
                textButton(RedCodeL10n.string("poll_retry"), enabled: !busy) { Task { await controller.load(id) } }
            }
        }
        footerRow(total: total)
    }

    private func optionRow(
        _ option: ChatPoll.Option,
        multiple: Bool,
        isSelected: Bool,
        isMine: Bool,
        percent: Int,
        showsResults: Bool,
        actionable: Bool
    ) -> some View {
        let barColor = theme.bubbleAccent(outgoing: isOutgoing)
        return Button {
            guard !shouldSuppressTap() else { return }
            controller.toggle(option.id, pollID: id)
        } label: {
            HStack(alignment: .top, spacing: 8) {
                Group {
                    // 已出结果的选项显示百分比；改选中（尚未提交）的选项仍显示选中标记。
                    if showsResults, isMine || !isSelected {
                        Text(verbatim: "\(percent)%")
                            .font(theme.font(.md, weight: .semibold).monospacedDigit())
                            .lineLimit(1)
                            .minimumScaleFactor(0.8)
                    } else {
                        V4PollMark(
                            multiple: multiple,
                            isSelected: isSelected,
                            tint: barColor,
                            border: theme.bubbleText(outgoing: isOutgoing).opacity(0.4)
                        )
                    }
                }
                .frame(width: 40, alignment: .trailing)
                VStack(alignment: .leading, spacing: 5) {
                    HStack(alignment: .firstTextBaseline, spacing: 6) {
                        Text(verbatim: option.label)
                            .font(theme.font(.md, weight: isMine ? .semibold : .regular))
                            .multilineTextAlignment(.leading)
                            .fixedSize(horizontal: false, vertical: true)
                        if isMine {
                            V4Icon("check", points: 11)
                                .foregroundColor(.white)
                                .frame(width: 16, height: 16)
                                .background(
                                    RoundedRectangle(cornerRadius: multiple ? 4 : 8, style: .continuous).fill(barColor)
                                )
                        }
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    GeometryReader { proxy in
                        RoundedRectangle(cornerRadius: 2, style: .continuous)
                            .fill(barColor)
                            .frame(width: showsResults ? max(proxy.size.width * CGFloat(percent) / 100, percent > 0 ? 4 : 0) : 0)
                    }
                    .frame(height: 4)
                }
            }
            .padding(.bottom, 9)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .disabled(!actionable)
        .accessibilityIdentifier("poll-option-\(option.id)")
    }

    private func footerRow(total: Int?) -> some View {
        HStack(spacing: 0) {
            if let total {
                Text(verbatim: total > 0
                    ? RedCodeL10n.format("v4_poll_votes", total)
                    : RedCodeL10n.string("v4_poll_no_votes"))
                    .font(theme.font(.xs))
                    .opacity(0.75)
                    .frame(maxWidth: .infinity, alignment: .center)
            } else {
                Spacer(minLength: 0)
            }
            footer()
        }
        .padding(.top, 4)
    }

    private func textButton(
        _ title: String,
        weight: Font.Weight = .medium,
        danger: Bool = false,
        enabled: Bool = true,
        action: @escaping () -> Void
    ) -> some View {
        Button {
            guard !shouldSuppressTap() else { return }
            action()
        } label: {
            Text(verbatim: title)
                .font(theme.font(.sm, weight: weight))
                .foregroundColor(danger ? theme.colors.danger : theme.bubbleAccentText(outgoing: isOutgoing))
                .opacity(enabled ? 1 : 0.4)
                .frame(minHeight: 30)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .disabled(!enabled)
    }
}

/// 选项前的单选圈 / 多选框（原型 `.poll-mark`）：18pt、2pt 描边；选中后填充并打勾。
private struct V4PollMark: View {
    let multiple: Bool
    let isSelected: Bool
    let tint: Color
    let border: Color

    var body: some View {
        let shape = RoundedRectangle(cornerRadius: multiple ? 5 : 9, style: .continuous)
        ZStack {
            if isSelected {
                shape.fill(tint)
                V4Icon("check", points: 12).foregroundColor(.white)
            } else {
                shape.strokeBorder(border, lineWidth: 2)
            }
        }
        .frame(width: 18, height: 18)
    }
}

// MARK: - 胶囊与分隔线

/// 日期 / 系统提示胶囊（原型 `.date-pill` / `.system-pill`）：--system-pill 底白字，--fs-sm 500，内边距 3 / 10。
struct V4ChatPill: View {
    let text: String
    /// 胶囊内正文后的可点入口（如群公告“查看”）；`actionLabel` 或 `onAction` 为 nil 时不显示。
    var actionLabel: String? = nil
    var actionIdentifier: String? = nil
    var onAction: (() -> Void)? = nil

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4MessageTapGuard) private var shouldSuppressTap

    var body: some View {
        content
            .padding(.vertical, 3)
            .padding(.leading, 10)
            .padding(.trailing, hasAction ? 4 : 10)
            .background(
                RoundedRectangle(cornerRadius: 13, style: .continuous).fill(theme.colors.systemPill)
            )
            .frame(maxWidth: .infinity)
            .padding(.vertical, 8)
            .padding(.horizontal, 24)
    }

    private var hasAction: Bool { actionLabel != nil && onAction != nil }

    @ViewBuilder
    private var content: some View {
        if let actionLabel, let onAction {
            HStack(spacing: 2) {
                label
                Button(action: { if !shouldSuppressTap() { onAction() } }) {
                    Text(verbatim: actionLabel)
                        .font(theme.font(.sm, weight: .bold))
                        .foregroundColor(.white)
                        .padding(.horizontal, 6)
                        .frame(minHeight: 22)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityIdentifier(actionIdentifier ?? "")
            }
        } else {
            label
        }
    }

    private var label: some View {
        Text(verbatim: text)
            .font(theme.font(.sm, weight: .medium))
            .foregroundColor(.white)
            .multilineTextAlignment(.center)
            .fixedSize(horizontal: false, vertical: true)
    }
}

/// 未读分隔线（原型 `.unread-sep`）：通栏半透明底，居中文字 --fs-sm 500 次要色。
struct V4UnreadSeparator: View {
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Text(verbatim: RedCodeL10n.string("v4_chat_unread_separator"))
            .font(theme.font(.sm, weight: .medium))
            .foregroundColor(theme.colors.textSecondary)
            .padding(.vertical, 4)
            .frame(maxWidth: .infinity)
            .background(theme.colors.bg.opacity(0.78))
            .padding(.top, 10)
            .padding(.bottom, 4)
            .accessibilityAddTraits(.isHeader)
            .accessibilityIdentifier("chat.unread-separator")
    }
}

// MARK: - 壁纸

/// 聊天壁纸（原型 `.wallpaper`）：135° 三色渐变 + 120pt 平铺的四个小圆点纹样。
/// 外观页选了其它背景（原型 `WALLS`）时：渐变取头像渐变色、纯色取 --bg-secondary（与原型 `.has-wall` 一致，不画纹样）。
struct V4ChatWallpaper: View {
    var option: V4ChatWallpaperOption = .classic
    @Environment(\.v4Theme) private var theme

    var body: some View {
        switch option {
        case .classic:
            classic
        case .plain:
            theme.colors.bgSecondary.accessibilityHidden(true)
        default:
            V4Avatar.gradient(option.avatarGradientIndex ?? 1).linearGradient.accessibilityHidden(true)
        }
    }

    private var classic: some View {
        let colors = theme.colors
        return ZStack {
            V4Tokens.Gradient(
                angleDegrees: V4Tokens.Wallpaper.angleDegrees,
                colors: [colors.wallpaperA, colors.wallpaperB, colors.wallpaperC],
                stops: V4Tokens.Wallpaper.stops
            )
            .linearGradient
            Canvas { context, size in
                let tile = V4Tokens.Wallpaper.patternTile
                let columns = Int((size.width / tile).rounded(.up))
                let rows = Int((size.height / tile).rounded(.up))
                var dots = Path()
                for row in 0..<max(rows, 1) {
                    for column in 0..<max(columns, 1) {
                        let origin = CGPoint(x: CGFloat(column) * tile, y: CGFloat(row) * tile)
                        for dot in V4Tokens.Wallpaper.patternDots {
                            let center = CGPoint(x: origin.x + dot.x * tile, y: origin.y + dot.y * tile)
                            dots.addEllipse(in: CGRect(
                                x: center.x - dot.radius, y: center.y - dot.radius,
                                width: dot.radius * 2, height: dot.radius * 2
                            ))
                        }
                    }
                }
                context.fill(dots, with: .color(colors.wallpaperPattern))
            }
        }
        .accessibilityHidden(true)
    }
}
