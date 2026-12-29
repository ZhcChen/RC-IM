import RedCodeCore
import SwiftUI

// 移动端子页面进出过渡（011 FR-012 补充，参考 Telegram）的 iOS 实现。
//
// 各模块的子页面仍用 NavigationStack 原生 push（`redcodeNavigationDestination` / `NavigationLink`），
// 路由与业务逻辑不变；这里只接管每个 Tab 导航栈的 UINavigationController：
// - 转场：新页从右滑入、左缘细阴影，下层页左移约 1/3 屏宽并加约 20% 黑色遮罩；返回反向；约 0.3s 减速曲线。
//   系统“减少动态效果”开启时改为淡入淡出。布局全部来自 `V4PageTransition.layout`（纯逻辑，有单测）。
// - 全屏右滑返回：页面任意位置向右横滑即可跟手返回（替代只认左边缘、且隐藏系统导航栏后不可靠的系统手势），
//   松手按 `V4BackSwipe.shouldComplete` 完成或回弹。可横滑内容（横向滚动、滑杆、声明了横滑区域的视图）优先。
// - 导航控制器原来的代理（SwiftUI 内部用来同步导航状态）保留并转发，只额外提供转场动画。
//
// 底栏画在 Tab 根页里（`V4ShellBarPlacement.rootPages`），推入子页时随下层页一起左移、变暗。

public extension View {
    /// 在 Tab 导航栈的根页上调用一次：该导航栈的推入 / 返回改为 v4 过渡，并支持全屏右滑返回。
    @ViewBuilder
    func v4PageTransitions() -> some View {
        #if canImport(UIKit) && os(iOS)
        background(
            V4NavigationTransitionInstaller()
                .frame(width: 0, height: 0)
                .allowsHitTesting(false)
                .accessibilityHidden(true)
        )
        #else
        self
        #endif
    }

    /// 声明这块区域自己处理横滑（滑杆、分页内容、按住拖动的按钮等）：区域内起手的右滑不触发返回。
    /// `allowsBackSwipe` 为真时仍交给返回（例如分页内容已在第一页，右滑没有可切的上一页）。
    @ViewBuilder
    func v4ClaimsHorizontalSwipe(allowsBackSwipe: Bool = false) -> some View {
        #if canImport(UIKit) && os(iOS)
        background(
            V4HorizontalSwipeMarker(allowsBackSwipe: allowsBackSwipe)
                .allowsHitTesting(false)
                .accessibilityHidden(true)
        )
        #else
        self
        #endif
    }
}

#if canImport(UIKit) && os(iOS)
import UIKit

// MARK: - 安装

/// 零尺寸的子控制器：挂到根页的宿主控制器下面，找到所在的 UINavigationController 并装上过渡驱动。
private struct V4NavigationTransitionInstaller: UIViewControllerRepresentable {
    func makeUIViewController(context: Context) -> Controller { Controller() }

    func updateUIViewController(_ controller: Controller, context: Context) {
        controller.install()
    }

    final class Controller: UIViewController {
        override func loadView() {
            let view = UIView()
            view.isUserInteractionEnabled = false
            view.backgroundColor = .clear
            self.view = view
        }

        override func didMove(toParent parent: UIViewController?) {
            super.didMove(toParent: parent)
            install()
        }

        override func viewWillAppear(_ animated: Bool) {
            super.viewWillAppear(animated)
            install()
        }

        override func viewDidAppear(_ animated: Bool) {
            super.viewDidAppear(animated)
            install()
        }

        func install() {
            guard let navigation = resolveNavigationController() else { return }
            V4NavigationTransitionDriver.driver(for: navigation).attach()
        }

        private func resolveNavigationController() -> UINavigationController? {
            if let navigationController { return navigationController }
            var responder: UIResponder? = viewIfLoaded
            while let current = responder {
                if let navigation = current as? UINavigationController { return navigation }
                responder = current.next
            }
            return nil
        }
    }
}

// MARK: - 驱动：转场动画 + 全屏右滑

@MainActor
final class V4NavigationTransitionDriver: NSObject, UINavigationControllerDelegate, UIGestureRecognizerDelegate {
    private static let drivers = NSMapTable<UINavigationController, V4NavigationTransitionDriver>.weakToStrongObjects()

