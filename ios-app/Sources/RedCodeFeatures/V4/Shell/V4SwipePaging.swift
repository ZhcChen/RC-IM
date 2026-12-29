import RedCodeNetworking
import SwiftUI

// Tab 根页左右滑切页（对齐 Telegram）：手指向左滑 = 下一个。
// 聊天 Tab 先切顶部分组，到末尾 / 开头再切底部 Tab；其它 Tab 直接切底部 Tab。
// 判定是纯函数，手势只负责把位移与速度喂进来。

/// 一次横滑的决策结果。
public enum V4SwipePagingAction: Equatable, Sendable {
    case none
    /// 分组前进 / 后退一格（`+1` 下一个，`-1` 上一个）。
    case folder(delta: Int)
    /// 底部 Tab 前进 / 后退一格。
    case tab(delta: Int)
}

public enum V4SwipePaging {
    /// 水平位移门槛（pt）。
    public static let minDistance: CGFloat = 60
    /// 水平位移必须至少是竖向位移的这么多倍，斜向忽略。
    public static let horizontalRatio: CGFloat = 1.5
    /// 快速轻扫：速度（pt/s）不低于此值时，位移门槛放宽到 `fastMinDistance`。
    public static let fastVelocity: CGFloat = 800
    public static let fastMinDistance: CGFloat = 30
    /// 屏幕左边缘这么宽的范围留给返回手势，不触发切页。
    public static let leadingEdgeExclusion: CGFloat = 24

    /// 位移与速度是否构成“明显水平”的意图。
    public static func isHorizontalIntent(dx: CGFloat, dy: CGFloat, velocityX: CGFloat) -> Bool {
        let ax = abs(dx), ay = abs(dy)
        guard ax >= horizontalRatio * ay else { return false }
        if ax >= minDistance { return true }
        return ax >= fastMinDistance && abs(velocityX) >= fastVelocity
    }

    /// - Parameters:
    ///   - dx / dy: 手指总位移（向左为负）。
    ///   - velocityX: 水平速度（pt/s，向左为负），取不到时传 0。
    ///   - folderIndex: 聊天 Tab 当前分组下标；非聊天 Tab 传 nil。
    ///   - folderCount: 分组总数。
    ///   - tabIndex / tabCount: 当前底部 Tab 下标与总数。
    ///   - isEnabled: 页面是否允许切页（子页、搜索、弹层、选择模式、编辑中都应传 false）。
    public static func decide(
        dx: CGFloat,
        dy: CGFloat,
        velocityX: CGFloat = 0,
        folderIndex: Int?,
        folderCount: Int,
        tabIndex: Int,
        tabCount: Int,
        isEnabled: Bool
    ) -> V4SwipePagingAction {
        guard isEnabled, dx != 0, isHorizontalIntent(dx: dx, dy: dy, velocityX: velocityX) else { return .none }
        let delta = dx < 0 ? 1 : -1
        if let folderIndex, folderCount > 0 {
            let target = folderIndex + delta
            if target >= 0, target < folderCount { return .folder(delta: delta) }
        }
        let target = tabIndex + delta
        guard target >= 0, target < tabCount else { return .none }
        return .tab(delta: delta)
    }
}

/// 选择模式下批量置顶 / 静音的目标状态：全部已处于目标状态时反向，否则统一设为目标。
public enum V4ChatSelectionToggle {
    /// 返回应设置的置顶值：选中里有未置顶的 → true（全部置顶）；全部已置顶 → false。
    public static func pinTarget(for chats: [ChatSummary]) -> Bool {
        !chats.isEmpty && chats.contains { !$0.isPinned }
    }

    /// 返回应设置的静音值：选中里有未静音的 → true（全部静音）；全部已静音 → false。
    public static func muteTarget(for chats: [ChatSummary]) -> Bool {
        !chats.isEmpty && chats.contains { $0.notificationMode == .all }
    }
}

/// 切页上下文：聊天 Tab 提供分组信息与跟手回调，其它 Tab 为 nil。
struct V4SwipePagingFolders {
    let index: Int
    let count: Int
    /// 手势起点顶部需避开的高度（分组栏所在区域）。
    let excludedTopHeight: CGFloat
    /// 分组之间的跟手：拖动中回调分数位置（不带动画）。
    let onFollow: (CGFloat) -> Void
    /// 松手：回调要停靠的分组下标（可能等于起点 = 弹回），由接收方带动画吸附。
    let onSettle: (Int) -> Void
}

