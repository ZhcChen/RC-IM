import RedCodeCore
import SwiftUI

// 底部主 tab 左右滑跟手：四个 tab 页常驻，按分数位置整页平移；底栏胶囊按同一个位置插值。
// 位置、页宽放在一个类里，只有叶子视图（页偏移、底栏）观察它，拖动每一帧不会重算整个外壳。

/// 主 tab 跟手的共享状态。位置是分数下标：0 = 聊天，1.5 = 联系人与设置正中间。
@MainActor
final class V4TabFollowModel: ObservableObject {
    @Published var position: CGFloat
    @Published var pageWidth: CGFloat = 0
    /// 拖动中或吸附动画进行中：这段时间底栏由外壳在所有页之上画一份（页内的底栏会被页边界裁掉），页内底栏不画。
    @Published var isMoving = false
    /// 点底栏不相邻跳转时只让出发页与目标页做一屏滑动；吸附结束后清掉。拖动与相邻切换为 nil。
    @Published var jump: V4TabJump?
    private var settleToken = 0
    /// 外壳浮层底栏当前按下的触摸标识：手指仍按在浮层底栏上时延后 `isMoving = false`，
    /// 避免在 `touchBegan` 与 `touchUpInside` 之间销毁 `Button` 吞掉快速连点。
    private var activeOverlayTouches: Set<ObjectIdentifier> = []
    private var pendingSettleEnd = false
    /// 触摸抬起后等待 SwiftUI Button action 派发再交还页内底栏的缓冲时长。
    var settleDrainDelay: TimeInterval = 0.08
    /// 是否启用跟手（分栏布局下主 tab 页会溢出到右栏，关掉走瞬时切换）。
    var isEnabled = true

    private struct WeakModel {
        weak var value: V4TabFollowModel?
    }
    private static var liveModels: [WeakModel] = []

    init(position: CGFloat = 0) {
        self.position = position
        Self.liveModels.removeAll { $0.value == nil }
        Self.liveModels.append(WeakModel(value: self))
    }

    var hasActiveOverlayTouch: Bool { !activeOverlayTouches.isEmpty }

    /// 推入子页前立即把底栏交还根页，避免延迟收尾时浮层底栏盖在新推入页上。
    static func finishAllForPush() {
        liveModels.removeAll { $0.value == nil }
        for entry in liveModels {
            entry.value?.finishMovingForPush()
        }
    }

    func beginOverlayTouch(_ id: ObjectIdentifier) {
        activeOverlayTouches.insert(id)
    }

    func endOverlayTouch(_ id: ObjectIdentifier) {
        guard activeOverlayTouches.remove(id) != nil else { return }
        drainPendingSettleIfIdle()
    }

    func resetOverlayTouches() {
        guard !activeOverlayTouches.isEmpty else { return }
        activeOverlayTouches.removeAll()
        drainPendingSettleIfIdle()
    }

    private func drainPendingSettleIfIdle() {
        guard activeOverlayTouches.isEmpty, pendingSettleEnd else { return }
        pendingSettleEnd = false
        endMovingAfterSettle(delay: settleDrainDelay)
    }

    func finishMovingForPush() {
        guard isMoving || pendingSettleEnd else { return }
        settleToken += 1
        pendingSettleEnd = false
        activeOverlayTouches.removeAll()
        isMoving = false
        jump = nil
        AppLog.info("tab", "settle finished for push pos=\(position)")
    }

    /// 开始移动（不带动画切换底栏归属）。
    func beginMoving() {
        settleToken += 1
        pendingSettleEnd = false
        // 不能包 disablesAnimations 事务：同一轮更新里紧跟着的吸附动画会被它合并掉。底栏交接用 identity 过渡，本来就不会动画。
        isMoving = true
    }

    /// 吸附动画结束后（iOS 15 没有完成回调，略晚于动画时长）交还给页内底栏；期间又开始新的移动则作废。
    /// 若手指正按在外壳浮层底栏上，延后交接直到抬手后再留短暂缓冲让点击事件派发完。
    func endMovingAfterSettle(delay: TimeInterval = 0.4) {
        settleToken += 1
        let token = settleToken
        DispatchQueue.main.asyncAfter(deadline: .now() + delay) { [weak self] in
            guard let self, self.settleToken == token else { return }
            if self.hasActiveOverlayTouch {
                self.pendingSettleEnd = true
                AppLog.info("tab", "settle end deferred active_touches=\(self.activeOverlayTouches.count)")
                return
            }
            self.pendingSettleEnd = false
            self.isMoving = false
            self.jump = nil
            AppLog.info("tab", "settle end pos=\(self.position) moving=false")
        }
    }
}

private struct V4TabFollowModelKey: EnvironmentKey {
    static let defaultValue: V4TabFollowModel? = nil
}

private struct V4ShellPageTabKey: EnvironmentKey {
    static let defaultValue: AppTab? = nil
}