    static func driver(for navigation: UINavigationController) -> V4NavigationTransitionDriver {
        if let driver = drivers.object(forKey: navigation) { return driver }
        let driver = V4NavigationTransitionDriver(navigation: navigation)
        drivers.setObject(driver, forKey: navigation)
        return driver
    }

    /// 只有装了驱动的导航栈由 v4 提供转场；同一代理类的其它导航栈（弹出的表单里的导航等）返回 nil，走系统默认。
    static func existingDriver(for navigation: UINavigationController) -> V4NavigationTransitionDriver? {
        drivers.object(forKey: navigation)
    }

    private weak var navigation: UINavigationController?
    private let pan = UIPanGestureRecognizer()
    /// 右滑返回进行中的转场（手势开始时创建，转场结束时清空）。
    private var interactivePop: V4PageTransitionAnimator?
    /// 已补过方法并重设过的代理对象：UIKit 在设置代理时缓存它响应哪些可选方法，补方法后要对同一对象重设一次才生效。
    private weak var extendedDelegate: AnyObject?
    /// 退回系统过渡时保留原左边缘返回手势代理，保证隐藏系统导航栏后系统左边缘返回仍可用。
    private weak var originalPopGestureDelegate: UIGestureRecognizerDelegate?
    private var installedLegacyPopDelegate = false

    private init(navigation: UINavigationController) {
        self.navigation = navigation
        super.init()
        pan.delegate = self
        pan.maximumNumberOfTouches = 1
        pan.addTarget(self, action: #selector(handlePan(_:)))
    }

    /// 接上转场、装上全屏右滑手势。重复调用安全：SwiftUI 若换了代理对象，这里再接一次。
    ///
    /// 不能把代理换成驱动自己：实测换掉后 SwiftUI 的推入一律变成无动画（见 `V4NavigationHookStrategy`）。
    func attach() {
        guard let navigation else { return }
        guard let current = navigation.delegate else {
            navigation.delegate = self
            return applyGestures(on: navigation, custom: true)
        }
        if current === self { return applyGestures(on: navigation, custom: true) }
        let strategy = V4NavigationHookStrategy.resolve(
            hasDelegate: true,
            delegateProvidesAnimations: V4NavigationDelegateExtension.providesOwnAnimations(type(of: current))
        )
        guard strategy == .extendDelegate, V4NavigationDelegateExtension.extend(type(of: current)) else {
            return applyGestures(on: navigation, custom: false)
        }
        if extendedDelegate !== current {
            // 代理对象不变（SwiftUI 不受影响），只让 UIKit 重新读取它响应的可选方法。
            navigation.delegate = nil
            navigation.delegate = current
            extendedDelegate = current
        }
        applyGestures(on: navigation, custom: true)
    }

    private func applyGestures(on navigation: UINavigationController, custom: Bool) {
        if custom, pan.view !== navigation.view {
            navigation.view.addGestureRecognizer(pan)
        }
        pan.isEnabled = custom
        // 全屏右滑已覆盖左边缘起手的情况；系统手势不再参与，避免两套返回同时触发。
        // 退回系统过渡时（原代理自带转场）恢复系统返回手势，并补代理放行隐藏导航栏后的左边缘返回。
        if let popGesture = navigation.interactivePopGestureRecognizer {
            popGesture.isEnabled = !custom
            if custom {
                if installedLegacyPopDelegate {
                    popGesture.delegate = originalPopGestureDelegate
                    installedLegacyPopDelegate = false
                }
            } else if !installedLegacyPopDelegate {
                originalPopGestureDelegate = popGesture.delegate
                popGesture.delegate = self
                installedLegacyPopDelegate = true
            }
        }
        if #available(iOS 26.0, *) {
            navigation.interactiveContentPopGestureRecognizer?.isEnabled = !custom
        }
    }

    // MARK: 转场动画（驱动自己是代理时由 UIKit 直接调用；否则经补到原代理类上的方法转过来）

    func navigationController(
        _ navigationController: UINavigationController,
        animationControllerFor operation: UINavigationController.Operation,
        from fromVC: UIViewController,
        to toVC: UIViewController
    ) -> UIViewControllerAnimatedTransitioning? {
        switch operation {
        case .push:
            V4TabFollowModel.finishAllForPush()
            return V4PageTransitionAnimator(isPush: true, interactive: false, reduceMotion: UIAccessibility.isReduceMotionEnabled) { }
        case .pop:
            if let interactivePop { return interactivePop }
            _ = Self.dismissKeyboardIfNeeded(in: navigationController)
            return V4PageTransitionAnimator(isPush: false, interactive: false, reduceMotion: UIAccessibility.isReduceMotionEnabled) { }
        default:
            return nil
        }
    }