private struct V4TabSwipePagingModifier: ViewModifier {
    let isEnabled: Bool
    let folders: V4SwipePagingFolders?

    @Environment(\.v4ShellRootBar) private var rootBar
    @State private var pageWidth: CGFloat = 0
    /// 本页内容顶边的全局纵坐标：手势在全局坐标系里量（页被平移时本地坐标会跟着手指跑，位移被吃掉一半），
    /// 起点要换算回页内坐标才能判断是否落在分组栏上。
    @State private var contentMinY: CGFloat = 0
    @State private var phase = DragPhase.idle
    @State private var didEnd = false
    @GestureState private var touching = false

    /// 一次拖动的接手状态；起点所在分组与方向决定后整次不变。
    private enum DragPhase: Equatable {
        case idle
        /// 已出现位移但还没判定出水平意图。
        case undecided
        /// 分组分页器接手；`claimDX` 是接手瞬间的位移，之后的跟手位移从它起算，避免接手时跳一下。
        case pager(startIndex: Int, claimDX: CGFloat)
        /// 底部主 tab 接手（起点在边界分组且向外，或本页不是聊天页）。
        case tab(startIndex: Int, claimDX: CGFloat)
        /// 主 tab 跟手不可用（分栏布局）：沿用原有“松手后切底部 Tab”。
        case outer
        /// 竖向、被排除区域或两级都到头：不处理。
        case ignored
    }

    private var isClaimed: Bool {
        switch phase {
        case .pager, .tab: true
        default: false
        }
    }

    private var tabs: [AppTab] { AppTab.allCases }

    func body(content: Content) -> some View {
        if let rootBar {
            content
                // 接手后页面在手指下面跟着移动，行内按钮“手指没动”的判定失效、松手会误触发点击：
                // 接手那一刻起把内容置为不可用，取消正在进行的按压（手势挂在外层，不受影响）。
                .disabled(isClaimed)
                .background(
                    GeometryReader { geometry in
                        Color.clear
                            .onAppear { measure(geometry) }
                            .onChange(of: geometry.size.width) { _ in measure(geometry) }
                            .onChange(of: geometry.frame(in: .global).minY) { _ in measure(geometry) }
                    }
                )
                .simultaneousGesture(
                    DragGesture(minimumDistance: 24, coordinateSpace: .global)
                        .updating($touching) { _, state, _ in state = true }
                        .onChanged { value in changed(value, rootBar: rootBar) }
                        .onEnded { value in ended(value, rootBar: rootBar) }
                )
                .onChange(of: touching) { isTouching in
                    // 手势被系统取消（没走 onEnded）：延后一轮主循环再弹回起点，
                    // 避免 iOS 15 上 @GestureState 早于 onEnded 复位造成误弹回。
                    guard !isTouching else {
                        didEnd = false
                        return
                    }
                    DispatchQueue.main.async {
                        guard !didEnd, phase != .idle else { return }
                        switch phase {
                        case let .pager(startIndex, _): folders?.onSettle(startIndex)
                        case let .tab(startIndex, _): rootBar.settle?(startIndex)
                        default: break
                        }
                        phase = .idle
                    }
                }
                .onChange(of: isEnabled) { enabled in
                    guard !enabled, phase != .idle else { return }
                    switch phase {
                    case let .pager(startIndex, _): folders?.onSettle(startIndex)
                    case let .tab(startIndex, _): rootBar.settle?(startIndex)
                    default: break
                    }
                    phase = .idle
                }
        } else {
            content
        }
    }

    private func measure(_ geometry: GeometryProxy) {
        pageWidth = geometry.size.width
        contentMinY = geometry.frame(in: .global).minY
    }

    private func isExcluded(_ value: DragGesture.Value) -> Bool {
        if value.startLocation.x < V4SwipePaging.leadingEdgeExclusion { return true }
        if let folders, value.startLocation.y - contentMinY < folders.excludedTopHeight { return true }
        return false
    }

    private var tabIndex: Int? {
        rootBar.flatMap { tabs.firstIndex(of: $0.selection.wrappedValue) }
    }

