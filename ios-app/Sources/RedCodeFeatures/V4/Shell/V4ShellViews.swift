import RedCodeCore
import SwiftUI

// v4 导航外壳的布局：四个 Tab 的内容区 + 悬浮玻璃底栏 + 聊天页“+”菜单浮层。
// 外壳只管布局与切换，各 Tab 的导航栈与页面由调用方（App/AppRootView.swift）装配。

// MARK: - 根页底部留白

private struct V4ShellBottomClearanceKey: EnvironmentKey {
    static let defaultValue: CGFloat = 0
}

/// 外壳交给 Tab 根页去画的底栏（`V4ShellBarPlacement.rootPages`）：四项、选中项与外壳层面的隐藏状态。
struct V4ShellRootBar {
    let items: [V4BottomBarItem<AppTab>]
    let selection: Binding<AppTab>
    let hidden: Bool
    /// 主 tab 跟手状态与带动画吸附（拖动结束 / 取消时调用，下标可能等于起点 = 弹回）；不跟手时为 nil。
    var follow: V4TabFollowModel?
    var settle: ((Int) -> Void)?
}

private struct V4ShellRootBarKey: EnvironmentKey {
    static var defaultValue: V4ShellRootBar? { nil }
}

extension EnvironmentValues {
    /// 外壳给 Tab 根页的底部留白（悬浮底栏盖住的高度，已扣除系统底部安全区）；不在外壳里时为 0。
    var v4ShellBottomClearance: CGFloat {
        get { self[V4ShellBottomClearanceKey.self] }
        set { self[V4ShellBottomClearanceKey.self] = newValue }
    }

    /// 需要根页自己画的底栏；外壳自己画底栏（默认）或不在外壳里时为 nil。
    var v4ShellRootBar: V4ShellRootBar? {
        get { self[V4ShellRootBarKey.self] }
        set { self[V4ShellRootBarKey.self] = newValue }
    }
}

private struct V4ShellRootClearance: ViewModifier {
    let barHidden: Bool
    let handlesSwipePaging: Bool
    @Environment(\.v4ShellBottomClearance) private var clearance
    @Environment(\.v4ShellRootBar) private var rootBar

    func body(content: Content) -> some View {
        // 用 safeAreaInset 而不是 padding：列表内容仍从悬浮底栏下方滚过，滚到底时最后一项停在底栏之上。
        // 必须加在导航栈里面的根页上（加在导航栈外面不会传进去）。
        content
            .safeAreaInset(edge: .bottom, spacing: 0) {
                Color.clear.frame(height: clearance)
            }
            .modifier(OptionalSwipePaging(enabled: handlesSwipePaging))
            .overlay(alignment: .bottom) {
                // 底栏画在根页里：推入子页时随根页一起左移、变暗（FR-012 补充），而不是先消失再推入。
                if let rootBar {
                    ZStack {
                        if !(rootBar.hidden || barHidden) {
                            V4RootBarHost(rootBar: rootBar, barHidden: barHidden)
                                .transition(.opacity)
                        }
                    }
                    .frame(maxWidth: .infinity, alignment: .bottom)
                    // 贴屏幕底边（不停在 Home 指示条上方），键盘弹出时留在键盘后面不上移。
                    .ignoresSafeArea(edges: .bottom)
                    .animation(V4Motion.standard, value: rootBar.hidden || barHidden)
                }
            }
    }
}

/// 非聊天 Tab 根页的左右滑切页（聊天页自己带分组信息，另行挂载）。
private struct OptionalSwipePaging: ViewModifier {
    let enabled: Bool

    @ViewBuilder
    func body(content: Content) -> some View {
        if enabled { content.v4TabSwipePaging() } else { content }
    }
}

public extension View {
    /// Tab 根页为悬浮底栏留出底部空间（外壳选 `.rootPages` 时同时在这里画底栏）。只用于四个 Tab 的根页。
    /// - Parameter barHidden: 根页自己的临时隐藏（例如聊天列表编辑栏、底部菜单占住底栏位置时）。
    /// - Parameter handlesSwipePaging: 是否由这里挂左右滑切页；聊天页要先切分组，传 false 自己挂。
    func v4ShellRootClearance(barHidden: Bool = false, handlesSwipePaging: Bool = true) -> some View {
        modifier(V4ShellRootClearance(barHidden: barHidden, handlesSwipePaging: handlesSwipePaging))
    }
}