    func navigationController(
        _ navigationController: UINavigationController,
        interactionControllerFor animationController: UIViewControllerAnimatedTransitioning
    ) -> UIViewControllerInteractiveTransitioning? {
        guard let interactivePop, animationController === interactivePop else { return nil }
        return interactivePop
    }

    // MARK: 全屏右滑

    /// 滚动内容的拖动先等返回手势判定（见 `V4BackSwipe.scrollPanWaitsForBackSwipe`）。每次触摸重新询问。
    func gestureRecognizer(
        _ gestureRecognizer: UIGestureRecognizer,
        shouldBeRequiredToFailBy otherGestureRecognizer: UIGestureRecognizer
    ) -> Bool {
        guard
            gestureRecognizer === pan,
            let navigation,
            let scroll = otherGestureRecognizer.view as? UIScrollView,
            otherGestureRecognizer === scroll.panGestureRecognizer,
            scroll.isDescendant(of: navigation.view)
        else { return false }
        let legacySystemList: Bool
        if #available(iOS 17.0, *) {
            legacySystemList = false
        } else {
            legacySystemList = true
        }
        let isLeadingEdge = gestureRecognizer.location(in: navigation.view).x <= V4SwipePaging.leadingEdgeExclusion
        return V4BackSwipe.scrollPanWaitsForBackSwipe(
            scrollEnabled: scroll.isScrollEnabled,
            contentOverflowsHorizontally: scroll.v4ScrollsHorizontally,
            bouncesHorizontally: scroll.bounces && scroll.alwaysBounceHorizontal,
            canGoBack: navigation.viewControllers.count > 1,
            legacySystemList: legacySystemList,
            isLeadingEdge: isLeadingEdge
        )
    }

    func gestureRecognizerShouldBegin(_ gestureRecognizer: UIGestureRecognizer) -> Bool {
        guard let navigation else { return false }
        if gestureRecognizer === navigation.interactivePopGestureRecognizer {
            return navigation.viewControllers.count > 1 && navigation.transitionCoordinator == nil
        }
        guard gestureRecognizer === pan, let view = pan.view else { return false }
        attach()
        let location = pan.location(in: view)
        return V4BackSwipe.shouldBegin(
            location: location,
            bounds: view.bounds,
            translation: pan.translation(in: view),
            velocity: pan.velocity(in: view),
            stackDepth: navigation.viewControllers.count,
            isTransitioning: navigation.transitionCoordinator != nil || interactivePop != nil,
            claim: contentClaim(at: location, in: navigation)
        )
    }

    @objc private func handlePan(_ recognizer: UIPanGestureRecognizer) {
        guard let navigation, let view = recognizer.view else { return }
        let width = view.bounds.width
        let translationX = recognizer.translation(in: view).x
        switch recognizer.state {
        case .began:
            let kbActive = Self.dismissKeyboardIfNeeded(in: navigation)
            AppLog.info("nav", "interactive pop begin kb_active=\(kbActive)")
            let animator = V4PageTransitionAnimator(
                isPush: false,
                interactive: true,
                reduceMotion: UIAccessibility.isReduceMotionEnabled
            ) { [weak self] in
                self?.interactivePop = nil
            }
            interactivePop = animator
            navigation.popViewController(animated: true)
            if navigation.transitionCoordinator == nil {
                // 导航栈拒绝了返回（例如页面已在出栈中）：不留下悬空的交互转场。
                AppLog.warn("nav", "interactive pop rejected by nav stack")
                interactivePop = nil
            }
        case .changed:
            interactivePop?.update(progress: V4BackSwipe.progress(translationX: translationX, width: width))
        case .ended, .cancelled, .failed:
            guard let interactivePop else { return }
            let velocityX = recognizer.velocity(in: view).x
            let complete = recognizer.state == .ended
                && V4BackSwipe.shouldComplete(translationX: translationX, velocityX: velocityX, width: width)
            interactivePop.end(complete: complete, velocityX: velocityX)
        default:
            break
        }
    }

    /// 返回前主动注销第一响应者并收起键盘，避免自定义交互式 pop 移出持有输入会话的页面后
    /// 残留系统键盘窗口拦截底栏与列表触摸（iPhone 11 / iOS 27.2.1 实测根因）。
    static func dismissKeyboardIfNeeded(in navigation: UINavigationController) -> Bool {
        let hadFirstResponder = V4FirstResponderProbe.currentFirstResponder() != nil
        navigation.view.window?.endEditing(true)
        navigation.view.endEditing(true)
        if hadFirstResponder {
            UIApplication.shared.sendAction(#selector(UIResponder.resignFirstResponder), to: nil, from: nil, for: nil)
        }
        return hadFirstResponder
    }

    /// 触点下方的内容是否要自己处理横滑：先看声明的横滑区域，再沿命中视图向上找横向滚动视图与系统横滑控件。
    private func contentClaim(at location: CGPoint, in navigation: UINavigationController) -> V4BackSwipe.ContentClaim {
        guard let root = navigation.topViewController?.viewIfLoaded else { return .none }
        let regions = V4HorizontalSwipeMarkerView.live.allObjects.filter { marker in
            marker.window != nil
                && marker.window === navigation.view.window
                && !marker.isHiddenInHierarchy
                && marker.isDescendant(of: root)
                && marker.convert(marker.bounds, to: navigation.view).contains(location)
        }
        if !regions.isEmpty {
            return .region(allowsBackSwipe: regions.allSatisfy(\.allowsBackSwipe))
        }
        var current = navigation.view.hitTest(location, with: nil)
        while let view = current, view !== navigation.view {
            if view is UISlider || view is UISwitch { return .control }
            if let scroll = view as? UIScrollView, scroll.v4ScrollsHorizontally {
                let leadingEdge = -scroll.adjustedContentInset.left
                return .horizontalScroll(canScrollTowardLeading: scroll.contentOffset.x > leadingEdge + 1)
            }
            current = view.superview
        }
        return .none
    }
}

