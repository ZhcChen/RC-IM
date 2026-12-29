import SwiftUI
#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

// 跟手分页的可复用纯逻辑：聊天页顶部分组 tab 用它，后续底部主 tab 栏也复用同一套。
// 约定：位置（position）是“分数下标”，整数表示停在某一页，2.5 表示正好在第 2 页与第 3 页中间。
// 手指向左滑（dx < 0）= 位置增大 = 去下一页。

/// 一次拖动由谁接手。
public enum V4FollowPagingOwner: Equatable, Sendable {
    /// 本级分页器整次跟手。
    case pager
    /// 起点已在边界且方向向外：整次交给外层（现阶段是原有的“松手后切底部主 tab”）。
    case outer
}

/// 嵌套分页（聊天页：顶部分组 + 底部主 tab）里，一次拖动最终由哪一级跟手。
public enum V4FollowPagingTarget: Equatable, Sendable {
    /// 内层（分组）跟手。
    case inner
    /// 外层（主 tab）跟手。
    case outer
    /// 两级都到头了（例如第一个 tab 的第一个分组继续往右拉）：不跟手。
    case none
}

public enum V4FollowPaging {
    /// 松手吸附：拖过页宽这么多比例就进下一页。
    public static let settleFraction: CGFloat = 0.5
    /// 松手吸附：速度（pt/s）不低于此值视为甩一下。
    public static let flickVelocity: CGFloat = 800
    /// 甩一下也要有的最小位移（pt），防止误触。
    public static let flickMinDistance: CGFloat = 8

    /// 手指按下时所在页与方向决定接手方，同一次拖动中途不再改。
    /// - Parameters:
    ///   - startIndex: 按下时所在页。
    ///   - count: 页数。
    ///   - dx: 判定为水平意图时的位移（向左为负）。
    public static func owner(startIndex: Int, count: Int, dx: CGFloat) -> V4FollowPagingOwner {
        guard count > 0, dx != 0 else { return .outer }
        let target = startIndex + (dx < 0 ? 1 : -1)
        return (0 ..< count).contains(target) ? .pager : .outer
    }

    /// 两级嵌套的接手判定：按下那一刻内层页在边界且方向向外 → 交给外层；外层也到头 → 不跟手。
    /// 内层不存在（`innerCount == 0`，非聊天 tab）直接看外层。
    public static func resolveTarget(
        innerIndex: Int, innerCount: Int, outerIndex: Int, outerCount: Int, dx: CGFloat
    ) -> V4FollowPagingTarget {
        if innerCount > 0, owner(startIndex: innerIndex, count: innerCount, dx: dx) == .pager { return .inner }
        return owner(startIndex: outerIndex, count: outerCount, dx: dx) == .pager ? .outer : .none
    }

    /// 第 `index` 页相对当前视口的水平偏移：位置在该页时为 0，在它左边一页时为一个页宽。
    public static func pageOffset(index: Int, position: CGFloat, pageWidth: CGFloat) -> CGFloat {
        (CGFloat(index) - position) * pageWidth
    }

    /// 点底栏跳转时的页偏移：只有出发页与目标页参与，滑动距离固定一屏，中间页留在屏外。
    /// `position` 从 `jump.from` 走到 `jump.to`（线性），其间进度 t 由它折算；方向与跳转方向一致。
    /// 目标页从跳转方向那一侧滑入（t=0 时在一屏之外，t=1 时到 0），出发页往反方向滑出一屏。
    public static func pageOffset(
        index: Int, position: CGFloat, pageWidth: CGFloat, jump: V4TabJump?
    ) -> CGFloat {
        guard let jump, jump.from != jump.to else {
            return pageOffset(index: index, position: position, pageWidth: pageWidth)
        }
        let span = CGFloat(jump.to - jump.from)
        let t = min(max((position - CGFloat(jump.from)) / span, 0), 1)
        let direction: CGFloat = span > 0 ? 1 : -1
        if index == jump.from { return -direction * pageWidth * t }
        if index == jump.to { return direction * pageWidth * (1 - t) }
        // 其它页：以目标页为基准放在屏外（与目标页至少隔一个页宽，不会滑进可视区）。
        return CGFloat(index - jump.to) * pageWidth
    }

