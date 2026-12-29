import SwiftUI

/// 切换方向：决定滑块回弹与内容滑入方向（原型 `seg-in-r` / `seg-in-l`）。
public enum V4SlideDirection: Sendable, Equatable {
    /// 切到右侧标签，内容从右滑入。
    case forward
    /// 切到左侧标签，内容从左滑入。
    case backward
}

/// 分段 / 标签切换的纯状态（不依赖视图，便于单测）：选中项、方向、左右滑动目标。
public struct V4SegmentState<ID: Hashable>: Equatable {
    public let ids: [ID]
    public private(set) var selection: ID
    public private(set) var lastDirection: V4SlideDirection?

    /// 水平滑动超过该距离（pt）且水平分量大于垂直分量时切换到相邻标签。
    public static var swipeThreshold: CGFloat { 50 }

    public init(ids: [ID], selection: ID) {
        precondition(!ids.isEmpty, "V4SegmentState 至少需要一个标签")
        self.ids = ids
        self.selection = ids.contains(selection) ? selection : ids[0]
    }

    public var selectedIndex: Int { ids.firstIndex(of: selection) ?? 0 }

    /// 选中某项；返回切换方向（未变化或不存在返回 nil）。
    @discardableResult
    public mutating func select(_ id: ID) -> V4SlideDirection? {
        guard let target = ids.firstIndex(of: id), id != selection else { return nil }
        let direction: V4SlideDirection = target > selectedIndex ? .forward : .backward
        selection = id
        lastDirection = direction
        return direction
    }

    /// 根据拖动位移计算应切换到的相邻标签：左滑（dx < 0）→ 下一个，右滑 → 上一个；到头不循环。
    public func swipeTarget(translation: CGSize, threshold: CGFloat = V4SegmentState.swipeThreshold) -> ID? {
        guard abs(translation.width) > threshold, abs(translation.width) > abs(translation.height) else { return nil }
        let next = selectedIndex + (translation.width < 0 ? 1 : -1)
        guard ids.indices.contains(next) else { return nil }
        return ids[next]
    }
}

public struct V4SegmentItem<ID: Hashable>: Identifiable {
    public let id: ID
    public let title: String
    public let badge: Int?

    public init(id: ID, title: String, badge: Int? = nil) {
        self.id = id
        self.title = title
        self.badge = badge
    }
}

public enum V4SegmentedStyle: Sendable {
    /// 胶囊滑块（原型 `.kseg`）：等分、灰槽、选中白块 + 主色字。
    case pill
    /// 下划线滑块（原型 `.media-tabs`）：按文字宽度、主色 3pt 下划线、底部分隔线。
    case underline
}

/// 分段控件：选中块 / 下划线从旧位置回弹滑到新位置（`matchedGeometryEffect`）。
public struct V4SegmentedControl<ID: Hashable>: View {
    let items: [V4SegmentItem<ID>]
    @Binding var selection: ID
    let style: V4SegmentedStyle
    /// 紧凑胶囊（原型 `.gs-body .kseg button`：字号 12.5、文字与角标间距 4），分段多、带计数时用；放不下时文字缩小不换行。
    let compact: Bool

    @Environment(\.v4Theme) private var theme
    @Namespace private var namespace

    public init(_ items: [V4SegmentItem<ID>], selection: Binding<ID>, style: V4SegmentedStyle = .pill, compact: Bool = false) {
        self.items = items
        _selection = selection
        self.style = style
        self.compact = compact
    }

    public var body: some View {
        switch style {
        case .pill: pill
        case .underline: underline
        }
    }