/// 在 SwiftUI 导航代理的类上补两个可选方法（iOS 27.2 上该类只实现 willShow / didShow）：
/// 转场动画与交互转场，按导航控制器找到驱动后转给它；没有驱动的导航栈返回 nil，走系统默认。
/// 类已自带其中任一方法时不补，调用方退回系统过渡。
@MainActor
enum V4NavigationDelegateExtension {
    private static let animationSelector = #selector(
        UINavigationControllerDelegate.navigationController(_:animationControllerFor:from:to:)
    )
    private static let interactionSelector = #selector(
        UINavigationControllerDelegate.navigationController(_:interactionControllerFor:)
    )
    private static var extended = Set<ObjectIdentifier>()

    /// 该类自己（不算本模块补上的方法）是否已提供转场动画。
    static func providesOwnAnimations(_ cls: AnyClass) -> Bool {
        if extended.contains(ObjectIdentifier(cls)) { return false }
        return class_getInstanceMethod(cls, animationSelector) != nil
            || class_getInstanceMethod(cls, interactionSelector) != nil
    }

    /// 补方法，成功（或之前已补过）返回 true。
    static func extend(_ cls: AnyClass) -> Bool {
        let key = ObjectIdentifier(cls)
        if extended.contains(key) { return true }
        guard !providesOwnAnimations(cls) else { return false }
        let animation: @convention(block) (
            AnyObject, UINavigationController, UINavigationController.Operation, UIViewController, UIViewController
        ) -> UIViewControllerAnimatedTransitioning? = { _, navigation, operation, from, to in
            MainActor.assumeIsolated {
                V4NavigationTransitionDriver.existingDriver(for: navigation)?
                    .navigationController(navigation, animationControllerFor: operation, from: from, to: to)
            }
        }
        let interaction: @convention(block) (
            AnyObject, UINavigationController, UIViewControllerAnimatedTransitioning
        ) -> UIViewControllerInteractiveTransitioning? = { _, navigation, animator in
            MainActor.assumeIsolated {
                V4NavigationTransitionDriver.existingDriver(for: navigation)?
                    .navigationController(navigation, interactionControllerFor: animator)
            }
        }
        let addedAnimation = class_addMethod(cls, animationSelector, imp_implementationWithBlock(animation), "@@:@q@@")
        let addedInteraction = class_addMethod(cls, interactionSelector, imp_implementationWithBlock(interaction), "@@:@@")
        guard addedAnimation, addedInteraction else { return false }
        extended.insert(key)
        return true
    }
}