/// 底栏画在哪里。
public enum V4ShellBarPlacement: Sendable {
    /// 外壳在所有内容之上画一份（离屏快照与预览用）。
    case shell
    /// 由各 Tab 根页（`v4ShellRootClearance`）在自己页面里画：真实应用用这个，
    /// 这样推入子页时底栏属于下层页，随它一起左移、变暗，返回时一起回来。
    case rootPages
}

// MARK: - Tab 根页

/// Tab 根页骨架：v4 顶栏 + 内容，隐藏系统导航栏，底部给悬浮底栏留白。
/// 顶栏背景延伸到状态栏下方（`style` 与顶栏一致）。
public struct V4TabRootPage<TopBar: View, Content: View>: View {
    let style: V4TopBarStyle
    let topBar: TopBar
    let content: Content

    @Environment(\.v4Theme) private var theme

    public init(style: V4TopBarStyle = .plain, @ViewBuilder topBar: () -> TopBar, @ViewBuilder content: () -> Content) {
        self.style = style
        self.topBar = topBar()
        self.content = content()
    }

    public var body: some View {
        VStack(spacing: 0) {
            topBar
            content
                .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .v4ShellRootClearance()
        .background((style == .grouped ? theme.surfaces.grouped : theme.colors.bg).ignoresSafeArea())
        .redcodeHidesNavigationBar()
    }
}

// MARK: - 外壳

/// 外壳布局：内容区铺满，底栏悬浮在内容之上（原型 `.dock`，距屏幕左右下 21pt），“+”菜单浮层盖住全部。
///
/// - 底栏只在 Tab 根页显示。`.rootPages`（真实应用）由根页自己画，子页自然没有底栏；
///   `.shell`（默认，离屏快照）由外壳画，`barHidden` 控制隐藏。
/// - Tab 切换只有底栏选中底色的淡入与轻微放大（`V4BottomBar`），内容区直接切换。
public struct V4ShellFrame<Content: View>: View {
    @Binding var selection: AppTab
    let badgeCounts: [AppTab: Int]
    let selfAvatar: V4Avatar
    let barHidden: Bool
    let barPlacement: V4ShellBarPlacement
    @Binding var plusMenuPresented: Bool
    let plusMenuEntries: [V4PlusMenuEntry]
    let onPlusMenuEntry: (V4PlusMenuEntry) -> Void
    let content: Content

    @State private var safeAreaBottom: CGFloat = 0
    /// 主 tab 跟手状态：只持有、不观察，拖动每一帧只刷新观察它的页与底栏叶子视图。
    @State private var follow: V4TabFollowModel
    private let followsTabSwipe: Bool

    public init(
        selection: Binding<AppTab>,
        badgeCounts: [AppTab: Int],
        selfAvatar: V4Avatar,
        barHidden: Bool = false,
        barPlacement: V4ShellBarPlacement = .shell,
        followsTabSwipe: Bool = true,
        plusMenuPresented: Binding<Bool>,
        plusMenuEntries: [V4PlusMenuEntry],
        onPlusMenuEntry: @escaping (V4PlusMenuEntry) -> Void,
        @ViewBuilder content: () -> Content
    ) {
        _selection = selection
        self.badgeCounts = badgeCounts
        self.selfAvatar = selfAvatar
        self.barHidden = barHidden
        self.barPlacement = barPlacement
        self.followsTabSwipe = followsTabSwipe
        _follow = State(initialValue: V4TabFollowModel(position: CGFloat(AppTab.allCases.firstIndex(of: selection.wrappedValue) ?? 0)))
        _plusMenuPresented = plusMenuPresented
        self.plusMenuEntries = plusMenuEntries
        self.onPlusMenuEntry = onPlusMenuEntry
        self.content = content()
    }