    private var pill: some View {
        HStack(spacing: 2) {
            ForEach(items) { item in
                let on = item.id == selection
                Button { select(item.id) } label: {
                    HStack(spacing: compact ? 4 : 6) {
                        Text(verbatim: item.title)
                            .lineLimit(1)
                            .minimumScaleFactor(0.7)
                        if let badge = item.badge, badge > 0 {
                            V4Badge(count: badge, size: .small)
                        }
                    }
                    .font(theme.font(compact ? 12.5 : V4TextSize.sm.points, weight: .semibold))
                    .foregroundColor(on ? theme.accent.accent : theme.colors.textSecondary)
                    .frame(maxWidth: .infinity)
                    .frame(height: 34)
                    .background {
                        if on {
                            Capsule()
                                .fill(theme.surfaces.segmentThumb)
                                .shadow(color: .black.opacity(0.1), radius: 2, x: 0, y: 1)
                                .matchedGeometryEffect(id: "thumb", in: namespace)
                                .allowsHitTesting(false)
                        }
                    }
                    .contentShape(Capsule())
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(on ? .isSelected : [])
                .accessibilityIdentifier("v4-segment-\(String(describing: item.id))")
            }
        }
        .padding(3)
        .background(Capsule().fill(theme.surfaces.field))
    }

    private var underline: some View {
        HStack(spacing: 4) {
            ForEach(items) { item in
                let on = item.id == selection
                Button { select(item.id) } label: {
                    Text(verbatim: item.title)
                        .font(theme.font(.md, weight: .medium))
                        .foregroundColor(on ? theme.accent.accent : theme.colors.textSecondary)
                        .padding(10)
                        .overlay(alignment: .bottom) {
                            if on {
                                UnevenTopRoundedRectangle(radius: 3)
                                    .fill(theme.accent.accent)
                                    .frame(height: 3)
                                    .padding(.horizontal, 6)
                                    .offset(y: 1)
                                    .matchedGeometryEffect(id: "line", in: namespace)
                                    .allowsHitTesting(false)
                            }
                        }
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(on ? .isSelected : [])
            }
            Spacer(minLength: 0)
        }
        .padding(.horizontal, 12)
        // 分隔线在下划线之下（原型下划线压在 border-bottom 上）。
        .background(alignment: .bottom) {
            Rectangle().fill(theme.colors.separator).frame(height: 1)
        }
    }

    private func select(_ id: ID) {
        guard id != selection else { return }
        withAnimation(V4Motion.slider) { selection = id }
    }
}

/// 仅上方两角圆角的矩形（下划线滑块，iOS 15 无 `UnevenRoundedRectangle`）。
struct UnevenTopRoundedRectangle: Shape {
    let radius: CGFloat

    func path(in rect: CGRect) -> Path {
        let r = min(radius, rect.height, rect.width / 2)
        var path = Path()
        path.move(to: CGPoint(x: rect.minX, y: rect.maxY))
        path.addLine(to: CGPoint(x: rect.minX, y: rect.minY + r))
        path.addQuadCurve(to: CGPoint(x: rect.minX + r, y: rect.minY), control: CGPoint(x: rect.minX, y: rect.minY))
        path.addLine(to: CGPoint(x: rect.maxX - r, y: rect.minY))
        path.addQuadCurve(to: CGPoint(x: rect.maxX, y: rect.minY + r), control: CGPoint(x: rect.maxX, y: rect.minY))
        path.addLine(to: CGPoint(x: rect.maxX, y: rect.maxY))
        path.closeSubpath()
        return path
    }
}

/// 分段内容容器：切换后内容按方向滑入（不透明度 0.2 → 1、位移 28pt，300ms），内容区左右滑动切到相邻标签。
/// 会话分组胶囊不要用它（原型避免与会话行左滑冲突）。
public struct V4SegmentedPager<ID: Hashable, Content: View>: View {
    let ids: [ID]
    @Binding var selection: ID
    let content: (ID) -> Content

    /// 上一次渲染的选中项：选中变化的那一帧仍是旧值，用来同步算出滑入方向。
    @State private var previous: ID?

    public init(ids: [ID], selection: Binding<ID>, @ViewBuilder content: @escaping (ID) -> Content) {
        self.ids = ids
        _selection = selection
        self.content = content
    }

    private var direction: V4SlideDirection {
        guard let previous else { return .forward }
        var state = V4SegmentState(ids: ids, selection: previous)
        return state.select(selection) ?? .forward
    }

    public var body: some View {
        ZStack {
            content(selection)
                .id(selection)
                .transition(
                    .asymmetric(
                        insertion: .modifier(
                            active: V4SlideInModifier(offset: direction == .forward ? 28 : -28, opacity: 0.2),
                            identity: V4SlideInModifier(offset: 0, opacity: 1)
                        ),
                        removal: .identity
                    )
                )
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        .contentShape(Rectangle())
        .simultaneousGesture(
            DragGesture(minimumDistance: 20).onEnded { value in
                let state = V4SegmentState(ids: ids, selection: selection)
                if let target = state.swipeTarget(translation: value.translation) {
                    withAnimation(V4Motion.slider) { selection = target }
                }
            }
        )
        // 内容区右滑切到上一个标签；已在第一个标签时右滑没有可切的，交给全屏右滑返回。
        .v4ClaimsHorizontalSwipe(allowsBackSwipe: ids.first == selection)
        .onChange(of: selection) { previous = $0 }
        .onAppear { previous = selection }
        .animation(V4Motion.eased(0.3), value: selection)
    }
}

struct V4SlideInModifier: ViewModifier {
    let offset: CGFloat
    let opacity: Double

    func body(content: Content) -> some View {
        content.offset(x: offset).opacity(opacity)
    }
}