/// 通过 `UIApplication.sendAction(..., to: nil)` 在 O(1) 时间内定位当前第一响应者。
@MainActor
private enum V4FirstResponderProbe {
    static weak var current: UIResponder?

    static func currentFirstResponder() -> UIResponder? {
        current = nil
        UIApplication.shared.sendAction(#selector(UIResponder.v4RecordFirstResponder), to: nil, from: nil, for: nil)
        let found = current
        current = nil
        return found
    }
}

private extension UIResponder {
    @objc func v4RecordFirstResponder() {
        MainActor.assumeIsolated {
            V4FirstResponderProbe.current = self
        }
    }
}

private extension UIScrollView {
    var v4ScrollsHorizontally: Bool {
        isScrollEnabled && contentSize.width + adjustedContentInset.left + adjustedContentInset.right > bounds.width + 1
    }
}

private extension UIView {
    var isHiddenInHierarchy: Bool {
        var current: UIView? = self
        while let view = current {
            if view.isHidden || view.alpha < 0.01 { return true }
            current = view.superview
        }
        return false
    }
}

// MARK: - 转场动画

@MainActor
final class V4PageTransitionAnimator: NSObject, UIViewControllerAnimatedTransitioning, UIViewControllerInteractiveTransitioning {
    private struct Scene {
        let context: UIViewControllerContextTransitioning
        let fromView: UIView
        let toView: UIView
        let fromBaseFrame: CGRect
        let toFinalFrame: CGRect
        let upper: UIView
        let lower: UIView
        let upperFinalFrame: CGRect
        let lowerFinalFrame: CGRect
        let dimming: UIView
        let shadow: V4EdgeShadowView
        let width: CGFloat
    }

    let isPush: Bool
    let interactive: Bool
    let reduceMotion: Bool
    private let onFinish: () -> Void
    private var scene: Scene?
    /// 当前进行中的属性动画器：交互式返回时在 `startInteractiveTransition` 里暂停并通过 `fractionComplete` 跟手，
    /// 保证下层页（SwiftUI `_UIHostingView`）的 model layer 从第 0 毫秒起就处于终态 `x = 0`，
    /// 彻底避免 iOS 15 把 `-width / 3` 的 `transform` / model-layer 偏移固化进命中测试树。
    private var activeAnimator: UIViewPropertyAnimator?
    /// 交互转场开始前收到的手指位置 / 松手结果（`startInteractiveTransition` 可能晚于手势回调）。
    private var pendingProgress: CGFloat?
    private var pendingEnd: (complete: Bool, velocityX: CGFloat)?
    private var currentProgress: CGFloat = 1
    private var settling = false

    init(isPush: Bool, interactive: Bool, reduceMotion: Bool, onFinish: @escaping () -> Void) {
        self.isPush = isPush
        self.interactive = interactive
        self.reduceMotion = reduceMotion
        self.onFinish = onFinish
    }

    var wantsInteractiveStart: Bool { interactive }

    func transitionDuration(using transitionContext: UIViewControllerContextTransitioning?) -> TimeInterval {
        V4PageTransition.duration(reduceMotion: reduceMotion)
    }

    func animateTransition(using transitionContext: UIViewControllerContextTransitioning) {
        guard transitionContext.isAnimated, let scene = prepare(transitionContext) else {
            prepareWithoutAnimation(transitionContext)
            return
        }
        let start: CGFloat = isPush ? 0 : 1
        let target: CGFloat = isPush ? 1 : 0
        currentProgress = start
        applyLayout(progress: start, in: scene)
        settleNonInteractive(to: target, duration: transitionDuration(using: transitionContext), velocityX: 0)
    }