    public var body: some View {
        ZStack {
            content
                .environment(\.v4ShellBottomClearance, V4ShellMetrics.rootInset(safeAreaBottom: safeAreaBottom))
                .environment(\.v4ShellRootBar, barPlacement == .rootPages ? rootBar : nil)
                .environment(\.v4TabFollow, followsTabSwipe ? follow : nil)
                .background(
                    GeometryReader { proxy in
                        Color.clear
                            .onAppear { follow.pageWidth = proxy.size.width }
                            .onChange(of: proxy.size.width) { follow.pageWidth = $0 }
                    }
                )

            if barPlacement == .rootPages, followsTabSwipe {
                V4FollowBarOverlay(rootBar: rootBar, model: follow)
            }

            ZStack {
                if barPlacement == .shell, !barHidden {
                    VStack(spacing: 0) {
                        Spacer(minLength: 0)
                        V4BottomBar(Self.barItems(badgeCounts: badgeCounts, selfAvatar: selfAvatar), selection: $selection, groupedBackdrop: selection.hasGroupedBackdrop)
                    }
                    // 贴屏幕底边（不停在 Home 指示条上方），键盘弹出时留在键盘后面不上移。
                    .ignoresSafeArea(edges: .bottom)
                    .transition(.opacity)
                }
            }
            .animation(V4Motion.standard, value: barHidden)

            V4PlusMenuLayer(isPresented: $plusMenuPresented, entries: plusMenuEntries, onSelect: onPlusMenuEntry)
        }
        .background(
            GeometryReader { proxy in
                Color.clear
                    .onAppear { safeAreaBottom = proxy.safeAreaInsets.bottom }
                    .onChange(of: proxy.safeAreaInsets.bottom) { safeAreaBottom = $0 }
            }
            // 仅测硬件底部安全区（Home 指示条），避免弹出键盘时 safeAreaBottom 归零把 rootInset 从 62pt 顶成 96pt。
            .ignoresSafeArea(.keyboard)
        )
        .onAppear { follow.isEnabled = followsTabSwipe }
        .onChange(of: followsTabSwipe) { follow.isEnabled = $0 }
        // 通知跳转 / 外部链接改了选中项：走与点底栏、拖动松手同一套吸附。点底栏已经在 settleTab 里同时设好位置，这里不重复。
        .onChange(of: selection) { tab in
            let index = AppTab.allCases.firstIndex(of: tab) ?? 0
            guard follow.position != CGFloat(index) else { return }
            if follow.isEnabled {
                settleTab(to: index)
            } else {
                follow.position = CGFloat(index)
            }
        }
    }

    /// 带动画同时设好选中项与位置（拖动松手、点底栏、外部改选中项共用；下标等于起点 = 弹回）。
    /// 不在移动状态时先把底栏交给外壳层（页内底栏换成外壳那一份），下一轮再起动画：
    /// 新挂上来的底栏按终点值创建，若和动画同一帧就不会从起点滑出。
    /// 点到不相邻的 tab 时只让出发页与目标页滑一屏，胶囊仍从出发项滑到目标项。
    private func settleTab(to index: Int) {
        let tabs = AppTab.allCases
        guard tabs.indices.contains(index) else { return }
        var deferStart = !follow.isMoving
        if let running = follow.jump {
            // 上一次跳转还在途中又点了别处：先瞬时收尾到上次目标，避免页偏移公式切换时跳变。
            var transaction = Transaction()
            transaction.disablesAnimations = true
            withTransaction(transaction) {
                follow.position = CGFloat(running.to)
                follow.jump = nil
            }
            deferStart = true
        }
        follow.beginMoving()
        AppLog.info("tab", "settle to=\(String(describing: tabs[index])) from=\(follow.position) defer=\(deferStart) hidden=\(barHidden)")
        let start = {
            let from = follow.position
            let jump = from == from.rounded() ? V4TabJump.make(from: Int(from), to: index) : nil
            follow.jump = jump
            withAnimation(V4Motion.eased(0.3)) {
                selection = tabs[index]
                follow.position = CGFloat(index)
            }
            follow.endMovingAfterSettle()
        }
        if deferStart {
            DispatchQueue.main.async(execute: start)
        } else {
            start()
        }
    }

    private var rootBar: V4ShellRootBar {
        V4ShellRootBar(
            items: Self.barItems(badgeCounts: badgeCounts, selfAvatar: selfAvatar),
            selection: $selection,
            hidden: barHidden,
            follow: followsTabSwipe ? follow : nil,
            settle: { settleTab(to: $0) }
        )
    }

    /// 底栏四项：图标 Tab + “我的”头像；角标沿用 99+ 上限。
    static func barItems(badgeCounts: [AppTab: Int], selfAvatar: V4Avatar) -> [V4BottomBarItem<AppTab>] {
        AppTab.allCases.map { tab in
            let glyph: V4BottomBarItem<AppTab>.Glyph = tab.v4IconName.map { .icon($0) } ?? .avatar(selfAvatar)
            return V4BottomBarItem(
                id: tab,
                title: tab.title,
                glyph: glyph,
                badgeText: AppTab.badgeLabel(for: badgeCounts[tab] ?? 0),
                accessibilityID: tab.accessibilityID
            )
        }
    }
}

// MARK: - “+”菜单

/// 顶栏下方的玻璃弹出菜单（原型 `.cl-pop.glass`）：宽 200、圆角 18、上下内边距 6；
/// 每项 46 高、左右 16、图标主色 24pt + 12 间距 + --fs-md 文字，项间 1pt 分隔线。
public struct V4PlusMenuPanel: View {
    let entries: [V4PlusMenuEntry]
    let onSelect: (V4PlusMenuEntry) -> Void