    /// 拖动中的分数位置，限制在 `0 ... count-1`。
    public static func position(startIndex: Int, dx: CGFloat, pageWidth: CGFloat, count: Int) -> CGFloat {
        guard pageWidth > 0, count > 0 else { return CGFloat(startIndex) }
        let raw = CGFloat(startIndex) - dx / pageWidth
        return min(max(raw, 0), CGFloat(count - 1))
    }

    /// 松手后相对起点页的页数增量：`+1` 下一页，`-1` 上一页，`0` 弹回。
    /// 过半，或速度足够快并且方向与已拖动方向一致，才翻页。
    public static func settleDelta(dx: CGFloat, velocityX: CGFloat, pageWidth: CGFloat) -> Int {
        guard pageWidth > 0 else { return 0 }
        if abs(velocityX) >= flickVelocity {
            // 甩的方向与已拖的方向相反：是往回收，弹回原页。
            if dx != 0, (dx < 0) != (velocityX < 0) { return 0 }
            guard abs(dx) >= flickMinDistance else { return 0 }
            return velocityX < 0 ? 1 : -1
        }
        guard abs(dx) / pageWidth >= settleFraction else { return 0 }
        return dx < 0 ? 1 : -1
    }

    /// 在各项的位置与宽度之间按分数位置线性插值（胶囊的 x 与宽度）。
    /// `frames` 为空返回 nil；位置越界按首尾夹紧。
    public static func interpolatedFrame(
        _ frames: [V4PageSlot], position: CGFloat
    ) -> (x: CGFloat, width: CGFloat)? {
        guard let first = frames.first, let last = frames.last else { return nil }
        let p = min(max(position, 0), CGFloat(frames.count - 1))
        if frames.count == 1 || p <= 0 { return (first.x, first.width) }
        if p >= CGFloat(frames.count - 1) { return (last.x, last.width) }
        let lower = Int(p.rounded(.down))
        let t = p - CGFloat(lower)
        let a = frames[lower], b = frames[lower + 1]
        return (a.x + (b.x - a.x) * t, a.width + (b.width - a.width) * t)
    }

    /// 第 `index` 项的“激活程度” 0...1：位置正好在该项为 1，离开一页及以上为 0，中间线性。
    public static func activation(index: Int, position: CGFloat) -> CGFloat {
        max(0, 1 - abs(position - CGFloat(index)))
    }
}

/// 点底栏不相邻跳转：只让出发页与目标页做一屏滑动。
public struct V4TabJump: Equatable, Sendable {
    public var from: Int
    public var to: Int
    public init(from: Int, to: Int) {
        self.from = from
        self.to = to
    }

    /// 相邻（或相同）不需要特殊处理，走原来的整页位置平移。
    public static func make(from: Int, to: Int) -> V4TabJump? {
        abs(to - from) > 1 ? V4TabJump(from: from, to: to) : nil
    }
}

/// 一项在容器坐标系里的横向位置与宽度。
public struct V4PageSlot: Equatable, Sendable {
    public var x: CGFloat
    public var width: CGFloat
    public init(x: CGFloat, width: CGFloat) {
        self.x = x
        self.width = width
    }
}

// MARK: - 颜色渐变

enum V4ColorMix {
    /// 在两种颜色之间按 `t`（0 = a，1 = b）做 sRGB 线性混合；取不到分量时退回 t < 0.5 ? a : b。
    static func mix(_ a: Color, _ b: Color, _ t: CGFloat) -> Color {
        let t = min(max(t, 0), 1)
        guard let ca = components(a), let cb = components(b) else { return t < 0.5 ? a : b }
        func lerp(_ x: CGFloat, _ y: CGFloat) -> Double { Double(x + (y - x) * t) }
        return Color(
            .sRGB,
            red: lerp(ca.r, cb.r), green: lerp(ca.g, cb.g), blue: lerp(ca.b, cb.b),
            opacity: lerp(ca.a, cb.a)
        )
    }

    private static func components(_ color: Color) -> (r: CGFloat, g: CGFloat, b: CGFloat, a: CGFloat)? {
        var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, a: CGFloat = 0
        #if canImport(UIKit)
        guard UIColor(color).getRed(&r, green: &g, blue: &b, alpha: &a) else { return nil }
        #elseif canImport(AppKit)
        guard let rgb = NSColor(color).usingColorSpace(.sRGB) else { return nil }
        rgb.getRed(&r, green: &g, blue: &b, alpha: &a)
        #else
        return nil
        #endif
        return (r, g, b, a)
    }
}