    func startInteractiveTransition(_ transitionContext: UIViewControllerContextTransitioning) {
        guard let scene = prepare(transitionContext) else {
            prepareWithoutAnimation(transitionContext)
            return
        }
        let initialProgress = V4PageTransition.clamp(pendingProgress ?? 1)
        pendingProgress = nil
        // 先摆到起点（progress = 1），再立刻用线性可暂停属性动画将 model layer 同步推回终点（progress = 0）：
        // `pauseAnimation()` 会同步执行动画闭包，因此离开本函数进入主循环前，下层根页的 model-layer frame
        // 已经归位到 `lowerFinalFrame`（x = 0），跟手期间只拨动 CoreAnimation 的 presentation layer。
        applyLayout(progress: 1, in: scene)
        let fullDuration = max(transitionDuration(using: transitionContext), 0.01)
        let animator = UIViewPropertyAnimator(duration: fullDuration, curve: .linear) { [weak self] in
            guard let self, let scene = self.scene else { return }
            self.applyLayout(progress: 0, in: scene)
        }
        animator.pausesOnCompletion = false
        animator.addCompletion { [weak self] position in
            self?.finish(completed: position == .end)
        }
        activeAnimator = animator
        animator.pauseAnimation()
        currentProgress = initialProgress
        let fraction = V4BackSwipe.interactiveFraction(forProgress: initialProgress)
        animator.fractionComplete = fraction
        transitionContext.updateInteractiveTransition(fraction)
        guard let pendingEnd else { return }
        self.pendingEnd = nil
        // 松手早于交互转场开始（快速短甩）：不能在 startInteractiveTransition 里同步 finish / cancel——
        // 模拟器实测这样 UIKit 不登记取消（`transitionWasCancelled` 仍为假，导航栈卡住），
        // 完成时 SwiftUI 也收不到返回、`item` / `isPresented` 绑定停在旧值，再点同一入口推不进去。
        // 推到下一轮主循环，与正常跟手后松手走同一条路径。
        DispatchQueue.main.async { [weak self] in
            self?.end(complete: pendingEnd.complete, velocityX: pendingEnd.velocityX)
        }
    }

    /// 跟手：progress 为上层页露出程度（1 = 未返回，0 = 已移出）。
    func update(progress: CGFloat) {
        guard !settling else { return }
        let clamped = V4PageTransition.clamp(progress)
        guard let scene else {
            pendingProgress = clamped
            return
        }
        currentProgress = clamped
        let fraction = V4BackSwipe.interactiveFraction(forProgress: clamped)
        activeAnimator?.fractionComplete = fraction
        scene.context.updateInteractiveTransition(fraction)
    }

    /// 松手：完成返回或回弹。
    func end(complete: Bool, velocityX: CGFloat) {
        guard !settling else { return }
        guard let scene else {
            pendingEnd = (complete, velocityX)
            return
        }
        settling = true
        if complete {
            scene.context.finishInteractiveTransition()
        } else {
            scene.context.cancelInteractiveTransition()
        }
        let target: CGFloat = complete ? 0 : 1
        let remaining = abs(currentProgress - target)
        let settleDuration = V4BackSwipe.settleDuration(remainingFraction: remaining)
        guard let animator = activeAnimator else {
            settleNonInteractive(to: target, duration: settleDuration, velocityX: complete ? velocityX : 0)
            return
        }
        animator.isReversed = !complete
        let timing = makeTimingParameters(
            remaining: remaining,
            width: scene.width,
            velocityX: complete ? velocityX : 0
        )
        let fullDuration = max(transitionDuration(using: scene.context), 0.01)
        let factor = V4BackSwipe.continueDurationFactor(settleDuration: settleDuration, fullDuration: fullDuration)
        animator.continueAnimation(withTimingParameters: timing, durationFactor: factor)
    }

    // MARK: 内部