    private func changed(_ value: DragGesture.Value, rootBar: V4ShellRootBar) {
        if phase == .idle {
            phase = (isEnabled && !rootBar.hidden && !isExcluded(value)) ? .undecided : .ignored
        }
        let dx = value.translation.width, dy = value.translation.height
        if phase == .undecided {
            let ax = abs(dx), ay = abs(dy)
            if ax >= V4SwipePaging.horizontalRatio * ay {
                phase = claim(dx: dx, rootBar: rootBar)
            } else if ay > ax {
                phase = .ignored
            }
        }
        switch phase {
        case let .pager(startIndex, claimDX):
            folders?.onFollow(V4FollowPaging.position(
                startIndex: startIndex, dx: dx - claimDX, pageWidth: pageWidth, count: folders?.count ?? 0
            ))
        case let .tab(startIndex, claimDX):
            if let follow = rootBar.follow {
                // 清掉未完成的非相邻跳转公式，避免拖动位置与 jump 偏移公式打架。
                if follow.jump != nil { follow.jump = nil }
                if !follow.isMoving { follow.beginMoving() }
                follow.position = V4FollowPaging.position(
                    startIndex: startIndex, dx: dx - claimDX, pageWidth: pageWidth, count: tabs.count
                )
            }
        default:
            break
        }
    }

    /// 按下时所在的分组 / 主 tab 与方向决定接手方（`V4FollowPaging.resolveTarget`），之后整次不变。
    private func claim(dx: CGFloat, rootBar: V4ShellRootBar) -> DragPhase {
        guard let tabIndex else { return .ignored }
        let target = V4FollowPaging.resolveTarget(
            innerIndex: folders?.index ?? 0, innerCount: folders?.count ?? 0,
            outerIndex: tabIndex, outerCount: tabs.count, dx: dx
        )
        switch target {
        case .inner:
            return .pager(startIndex: folders?.index ?? 0, claimDX: dx)
        case .outer:
            return rootBar.follow != nil && rootBar.settle != nil ? .tab(startIndex: tabIndex, claimDX: dx) : .outer
        case .none:
            return .ignored
        }
    }

    private func ended(_ value: DragGesture.Value, rootBar: V4ShellRootBar) {
        didEnd = true
        defer { phase = .idle }
        // 近似水平速度：预测终点与当前位移之差按 0.25s 折算。
        let velocityX = (value.predictedEndTranslation.width - value.translation.width) / 0.25
        switch phase {
        case let .pager(startIndex, claimDX):
            guard let folders else { return }
            let delta = V4FollowPaging.settleDelta(
                dx: value.translation.width - claimDX, velocityX: velocityX, pageWidth: pageWidth
            )
            folders.onSettle(min(max(startIndex + delta, 0), folders.count - 1))
            return
        case let .tab(startIndex, claimDX):
            let delta = V4FollowPaging.settleDelta(
                dx: value.translation.width - claimDX, velocityX: velocityX, pageWidth: pageWidth
            )
            rootBar.settle?(min(max(startIndex + delta, 0), tabs.count - 1))
            return
        default:
            break
        }
        // 非跟手：沿用原有判定（边界外滑切底部 Tab、其它 Tab 切页）。
        guard phase == .outer, !isExcluded(value), let tabIndex else { return }
        let action = V4SwipePaging.decide(
            dx: value.translation.width,
            dy: value.translation.height,
            velocityX: velocityX,
            folderIndex: folders?.index,
            folderCount: folders?.count ?? 0,
            tabIndex: tabIndex,
            tabCount: tabs.count,
            isEnabled: isEnabled && !rootBar.hidden
        )
        switch action {
        case let .tab(delta):
            withAnimation(V4Motion.standard) { rootBar.selection.wrappedValue = tabs[tabIndex + delta] }
        case .none, .folder:
            break
        }
    }
}

extension View {
    /// Tab 根页左右滑切页；只在外壳以 `.rootPages` 画底栏（真实应用）时生效。
    func v4TabSwipePaging(isEnabled: Bool = true, folders: V4SwipePagingFolders? = nil) -> some View {
        modifier(V4TabSwipePagingModifier(isEnabled: isEnabled, folders: folders))
    }
}
