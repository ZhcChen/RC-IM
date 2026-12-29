import CoreGraphics
import Foundation

// 移动端子页面进出过渡（011 FR-012 补充，参考 Telegram）的纯逻辑：过渡中间帧的布局、右滑返回的判定。
// 不含 UIKit，宿主单测直接覆盖（Tests/RedCodeFeaturesTests/V4PageTransitionTests.swift）；
// iOS 上由 `V4NavigationTransitions.swift` 的导航转场与全屏右滑手势使用，快照测试用同一套布局渲染中间帧。

/// 推入 / 返回过渡的布局。
///
/// `progress` 是上层页（新推入的页）露出的程度：0 = 上层页完全在屏幕右侧之外，1 = 上层页铺满。
/// 推入从 0 走到 1，返回从 1 走到 0；右滑返回跟手时按手指位置插值。
public enum V4PageTransition {
    /// 时长约 300ms。
    public static let duration: TimeInterval = 0.3
    /// 减少动态效果时的淡入淡出时长。
    public static let reducedMotionDuration: TimeInterval = 0.25
    /// 下层页左移量占屏宽的比例（约 1/3）。
    public static let parallax: CGFloat = 1.0 / 3.0
    /// 下层页遮罩的最大不透明度（约 20%）。
    public static let maxDimming: CGFloat = 0.2
    /// 上层页左缘阴影宽度。
    public static let shadowWidth: CGFloat = 10
    /// 阴影最深处的不透明度（细阴影，渐变到透明）。
    public static let shadowOpacity: CGFloat = 0.12
    /// 减速曲线（三次贝塞尔控制点）：起步快、收尾慢，接近 Telegram / 系统 push 的手感。
    public static let decelerateControlPoints: (CGPoint, CGPoint) = (CGPoint(x: 0.2, y: 0.9), CGPoint(x: 0.3, y: 1))

    public struct Layout: Equatable {
        /// 上层页水平位移（pt，向右为正）。
        public var upperOffset: CGFloat
        /// 上层页不透明度（减少动态效果时淡入淡出）。
        public var upperOpacity: CGFloat
        /// 下层页水平位移（pt，向左为负）。
        public var lowerOffset: CGFloat
        /// 盖在下层页上的黑色遮罩不透明度。
        public var dimming: CGFloat
        /// 上层页左缘阴影的显示程度（0…1，乘以 `shadowOpacity`）。阴影贴在上层页左缘外侧，随上层页露出程度线性变化：
        /// 推入时渐显、右滑返回时随页面移走渐隐；progress = 0 时上层页在屏幕外，阴影也不留在屏幕右缘。
        /// 线性取值与动画插值一致（属性动画按同一曲线同时插值位移与不透明度）。
        public var shadow: CGFloat
    }

    public static func clamp(_ progress: CGFloat) -> CGFloat {
        guard progress.isFinite else { return 0 }
        return min(max(progress, 0), 1)
    }

    public static func layout(progress: CGFloat, width: CGFloat, reduceMotion: Bool) -> Layout {
        let p = clamp(progress)
        let width = max(width, 0)
        if reduceMotion {
            // 减少动态效果：不位移、不加遮罩与阴影，上层页只做淡入淡出。
            return Layout(upperOffset: 0, upperOpacity: p, lowerOffset: 0, dimming: 0, shadow: 0)
        }
        return Layout(
            upperOffset: width * (1 - p),
            upperOpacity: 1,
            lowerOffset: -width * parallax * p,
            dimming: maxDimming * p,
            shadow: p
        )
    }

    public static func duration(reduceMotion: Bool) -> TimeInterval {
        reduceMotion ? reducedMotionDuration : duration
    }
}