    private func prepare(_ context: UIViewControllerContextTransitioning) -> Scene? {
        let container = context.containerView
        guard
            let fromVC = context.viewController(forKey: .from),
            let toVC = context.viewController(forKey: .to),
            let fromView = context.view(forKey: .from) ?? fromVC.viewIfLoaded,
            let toView = context.view(forKey: .to) ?? toVC.view
        else { return nil }
        fromView.transform = .identity
        toView.transform = .identity
        let rawToFinal = context.finalFrame(for: toVC)
        let toFinalFrame = rawToFinal.isEmpty ? container.bounds : rawToFinal
        let rawFromInitial = context.initialFrame(for: fromVC)
        let fromBaseFrame = rawFromInitial.isEmpty
            ? (fromView.frame.isEmpty ? container.bounds : fromView.frame)
            : rawFromInitial
        toView.frame = toFinalFrame
        if isPush {
            container.addSubview(toView)
        } else {
            container.insertSubview(toView, belowSubview: fromView)
        }
        let upper = isPush ? toView : fromView
        let lower = isPush ? fromView : toView
        let upperFinalFrame = isPush ? toFinalFrame : fromBaseFrame
        let lowerFinalFrame = isPush ? fromBaseFrame : toFinalFrame
        let width = max(container.bounds.width, toFinalFrame.width, upperFinalFrame.width)
        let dimming = UIView(frame: lowerFinalFrame)
        dimming.backgroundColor = .black
        dimming.isUserInteractionEnabled = false
        dimming.alpha = 0
        container.insertSubview(dimming, aboveSubview: lower)
        let shadow = V4EdgeShadowView(frame: CGRect(
            x: upperFinalFrame.minX - V4PageTransition.shadowWidth,
            y: upperFinalFrame.minY,
            width: V4PageTransition.shadowWidth,
            height: upperFinalFrame.height
        ))
        container.insertSubview(shadow, belowSubview: upper)
        let scene = Scene(
            context: context,
            fromView: fromView,
            toView: toView,
            fromBaseFrame: fromBaseFrame,
            toFinalFrame: toFinalFrame,
            upper: upper,
            lower: lower,
            upperFinalFrame: upperFinalFrame,
            lowerFinalFrame: lowerFinalFrame,
            dimming: dimming,
            shadow: shadow,
            width: width
        )
        self.scene = scene
        return scene
    }

    /// 无动画（或视图缺失）时直接完成，不留下中间状态。
    private func prepareWithoutAnimation(_ context: UIViewControllerContextTransitioning) {
        if let toVC = context.viewController(forKey: .to), let toView = context.view(forKey: .to) ?? toVC.viewIfLoaded {
            toView.transform = .identity
            let rawFinal = context.finalFrame(for: toVC)
            toView.frame = rawFinal.isEmpty ? context.containerView.bounds : rawFinal
            context.containerView.addSubview(toView)
        }
        if interactive {
            context.finishInteractiveTransition()
        }
        context.completeTransition(true)
        onFinish()
    }

    /// 只通过 `frame` 与 `alpha` 表达过渡布局，绝不对 `UIHostingController.view` 写入 `CGAffineTransform`。
    private func applyLayout(progress: CGFloat, in scene: Scene) {
        let clamped = V4PageTransition.clamp(progress)
        let layout = V4PageTransition.layout(progress: clamped, width: scene.width, reduceMotion: reduceMotion)
        let upperFrame = scene.upperFinalFrame.offsetBy(dx: layout.upperOffset, dy: 0)
        let lowerFrame = scene.lowerFinalFrame.offsetBy(dx: layout.lowerOffset, dy: 0)
        scene.upper.frame = upperFrame
        scene.upper.alpha = layout.upperOpacity
        scene.lower.frame = lowerFrame
        scene.dimming.frame = lowerFrame
        scene.dimming.alpha = layout.dimming
        scene.shadow.frame = CGRect(
            x: upperFrame.minX - V4PageTransition.shadowWidth,
            y: upperFrame.minY,
            width: V4PageTransition.shadowWidth,
            height: upperFrame.height
        )
        scene.shadow.alpha = layout.shadow
    }

    private func makeTimingParameters(remaining: CGFloat, width: CGFloat, velocityX: CGFloat) -> UITimingCurveProvider {
        let distance = remaining * width
        if velocityX > 0, distance > 1 {
            // 甩动松手：从手指速度接上，临界阻尼不回弹。
            let relative = min(velocityX / distance, 30)
            return UISpringTimingParameters(dampingRatio: 1, initialVelocity: CGVector(dx: relative, dy: 0))
        }
        let points = V4PageTransition.decelerateControlPoints
        return UICubicTimingParameters(controlPoint1: points.0, controlPoint2: points.1)
    }

    private func settleNonInteractive(to target: CGFloat, duration: TimeInterval, velocityX: CGFloat) {
        guard let scene else { return }
        settling = true
        let remaining = abs(currentProgress - target)
        let timing = makeTimingParameters(remaining: remaining, width: scene.width, velocityX: velocityX)
        let animator = UIViewPropertyAnimator(duration: duration, timingParameters: timing)
        animator.addAnimations { [weak self] in
            guard let self, let scene = self.scene else { return }
            self.applyLayout(progress: target, in: scene)
        }
        animator.addCompletion { [weak self] _ in
            self?.finish(completed: target == (self?.isPush == true ? 1 : 0))
        }
        activeAnimator = animator
        animator.startAnimation()
    }

