import RedCodeCore
import SwiftUI

/// 底栏项。图标为资产名；“我的”可用自定义头像视图。
public struct V4BottomBarItem<ID: Hashable>: Identifiable {
    public enum Glyph {
        case icon(String)
        case avatar(V4Avatar)
    }

    public let id: ID
    public let title: String
    public let glyph: Glyph
    /// 角标文字；nil 或空串不显示。数量上限由调用方决定（外壳底栏为 99+）。
    public let badgeText: String?
    /// 无障碍标识（UI 测试按它点 Tab）；nil 不设置。
    public let accessibilityID: String?

    public init(id: ID, title: String, icon: String, badge: Int? = nil, accessibilityID: String? = nil) {
        self.init(id: id, title: title, glyph: .icon(icon), badgeText: Self.badgeText(badge), accessibilityID: accessibilityID)
    }

    public init(id: ID, title: String, avatar: V4Avatar, badge: Int? = nil, accessibilityID: String? = nil) {
        self.init(id: id, title: title, glyph: .avatar(avatar), badgeText: Self.badgeText(badge), accessibilityID: accessibilityID)
    }

    public init(id: ID, title: String, glyph: Glyph, badgeText: String?, accessibilityID: String? = nil) {
        self.id = id
        self.title = title
        self.glyph = glyph
        self.badgeText = badgeText.flatMap { $0.isEmpty ? nil : $0 }
        self.accessibilityID = accessibilityID
    }

    private static func badgeText(_ count: Int?) -> String? {
        guard let count, count > 0 else { return nil }
        return V4Badge.label(for: count)
    }
}

/// 底部 Tab：悬浮玻璃胶囊（原型 `.dock` + `.tabbar.glass`）。距下 21pt、左右 40pt、高 56、圆角 28、内边距 4；
/// 每项 48 高、10pt 600 字；选中项主色字 + 主色浅底原地淡入并轻微放大（0.86 → 1，回弹）。
/// 放在页面底部 `overlay(alignment: .bottom)`，列表内容从下方滚过。
public struct V4BottomBar<ID: Hashable>: View {
    let items: [V4BottomBarItem<ID>]
    @Binding var selection: ID
    /// 当前页是分组底色（设置 / 我的）时，遮罩渐变到分组底色，否则用普通底色，避免底部出现色带。
    var groupedBackdrop = false
    /// 激活胶囊的分数位置（0 = 第一项，1.5 = 第二、三项正中间）；非 nil 时胶囊按位置插值移动、
    /// 图标文字颜色按位置渐变（Tab 左右滑跟手）。nil 时按 `selection` 逐项淡入。
    var followPosition: CGFloat?
    /// 跟手时遮罩底色在普通底色与分组底色之间的混合量（0...1），覆盖 `groupedBackdrop`。
    var groupedAmount: CGFloat?

    @Environment(\.v4Theme) private var theme

    public static var dockInset: CGFloat { 21 }
    /// 底栏左右固定间距（比搜索框两侧的 16pt 大得多，各项宽度随之变窄；对照 Telegram 悬浮 Tab）。
    public static var dockSideInset: CGFloat { 40 }
    public static var barHeight: CGFloat { 56 }

    public init(_ items: [V4BottomBarItem<ID>], selection: Binding<ID>, groupedBackdrop: Bool = false, followPosition: CGFloat? = nil, groupedAmount: CGFloat? = nil) {
        self.items = items
        _selection = selection
        self.groupedBackdrop = groupedBackdrop
        self.followPosition = followPosition
        self.groupedAmount = groupedAmount
    }

    public var body: some View {
        HStack(spacing: 0) {
            ForEach(items) { item in
                tab(item)
            }
        }
        .background(followCapsule)
        .padding(4)
        .frame(height: Self.barHeight)
        .background(V4GlassBackground(RoundedRectangle(cornerRadius: 28, style: .continuous)))
        .padding(.horizontal, Self.dockSideInset)
        .padding(.bottom, Self.dockInset)
        // 底栏背后的渐变遮罩（对照聊天列表顶部分组栏，方向相反）：自下而上由底色渐隐到透明，
        // 列表滚到底栏后面时被盖住；向上多出 28pt，向下铺满到屏幕底边。
        .background(alignment: .bottom) {
            let mask = groupedAmount.map { V4ColorMix.mix(theme.colors.bg, theme.surfaces.grouped, $0) }
                ?? (groupedBackdrop ? theme.surfaces.grouped : theme.colors.bg)
            LinearGradient(
                stops: [
                    .init(color: mask.opacity(0), location: 0),
                    .init(color: mask.opacity(0.3), location: 0.4),
                    .init(color: mask.opacity(0.8), location: 0.8),
                    .init(color: mask, location: 1),
                ],
                startPoint: .top, endPoint: .bottom
            )
            .frame(maxWidth: .infinity)
            .frame(height: Self.barHeight + Self.dockInset + 28)
            .allowsHitTesting(false)
        }
    }