/// 全屏右滑返回的判定：从页面任意位置起手（不限左边缘），方向锁定为向右的水平滑动；
/// 松手时超过约 1/3 屏宽或速度足够则完成返回，否则回弹。
public enum V4BackSwipe {
    /// 触点下方内容对横滑的占用情况（由 iOS 侧按命中视图查出来）。
    public enum ContentClaim: Equatable {
        /// 普通内容（列表、静态页），右滑交给返回。
        case none
        /// 可横向滚动的内容（分段胶囊条、表情分类条、横向列表等）。`canScrollTowardLeading` 为真表示内容还能往回滚，
        /// 右滑优先给内容；已在最左端时右滑交给返回。
        case horizontalScroll(canScrollTowardLeading: Bool)
        /// 声明了自己处理横滑的区域（滑杆、分页内容、按住录音等）；`allowsBackSwipe` 为假时右滑全部给内容。
        case region(allowsBackSwipe: Bool)
        /// 系统横滑控件（UISlider、UISwitch）。
        case control
    }

    /// 完成返回的位移阈值（占屏宽的比例）。
    public static let completionRatio: CGFloat = 1.0 / 3.0
    /// 向右甩动超过这个速度（pt/s）即完成返回，不看位移。
    public static let completionVelocity: CGFloat = 500
    /// 向左回拉超过这个速度（pt/s）即取消，不看位移。
    public static let cancelVelocity: CGFloat = 300
    /// 方向锁定：水平分量至少是竖直分量的这么多倍，才算横滑（约 ±40° 以内）。
    public static let horizontalDominance: CGFloat = 1.2

    /// 方向判定改看速度的下限（pt/s）：低于它时速度不可靠，回落到位移。
    public static let directionVelocityFloor: CGFloat = 40

    /// 判定方向用的向量。
    ///
    /// 识别器开始那一刻的位移只有几 pt，而且竖直分量在越过它自己的迟滞阈值前一直是 0
    /// （模拟器实测 33° 斜滑：位移 (2.0, 0.0)、速度 (126, 58)），只看位移会把斜滑当成纯水平。
    /// 速度反映手指实际方向，够大时按速度判；否则（刚起手、速度还没算出来）回落到位移。
    public static func directionVector(translation: CGPoint, velocity: CGPoint) -> CGPoint {
        if abs(velocity.x) + abs(velocity.y) >= directionVelocityFloor { return velocity }
        return translation
    }

    /// 手势能否开始。
    /// - Parameters:
    ///   - location: 起手点（页面坐标）。
    ///   - bounds: 页面范围；全屏任意位置都可起手。
    ///   - translation / velocity: 识别器判定时的位移与速度（方向见 `directionVector`）。
    ///   - stackDepth: 导航栈页数；只有子页（≥ 2）能返回。
    ///   - isTransitioning: 已有过渡进行中时不再开始。
    public static func shouldBegin(
        location: CGPoint,
        bounds: CGRect,
        translation: CGPoint,
        velocity: CGPoint,
        stackDepth: Int,
        isTransitioning: Bool,
        claim: ContentClaim
    ) -> Bool {
        guard stackDepth > 1, !isTransitioning, bounds.contains(location) else { return false }
        let vector = directionVector(translation: translation, velocity: velocity)
        guard vector.x > 0, vector.x >= abs(vector.y) * horizontalDominance else { return false }
        switch claim {
        case .none:
            return true
        case let .horizontalScroll(canScrollTowardLeading):
            return !canScrollTowardLeading
        case let .region(allowsBackSwipe):
            return allowsBackSwipe
        case .control:
            return false
        }
    }

    /// 滚动视图的拖动是否要先等全屏右滑判定失败。
    ///
    /// 两个拖动手势同时竞争时滚动视图先认出拖动，返回手势即使判定通过也开始不了：
    /// - 横向 ScrollView（SwiftUI 横向滚动内容不足一屏也会横向回弹）：已在最左端时右滑只回弹、不返回（模拟器实测）。
    /// - 竖向列表（子页里的消息列表、设置列表等）：右滑只要带一点竖直分量，列表的拖动与返回手势在同一次触摸事件里
    ///   一起达到识别条件，列表赢、页面不返回——真机手指几乎不可能完全水平，表现为“从中间右滑不灵敏”
    ///   （模拟器实测：38° 慢滑、33° 快滑判定通过却不返回；自动化的水平拖动测不出来）。
    /// 让滚动视图等返回手势先判定：能往回滚 / 左滑 / 竖滑时返回手势立即失败（与滚动同一迟滞阈值，不多等），内容照常滚动。
    /// 根页（`canGoBack` 为假）没有可返回的页，竖向列表不等待；iOS 15/16（`legacySystemList` 为真）
    /// 优先保障老系统 `UITableView` / 初代 `UICollectionView` 的竖向起滚，不让中间区域竖向列表等待返回手势失败；
    /// 但屏幕左边缘起手（`isLeadingEdge` 为真）仍优先让返回手势判定，避免连同系统左边缘返回也被竖向列表抢走。
    public static func scrollPanWaitsForBackSwipe(
        scrollEnabled: Bool,
        contentOverflowsHorizontally: Bool,
        bouncesHorizontally: Bool,
        canGoBack: Bool,
        legacySystemList: Bool = false,
        isLeadingEdge: Bool = false
    ) -> Bool {
        guard scrollEnabled, canGoBack else { return false }
        if contentOverflowsHorizontally || bouncesHorizontally || isLeadingEdge { return true }
        return !legacySystemList
    }