extension EnvironmentValues {
    var v4TabFollow: V4TabFollowModel? {
        get { self[V4TabFollowModelKey.self] }
        set { self[V4TabFollowModelKey.self] = newValue }
    }

    /// 当前根页属于哪个主 tab（外壳按页注入，底栏用它决定画不画、抵消页偏移）。
    var v4ShellPageTab: AppTab? {
        get { self[V4ShellPageTabKey.self] }
        set { self[V4ShellPageTabKey.self] = newValue }
    }
}

private struct V4TabFollowPageModifier: ViewModifier {
    let tab: AppTab
    let isSelected: Bool
    @Environment(\.v4TabFollow) private var model

    func body(content: Content) -> some View {
        let base = content.environment(\.v4ShellPageTab, tab)
        if let model {
            V4TabFollowPageHost(tab: tab, isSelected: isSelected, model: model) { base }
        } else {
            base.opacity(isSelected ? 1 : 0)
        }
    }
}

private struct V4TabFollowPageHost<Content: View>: View {
    let tab: AppTab
    let isSelected: Bool
    @ObservedObject var model: V4TabFollowModel
    @ViewBuilder let content: Content

    var body: some View {
        let index = AppTab.allCases.firstIndex(of: tab) ?? 0
        // 页宽还没量到（首帧）时所有页的偏移都是 0，只显示选中页；量到之后各页靠偏移留在屏幕外，
        // 不用透明度藏：透明度取的是动画终点值，会让离场页在点击切换时瞬间消失、露出空白。
        let visible = model.pageWidth > 0 || isSelected
        content
            .modifier(V4TabPageShift(index: index, position: model.position, pageWidth: model.pageWidth, jump: model.jump))
            .opacity(visible ? 1 : 0)
            .animation(nil, value: visible)
    }
}

/// 页平移：位置是可动画量，动画的每一帧只重算平移矩阵，不重算页内容；
/// 不相邻跳转时偏移由位置折算（只有出发页与目标页滑一屏），起点不依赖上一帧的偏移。
private struct V4TabPageShift: GeometryEffect {
    let index: Int
    var position: CGFloat
    let pageWidth: CGFloat
    let jump: V4TabJump?

    var animatableData: CGFloat {
        get { position }
        set { position = newValue }
    }

    func effectValue(size: CGSize) -> ProjectionTransform {
        let dx = V4FollowPaging.pageOffset(index: index, position: position, pageWidth: pageWidth, jump: jump)
        return ProjectionTransform(CGAffineTransform(translationX: dx, y: 0))
    }
}

public extension View {
    /// 主 tab 页的跟手平移与显隐（替代原来的选中才显示）。
    func v4TabFollowPage(_ tab: AppTab, isSelected: Bool) -> some View {
        modifier(V4TabFollowPageModifier(tab: tab, isSelected: isSelected))
    }
}

/// 根页里画的底栏：位置驱动胶囊；只有选中页的那一份底栏可见，并抵消所在页的平移，整条栏在屏幕上不动。
struct V4RootBarHost: View {
    let rootBar: V4ShellRootBar
    let barHidden: Bool
    @Environment(\.v4TabFollow) private var model
    @Environment(\.v4ShellPageTab) private var pageTab

    var body: some View {
        if let model {
            V4RootBarFollower(rootBar: rootBar, barHidden: barHidden, model: model, pageTab: pageTab)
        } else {
            bar(position: nil)
        }
    }

    private func bar(position: CGFloat?) -> some View {
        V4BottomBar(
            rootBar.items, selection: rootBar.selection,
            groupedBackdrop: rootBar.selection.wrappedValue.hasGroupedBackdrop,
            followPosition: position
        )
    }
}

private struct V4RootBarFollower: View {
    let rootBar: V4ShellRootBar
    let barHidden: Bool
    @ObservedObject var model: V4TabFollowModel
    let pageTab: AppTab?

    var body: some View {
        let isActive = !model.isMoving && (pageTab == nil || pageTab == rootBar.selection.wrappedValue)
        // 静止时每页自己画底栏（推入子页随页移动）；移动中改由外壳画一份，页内这份不画。
        // 新旧两份在屏幕上完全重合，用 identity 过渡瞬时交接，不做交叉淡入。
        ZStack {
            if isActive {
                V4FollowBar(rootBar: rootBar, model: model).transition(.identity)
            }
        }
    }
}

/// 位置驱动的底栏（胶囊插值、颜色渐变、遮罩底色随页混合）。
struct V4FollowBar: View {
    let rootBar: V4ShellRootBar
    @ObservedObject var model: V4TabFollowModel