    /// 跟手胶囊：在各项等分的槽位之间按分数位置插值 x 与宽度（`V4FollowPaging.interpolatedFrame`）。
    private var followCapsule: some View {
        GeometryReader { geometry in
            if let followPosition, !items.isEmpty {
                let slotWidth = geometry.size.width / CGFloat(items.count)
                let slots = items.indices.map { V4PageSlot(x: CGFloat($0) * slotWidth, width: slotWidth) }
                if let frame = V4FollowPaging.interpolatedFrame(slots, position: followPosition) {
                    Capsule()
                        .fill(theme.accent.accentSoft)
                        .frame(width: frame.width, height: geometry.size.height)
                        .offset(x: frame.x)
                }
            }
        }
        .allowsHitTesting(false)
    }

    private func tab(_ item: V4BottomBarItem<ID>) -> some View {
        let on = item.id == selection
        let index = items.firstIndex { $0.id == item.id } ?? 0
        // 跟手时颜色与头像描边按“激活程度”渐变，否则按选中与否二选一。
        let activation: CGFloat = followPosition.map { V4FollowPaging.activation(index: index, position: $0) } ?? (on ? 1 : 0)
        return Button {
            AppLog.info("tab", "tap id=\(String(describing: item.id)) current=\(String(describing: selection)) follow=\(followPosition != nil)")
            guard item.id != selection else { return }
            selection = item.id
        } label: {
            VStack(spacing: 1) {
                glyph(item.glyph, activation: activation)
                    .frame(width: 24, height: 24)
                Text(verbatim: item.title)
                    .font(theme.font(10, weight: .semibold))
                    .lineLimit(1)
                    // 四等分后每格约 85pt：长标题（如西语“Configuración”）在大字号档下略缩小，不截断。
                    .minimumScaleFactor(0.8)
            }
            .foregroundColor(V4ColorMix.mix(theme.colors.text, theme.accent.accent, activation))
            .frame(maxWidth: .infinity)
            .frame(height: 48)
            .background(
                Capsule()
                    .fill(theme.accent.accentSoft)
                    .opacity(on && followPosition == nil ? 1 : 0)
                    .animation(V4Motion.eased(0.22), value: on)
                    .scaleEffect(on ? 1 : 0.86)
                    .animation(V4Motion.pop, value: on)
            )
            .overlay(alignment: .top) {
                if let badge = item.badgeText {
                    // 原型 top: 1px; left: calc(50% + 5px)：右半边起点再右移 5。
                    HStack(spacing: 0) {
                        Color.clear.frame(maxWidth: .infinity, maxHeight: 0)
                        V4Badge(text: badge, size: .small)
                            .background(Capsule().stroke(theme.colors.bg, lineWidth: 4))
                            .padding(.leading, 5)
                            .frame(maxWidth: .infinity, alignment: .leading)
                    }
                    .padding(.top, 1)
                }
            }
            .v4SelectionFade(on, enabled: followPosition == nil)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(Text(verbatim: item.title))
        .accessibilityValue(Text(verbatim: item.badgeText ?? ""))
        .accessibilityAddTraits(on ? [.isButton, .isSelected] : .isButton)
        .v4AccessibilityIdentifier(item.accessibilityID)
    }

    @ViewBuilder
    private func glyph(_ glyph: V4BottomBarItem<ID>.Glyph, activation: CGFloat) -> some View {
        switch glyph {
        case let .icon(name):
            V4Icon(name, size: .md)
        case let .avatar(avatar):
            avatar
                .frame(width: 24, height: 24)
                .overlay(Circle().stroke(theme.accent.accent, lineWidth: 2).opacity(Double(activation)).padding(-2))
        }
    }
}

private extension View {
    /// 逐项淡入（非跟手模式）；跟手模式由位置驱动的外层动画接管，这里不能再套一层。
    @ViewBuilder
    func v4SelectionFade(_ on: Bool, enabled: Bool) -> some View {
        if enabled { animation(V4Motion.eased(0.22), value: on) } else { self }
    }
}

extension View {
    /// 有标识才设置，避免覆盖上层或写入空标识。
    @ViewBuilder
    func v4AccessibilityIdentifier(_ identifier: String?) -> some View {
        if let identifier, !identifier.isEmpty {
            accessibilityIdentifier(identifier)
        } else {
            self
        }
    }
}