    /// 跟手过程中上层页的露出程度（`V4PageTransition.layout` 的 progress）：手指右移越多，上层页露出越少。
    public static func progress(translationX: CGFloat, width: CGFloat) -> CGFloat {
        guard width > 0 else { return 1 }
        return V4PageTransition.clamp(1 - translationX / width)
    }

    /// 松手后是否完成返回。
    public static func shouldComplete(translationX: CGFloat, velocityX: CGFloat, width: CGFloat) -> Bool {
        if velocityX >= completionVelocity { return true }
        if velocityX <= -cancelVelocity { return false }
        guard width > 0 else { return false }
        return translationX / width >= completionRatio
    }

    /// 松手后走完剩余距离的时长：按剩余比例缩放完整时长，最短 0.12s，避免收尾一闪而过或拖沓。
    public static func settleDuration(remainingFraction: CGFloat) -> TimeInterval {
        let fraction = Double(V4PageTransition.clamp(remainingFraction))
        return max(0.12, V4PageTransition.duration * fraction)
    }

    /// 交互式转场交由暂停的 `UIViewPropertyAnimator` 驱动时，把 `progress`（1 = 未返回，0 = 已返回）
    /// 折算为 `fractionComplete`，并钳制在 `(0, 1)` 开区间内：避免 0 / 1 边界在正向或反向
    /// `continueAnimation` 时触发老系统 CoreAnimation 跳变或提前结束。
    public static func interactiveFraction(forProgress progress: CGFloat) -> CGFloat {
        let raw = 1 - V4PageTransition.clamp(progress)
        return min(max(raw, 0.001), 0.999)
    }

    /// 交互式转场松手后传给 `continueAnimation(withTimingParameters:durationFactor:)` 的时长系数。
    public static func continueDurationFactor(settleDuration: TimeInterval, fullDuration: TimeInterval) -> CGFloat {
        guard settleDuration.isFinite, fullDuration.isFinite, fullDuration > 0 else { return 1 }
        return CGFloat(min(max(settleDuration / fullDuration, 0.15), 1.0))
    }
}

/// 怎样把 v4 转场接到 Tab 导航栈的 UINavigationController 上。
///
/// 模拟器（iOS 27.2）实测：把导航控制器的代理换成别的对象（哪怕把回调全部转发给原代理），
/// SwiftUI NavigationStack 之后的推入都改用 `animated: false`，新页直接出现、没有任何过渡。
/// 所以 SwiftUI 的代理对象必须保持原样，只在它的类上补“提供转场动画”的两个可选方法。
public enum V4NavigationHookStrategy: Equatable {
    /// 导航控制器没有代理（UIKit 自管）：驱动自己当代理。
    case becomeDelegate
    /// 保留原代理，在其类上补“转场动画 / 交互转场”两个方法，由驱动按导航控制器提供动画。
    case extendDelegate
    /// 原代理自己已经提供转场动画（以后的系统版本可能如此）：不接管，保留系统过渡与系统返回手势。
    case systemFallback

    public static func resolve(hasDelegate: Bool, delegateProvidesAnimations: Bool) -> V4NavigationHookStrategy {
        guard hasDelegate else { return .becomeDelegate }
        return delegateProvidesAnimations ? .systemFallback : .extendDelegate
    }
}