    private func finish(completed: Bool) {
        guard let scene else { return }
        activeAnimator = nil
        let finished = completed && !scene.context.transitionWasCancelled
        let visibleView = finished ? scene.toView : scene.fromView
        let expectedVisibleFrame = finished ? scene.toFinalFrame : scene.fromBaseFrame
        let rawVisX = Int(visibleView.frame.minX.rounded())
        scene.upper.transform = .identity
        scene.upper.frame = scene.upperFinalFrame
        scene.upper.alpha = 1
        scene.lower.transform = .identity
        scene.lower.frame = scene.lowerFinalFrame
        scene.dimming.removeFromSuperview()
        scene.shadow.removeFromSuperview()
        if !isPush && finished {
            // 兜底：若转场期间有控件重新获得焦点，在收尾前再次释放出栈页的第一响应者。
            scene.upper.endEditing(true)
            if V4FirstResponderProbe.currentFirstResponder() != nil {
                scene.lower.window?.endEditing(true)
                UIApplication.shared.sendAction(#selector(UIResponder.resignFirstResponder), to: nil, from: nil, for: nil)
            }
        }
        let hostWindow = scene.lower.window ?? scene.upper.window
        if !finished {
            scene.toView.removeFromSuperview()
        }
        self.scene = nil
        scene.context.completeTransition(finished)
        if visibleView.superview != nil {
            visibleView.transform = .identity
            if visibleView.frame != expectedVisibleFrame {
                visibleView.frame = expectedVisibleFrame
            }
            visibleView.setNeedsLayout()
            visibleView.layoutIfNeeded()
        }
        let frActive = V4FirstResponderProbe.currentFirstResponder() != nil
        let winUI = hostWindow?.isUserInteractionEnabled ?? false
        let keyWin = hostWindow?.isKeyWindow ?? false
        let visX = Int(visibleView.frame.minX.rounded())
        AppLog.info(
            "nav",
            "transition finish push=\(isPush) interactive=\(interactive) completed=\(completed) "
                + "cancelled=\(scene.context.transitionWasCancelled) finished=\(finished) "
                + "fr=\(frActive) win_ui=\(winUI) key_win=\(keyWin) vis_x=\(visX) raw_x=\(rawVisX)"
        )
        onFinish()
    }
}

/// 上层页左缘外侧的细阴影：从透明渐变到 `V4PageTransition.shadowOpacity` 的黑色。
final class V4EdgeShadowView: UIView {
    override class var layerClass: AnyClass { CAGradientLayer.self }

    override init(frame: CGRect) {
        super.init(frame: frame)
        isUserInteractionEnabled = false
        guard let gradient = layer as? CAGradientLayer else { return }
        gradient.colors = [
            UIColor.black.withAlphaComponent(0).cgColor,
            UIColor.black.withAlphaComponent(V4PageTransition.shadowOpacity).cgColor,
        ]
        gradient.startPoint = CGPoint(x: 0, y: 0.5)
        gradient.endPoint = CGPoint(x: 1, y: 0.5)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { nil }
}

// MARK: - 横滑区域声明

private struct V4HorizontalSwipeMarker: UIViewRepresentable {
    let allowsBackSwipe: Bool

    func makeUIView(context: Context) -> V4HorizontalSwipeMarkerView {
        let view = V4HorizontalSwipeMarkerView()
        view.allowsBackSwipe = allowsBackSwipe
        return view
    }

    func updateUIView(_ view: V4HorizontalSwipeMarkerView, context: Context) {
        view.allowsBackSwipe = allowsBackSwipe
    }
}

/// 不接收触摸的占位视图，只用来让导航驱动知道“这块区域的横滑归内容”。
final class V4HorizontalSwipeMarkerView: UIView {
    static let live = NSHashTable<V4HorizontalSwipeMarkerView>.weakObjects()

    var allowsBackSwipe = false

    override init(frame: CGRect) {
        super.init(frame: frame)
        isUserInteractionEnabled = false
        backgroundColor = .clear
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { nil }

    override func didMoveToWindow() {
        super.didMoveToWindow()
        if window != nil {
            Self.live.add(self)
        } else {
            Self.live.remove(self)
        }
    }
}
#endif