    var body: some View {
        V4BottomBar(
            rootBar.items, selection: tapSelection,
            groupedBackdrop: rootBar.selection.wrappedValue.hasGroupedBackdrop,
            followPosition: model.position,
            groupedAmount: AppTab.allCases.enumerated().reduce(0) { sum, entry in
                sum + (entry.element.hasGroupedBackdrop
                    ? V4FollowPaging.activation(index: entry.offset, position: model.position) : 0)
            }
        )
    }
}

extension V4FollowBar {
    /// 点底栏项走和拖动松手同一个吸附入口（选中项与位置在同一个事务里动画），而不是先改选中项、等下一轮再起动画。
    fileprivate var tapSelection: Binding<AppTab> {
        Binding(
            get: { rootBar.selection.wrappedValue },
            set: { tab in
                if let settle = rootBar.settle, let index = AppTab.allCases.firstIndex(of: tab) {
                    settle(index)
                } else {
                    rootBar.selection.wrappedValue = tab
                }
            }
        )
    }
}

/// 外壳层的底栏：只在主 tab 拖动 / 吸附期间出现，盖在所有页之上，不会被页边界裁掉。
struct V4FollowBarOverlay: View {
    let rootBar: V4ShellRootBar
    @ObservedObject var model: V4TabFollowModel

    var body: some View {
        ZStack {
            if model.isMoving, !rootBar.hidden {
                VStack(spacing: 0) {
                    Spacer(minLength: 0)
                    V4FollowBar(rootBar: rootBar, model: model)
                        .background(V4FollowBarTouchGuard(model: model).allowsHitTesting(false))
                }
                .ignoresSafeArea(edges: .bottom)
                .transition(.identity)
            }
        }
    }
}

#if canImport(UIKit) && os(iOS)
import UIKit

/// 只读观察外壳浮层底栏上的按压状态（不拦截、不延迟触摸），防止动画收尾瞬间拆掉按钮吞掉点击。
private struct V4FollowBarTouchGuard: UIViewRepresentable {
    let model: V4TabFollowModel

    func makeUIView(context: Context) -> AnchorView {
        let view = AnchorView(model: model)
        view.isUserInteractionEnabled = false
        return view
    }

    func updateUIView(_ uiView: AnchorView, context: Context) {
        uiView.updateModel(model)
    }

    final class AnchorView: UIView {
        private weak var model: V4TabFollowModel?
        private var recognizer: Recognizer?

        init(model: V4TabFollowModel) {
            self.model = model
            super.init(frame: .zero)
        }

        @available(*, unavailable)
        required init?(coder: NSCoder) { nil }

        func updateModel(_ model: V4TabFollowModel) {
            self.model = model
            recognizer?.model = model
        }

        override func willMove(toWindow newWindow: UIWindow?) {
            super.willMove(toWindow: newWindow)
            if let recognizer, let old = recognizer.view {
                old.removeGestureRecognizer(recognizer)
            }
            recognizer = nil
            if newWindow == nil {
                model?.resetOverlayTouches()
                return
            }
            guard let newWindow, let model else { return }
            let guardRecognizer = Recognizer(anchor: self, model: model)
            newWindow.addGestureRecognizer(guardRecognizer)
            recognizer = guardRecognizer
        }
    }

    private final class Recognizer: UIGestureRecognizer {
        private weak var anchor: UIView?
        weak var model: V4TabFollowModel?
        private var trackedTouches: Set<ObjectIdentifier> = []

        init(anchor: UIView, model: V4TabFollowModel) {
            self.anchor = anchor
            self.model = model
            super.init(target: nil, action: nil)
            cancelsTouchesInView = false
            delaysTouchesBegan = false
            delaysTouchesEnded = false
        }

        override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent) {
            guard let window = view, let anchor, anchor.window === window, anchor.bounds.height > 0 else {
                state = .failed
                return
            }
            let frame = anchor.convert(anchor.bounds, to: window).insetBy(dx: -8, dy: -8)
            for touch in touches where frame.contains(touch.location(in: window)) {
                let id = ObjectIdentifier(touch)
                if trackedTouches.insert(id).inserted {
                    model?.beginOverlayTouch(id)
                }
            }
            if trackedTouches.isEmpty {
                state = .failed
            }
        }

        override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent) {
            release(touches)
        }

        override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent) {
            release(touches)
        }

        override func reset() {
            super.reset()
            guard !trackedTouches.isEmpty else { return }
            let leftover = trackedTouches
            trackedTouches.removeAll()
            for id in leftover {
                model?.endOverlayTouch(id)
            }
        }

        private func release(_ touches: Set<UITouch>) {
            for touch in touches {
                let id = ObjectIdentifier(touch)
                if trackedTouches.remove(id) != nil {
                    model?.endOverlayTouch(id)
                }
            }
            if trackedTouches.isEmpty {
                state = .failed
            }
        }
    }
}
#else
private struct V4FollowBarTouchGuard: View {
    let model: V4TabFollowModel
    var body: some View { Color.clear }
}
#endif