    @Environment(\.v4Theme) private var theme

    public init(entries: [V4PlusMenuEntry], onSelect: @escaping (V4PlusMenuEntry) -> Void) {
        self.entries = entries
        self.onSelect = onSelect
    }

    public var body: some View {
        let shape = RoundedRectangle(cornerRadius: 18, style: .continuous)
        VStack(spacing: 0) {
            ForEach(Array(entries.enumerated()), id: \.element) { index, entry in
                Button {
                    onSelect(entry)
                } label: {
                    HStack(spacing: 12) {
                        V4Icon(entry.iconName, size: .md)
                            .foregroundColor(theme.accent.accent)
                        Text(verbatim: entry.title)
                            .font(theme.font(.md))
                            .foregroundColor(theme.colors.text)
                            .lineLimit(1)
                        Spacer(minLength: 0)
                    }
                    .padding(.horizontal, 16)
                    .frame(height: 46)
                    .contentShape(Rectangle())
                }
                .buttonStyle(V4RowPressStyle())
                .overlay(alignment: .top) {
                    if index > 0 {
                        Rectangle().fill(theme.colors.separator).frame(height: 1)
                    }
                }
                .accessibilityIdentifier(entry.accessibilityID)
            }
        }
        .padding(.vertical, 6)
        .frame(width: V4ShellMetrics.plusMenuWidth)
        // 只裁剪行的按压底色，玻璃投影画在形状之外不能裁掉。
        .clipShape(shape)
        .background(V4GlassBackground(shape, style: .panel))
    }
}

/// “+”菜单浮层：半透明遮罩（原型 --overlay 再乘 0.45）+ 右上角菜单；
/// 菜单以右上角为原点 0.88 → 1 弹出（200ms 回弹），点遮罩或选中一项后关闭。
struct V4PlusMenuLayer: View {
    @Binding var isPresented: Bool
    let entries: [V4PlusMenuEntry]
    let onSelect: (V4PlusMenuEntry) -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        ZStack(alignment: .topTrailing) {
            if isPresented {
                theme.colors.overlay
                    .opacity(0.45)
                    .ignoresSafeArea()
                    .contentShape(Rectangle())
                    .onTapGesture { isPresented = false }
                    .transition(.opacity)
                    .accessibilityHidden(true)
                V4PlusMenuPanel(entries: entries) { entry in
                    isPresented = false
                    onSelect(entry)
                }
                .padding(.top, V4ShellMetrics.plusMenuTop)
                .padding(.trailing, V4ShellMetrics.plusMenuTrailing)
                .transition(.scale(scale: 0.88, anchor: .topTrailing).combined(with: .opacity))
                .zIndex(1)
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topTrailing)
        .animation(.timingCurve(0.34, 1.4, 0.64, 1, duration: 0.2), value: isPresented)
    }
}

// MARK: - 应用根部的外观接入

private struct V4AppAppearanceModifier: ViewModifier {
    @ObservedObject var store: V4AppearanceStore

    func body(content: Content) -> some View {
        content
            .v4Themed(store)
            .environmentObject(store)
            .preferredColorScheme(store.themeMode.preferredColorScheme)
    }
}

public extension View {
    /// 在应用根视图调用一次：外观偏好（主题模式、主色、字号档）对整棵视图树生效。
    ///
    /// - `\.v4Theme` 由 `store` 驱动（跟随系统时读系统配色）；
    /// - 手动浅/深色时设置 `preferredColorScheme`，状态栏文字、键盘与系统弹窗随 v4 主题一起变；
    ///   跟随系统时不干预，状态栏跟系统；
    /// - `store` 同时作为环境对象下发，外观设置页直接读写。
    func v4AppAppearance(_ store: V4AppearanceStore) -> some View {
        modifier(V4AppAppearanceModifier(store: store))
    }
}


extension AppTab {
    /// 设置 / 我的页是分组底色（与 Android V4ShellTab.topBarStyle 的 Grouped 一致）。
    var hasGroupedBackdrop: Bool { self == .settings || self == .mine }
}
