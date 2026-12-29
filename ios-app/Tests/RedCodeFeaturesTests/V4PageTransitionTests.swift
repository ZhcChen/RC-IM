import ImageIO
import SwiftUI
import UniformTypeIdentifiers
import XCTest
@testable import RedCodeFeatures

/// 移动端子页面进出过渡（011 FR-012 补充，参考 Telegram）。
///
/// - 纯逻辑：过渡布局（位移、遮罩、阴影、减少动态效果）与全屏右滑返回判定（起点区域、方向锁定、阈值 / 速度、
///   与可横滑内容的仲裁）。iOS 上的转场动画与手势（`V4NavigationTransitions.swift`）直接使用这两组函数。
/// - 中间帧快照（不启动 Simulator）：用同一套布局把“Tab 根页（含底栏）→ 子页”的过渡按进度 0 / 0.3 / 0.6 / 1
///   摆出来渲染成 PNG，检查下层页位移、遮罩、上层页左缘阴影与底栏随下层页移走。
///   `V4_TRANSITION_SNAPSHOT_DIR=<目录>` 时输出 `ios-transition-<场景>.png`，否则写临时目录。
@MainActor
final class V4PageTransitionTests: XCTestCase {
    static let width: CGFloat = 390

    override func setUp() async throws {
        RedCodeL10n.override = nil
    }

    // MARK: 布局

    func testLayoutEndpointsAndInterpolation() {
        let start = V4PageTransition.layout(progress: 0, width: Self.width, reduceMotion: false)
        XCTAssertEqual(start.upperOffset, 390)
        XCTAssertEqual(start.lowerOffset, 0)
        XCTAssertEqual(start.dimming, 0)
        XCTAssertEqual(start.upperOpacity, 1)

        let end = V4PageTransition.layout(progress: 1, width: Self.width, reduceMotion: false)
        XCTAssertEqual(end.upperOffset, 0)
        XCTAssertEqual(end.lowerOffset, -130, accuracy: 0.001, "下层页左移约 1/3 屏宽")
        XCTAssertEqual(end.dimming, 0.2, accuracy: 0.0001, "下层页遮罩约 20%")

        let mid = V4PageTransition.layout(progress: 0.3, width: Self.width, reduceMotion: false)
        XCTAssertEqual(mid.upperOffset, 273, accuracy: 0.001)
        XCTAssertEqual(mid.lowerOffset, -39, accuracy: 0.001)
        XCTAssertEqual(mid.dimming, 0.06, accuracy: 0.0001)
        XCTAssertEqual(mid.shadow, 0.3, accuracy: 0.0001, "阴影随上层页露出渐显")
        XCTAssertEqual(start.shadow, 0, "上层页还在屏幕外时不在右缘留阴影")
        XCTAssertEqual(end.shadow, 1)
    }

    func testLayoutClampsOutOfRangeProgress() {
        XCTAssertEqual(
            V4PageTransition.layout(progress: -0.5, width: Self.width, reduceMotion: false),
            V4PageTransition.layout(progress: 0, width: Self.width, reduceMotion: false)
        )
        XCTAssertEqual(
            V4PageTransition.layout(progress: 1.7, width: Self.width, reduceMotion: false),
            V4PageTransition.layout(progress: 1, width: Self.width, reduceMotion: false)
        )
        XCTAssertEqual(V4PageTransition.clamp(.nan), 0)
    }

    func testReduceMotionFadesWithoutMovement() {
        for progress in [0, 0.3, 0.6, 1] as [CGFloat] {
            let layout = V4PageTransition.layout(progress: progress, width: Self.width, reduceMotion: true)
            XCTAssertEqual(layout.upperOffset, 0)
            XCTAssertEqual(layout.lowerOffset, 0)
            XCTAssertEqual(layout.dimming, 0)
            XCTAssertEqual(layout.shadow, 0)
            XCTAssertEqual(layout.upperOpacity, progress, accuracy: 0.0001)
        }
        XCTAssertEqual(V4PageTransition.duration(reduceMotion: false), 0.3)
        XCTAssertLessThan(V4PageTransition.duration(reduceMotion: true), V4PageTransition.duration(reduceMotion: false))
    }

    // MARK: 右滑返回：能否开始

    private let bounds = CGRect(x: 0, y: 0, width: 390, height: 844)

    private func begins(
        at location: CGPoint = CGPoint(x: 200, y: 400),
        translation: CGPoint = CGPoint(x: 12, y: 2),
        velocity: CGPoint = .zero,
        depth: Int = 2,
        transitioning: Bool = false,
        claim: V4BackSwipe.ContentClaim = .none
    ) -> Bool {
        V4BackSwipe.shouldBegin(
            location: location,
            bounds: bounds,
            translation: translation,
            velocity: velocity,
            stackDepth: depth,
            isTransitioning: transitioning,
            claim: claim
        )
    }

    func testStartsAnywhereOnScreenNotOnlyLeftEdge() {
        XCTAssertTrue(begins(at: CGPoint(x: 4, y: 400)), "左边缘")
        XCTAssertTrue(begins(at: CGPoint(x: 195, y: 420)), "屏幕中间")
        XCTAssertTrue(begins(at: CGPoint(x: 380, y: 800)), "右下角")
        XCTAssertFalse(begins(at: CGPoint(x: -10, y: 400)), "页面之外")
    }

    func testOnlySubpagesAndNoOverlappingTransition() {
        XCTAssertFalse(begins(depth: 1), "根页没有可返回的页")
        XCTAssertTrue(begins(depth: 3))
        XCTAssertFalse(begins(transitioning: true), "推入 / 返回动画进行中")
    }

    func testDirectionLockRightwardHorizontalOnly() {
        XCTAssertFalse(begins(translation: CGPoint(x: -12, y: 0)), "左滑（聊天页消息左滑回复）不触发返回")
        XCTAssertFalse(begins(translation: CGPoint(x: 4, y: 14)), "竖直为主是滚动")
        XCTAssertFalse(begins(translation: CGPoint(x: 10, y: 10)), "45° 斜向不锁定为横滑")
        XCTAssertTrue(begins(translation: CGPoint(x: 12, y: 9)), "约 37° 仍算横滑")
        // 识别器刚开始、位移还为 0 时按速度判断方向。
        XCTAssertTrue(begins(translation: .zero, velocity: CGPoint(x: 300, y: 20)))
        XCTAssertFalse(begins(translation: .zero, velocity: CGPoint(x: -300, y: 20)))
        XCTAssertFalse(begins(translation: .zero, velocity: .zero))
    }

    func testHorizontallyScrollableContentHasPriority() {
        // 分段胶囊条 / 表情分类条 / 横向列表还能往回滚：右滑给内容。
        XCTAssertFalse(begins(claim: .horizontalScroll(canScrollTowardLeading: true)))
        // 已在最左端：右滑没有内容可滚，交给返回。
        XCTAssertTrue(begins(claim: .horizontalScroll(canScrollTowardLeading: false)))
        // 滑杆、按住录音、字母索引等声明了横滑区域：右滑给内容。
        XCTAssertFalse(begins(claim: .region(allowsBackSwipe: false)))
        // 分页内容已在第一页：允许返回。
        XCTAssertTrue(begins(claim: .region(allowsBackSwipe: true)))
        XCTAssertFalse(begins(claim: .control), "系统滑杆 / 开关")
    }

    // MARK: 右滑返回：跟手与松手

    func testProgressFollowsFinger() {
        XCTAssertEqual(V4BackSwipe.progress(translationX: 0, width: 390), 1)
        XCTAssertEqual(V4BackSwipe.progress(translationX: 130, width: 390), 2.0 / 3.0, accuracy: 0.0001)
        XCTAssertEqual(V4BackSwipe.progress(translationX: 390, width: 390), 0)
        XCTAssertEqual(V4BackSwipe.progress(translationX: -40, width: 390), 1, "往左拉不越过起点")
        XCTAssertEqual(V4BackSwipe.progress(translationX: 900, width: 390), 0)
        XCTAssertEqual(V4BackSwipe.progress(translationX: 50, width: 0), 1)
    }

    func testCompletionThresholdAndVelocity() {
        // 位移约 1/3 屏宽为界。
        XCTAssertFalse(V4BackSwipe.shouldComplete(translationX: 120, velocityX: 0, width: 390), "未过 1/3 回弹")
        XCTAssertTrue(V4BackSwipe.shouldComplete(translationX: 131, velocityX: 0, width: 390), "过 1/3 完成")
        // 速度足够时位移很小也完成。
        XCTAssertTrue(V4BackSwipe.shouldComplete(translationX: 30, velocityX: 800, width: 390))
        // 过了阈值但往回甩：取消。
        XCTAssertFalse(V4BackSwipe.shouldComplete(translationX: 260, velocityX: -400, width: 390))
        // 过了阈值、轻微回拉（未到取消速度）：仍按位移完成。
        XCTAssertTrue(V4BackSwipe.shouldComplete(translationX: 260, velocityX: -100, width: 390))
        XCTAssertFalse(V4BackSwipe.shouldComplete(translationX: 100, velocityX: 0, width: 0))
    }

    func testSettleDurationScalesWithRemainingDistance() {
        XCTAssertEqual(V4BackSwipe.settleDuration(remainingFraction: 1), 0.3, accuracy: 0.0001)
        XCTAssertEqual(V4BackSwipe.settleDuration(remainingFraction: 0.5), 0.15, accuracy: 0.0001)
        XCTAssertEqual(V4BackSwipe.settleDuration(remainingFraction: 0.05), 0.12, accuracy: 0.0001, "最短 0.12s")
    }

    func testInteractiveFractionStaysStrictlyInsideOpenUnitInterval() {
        XCTAssertEqual(V4BackSwipe.interactiveFraction(forProgress: 1), 0.001, accuracy: 0.00001, "起手避免 0 边界")
        XCTAssertEqual(V4BackSwipe.interactiveFraction(forProgress: 1.5), 0.001, accuracy: 0.00001)
        XCTAssertEqual(V4BackSwipe.interactiveFraction(forProgress: 0.5), 0.5, accuracy: 0.00001)
        XCTAssertEqual(V4BackSwipe.interactiveFraction(forProgress: 0), 0.999, accuracy: 0.00001, "滑到底避免 1 边界")
        XCTAssertEqual(V4BackSwipe.interactiveFraction(forProgress: -0.2), 0.999, accuracy: 0.00001)
        XCTAssertEqual(V4BackSwipe.interactiveFraction(forProgress: .nan), 0.999, accuracy: 0.00001)
    }

    func testContinueDurationFactorBounds() {
        XCTAssertEqual(V4BackSwipe.continueDurationFactor(settleDuration: 0.12, fullDuration: 0.3), 0.4, accuracy: 0.0001)
        XCTAssertEqual(V4BackSwipe.continueDurationFactor(settleDuration: 0.3, fullDuration: 0.3), 1.0, accuracy: 0.0001)
        XCTAssertEqual(V4BackSwipe.continueDurationFactor(settleDuration: 0.01, fullDuration: 0.3), 0.15, accuracy: 0.0001, "下限 0.15")
        XCTAssertEqual(V4BackSwipe.continueDurationFactor(settleDuration: 0.6, fullDuration: 0.3), 1.0, accuracy: 0.0001, "上限 1.0")
        XCTAssertEqual(V4BackSwipe.continueDurationFactor(settleDuration: 0.2, fullDuration: 0), 1.0, accuracy: 0.0001)
        XCTAssertEqual(V4BackSwipe.continueDurationFactor(settleDuration: .nan, fullDuration: 0.3), 1.0, accuracy: 0.0001)
    }

    /// 横向滚动内容（含内容不足一屏但横向回弹的 SwiftUI 横向 ScrollView）只在子页先等返回手势判定；根页与禁用滚动均不等待。
    func testHorizontalScrollPanWaitsForBackSwipe() {
        XCTAssertTrue(V4BackSwipe.scrollPanWaitsForBackSwipe(scrollEnabled: true, contentOverflowsHorizontally: true, bouncesHorizontally: false, canGoBack: true))
        XCTAssertTrue(V4BackSwipe.scrollPanWaitsForBackSwipe(scrollEnabled: true, contentOverflowsHorizontally: false, bouncesHorizontally: true, canGoBack: true),
                      "子页里内容不足一屏的横向 ScrollView 仍会横向回弹，在最左端吞掉右滑")
        XCTAssertFalse(V4BackSwipe.scrollPanWaitsForBackSwipe(scrollEnabled: true, contentOverflowsHorizontally: true, bouncesHorizontally: true, canGoBack: false),
                       "根页没有可返回的上一页，横向滚动条不等待全屏右滑")
        XCTAssertFalse(V4BackSwipe.scrollPanWaitsForBackSwipe(scrollEnabled: false, contentOverflowsHorizontally: true, bouncesHorizontally: true, canGoBack: true))
    }

    /// 子页里的竖向列表也等返回手势先判定（否则带一点竖直分量的右滑被列表拖动抢走）；根页没有可返回的页，不等待。
    func testVerticalListWaitsForBackSwipeOnSubpagesOnly() {
        XCTAssertTrue(V4BackSwipe.scrollPanWaitsForBackSwipe(scrollEnabled: true, contentOverflowsHorizontally: false, bouncesHorizontally: false, canGoBack: true),
                      "会话页消息列表")
        XCTAssertFalse(V4BackSwipe.scrollPanWaitsForBackSwipe(scrollEnabled: true, contentOverflowsHorizontally: false, bouncesHorizontally: false, canGoBack: false),
                       "Tab 根页的列表不等待，竖向滚动不受影响")
        XCTAssertFalse(V4BackSwipe.scrollPanWaitsForBackSwipe(scrollEnabled: true, contentOverflowsHorizontally: false, bouncesHorizontally: false, canGoBack: true, legacySystemList: true),
                       "iOS 15/16 老系统竖向列表中间区域优先起滚，不等待右滑返回先失败")
        XCTAssertTrue(V4BackSwipe.scrollPanWaitsForBackSwipe(scrollEnabled: true, contentOverflowsHorizontally: false, bouncesHorizontally: false, canGoBack: true, legacySystemList: true, isLeadingEdge: true),
                      "iOS 15/16 左边缘起手仍优先放行返回手势，避免竖向列表吞掉左边缘返回")
        XCTAssertTrue(V4BackSwipe.scrollPanWaitsForBackSwipe(scrollEnabled: true, contentOverflowsHorizontally: true, bouncesHorizontally: false, canGoBack: true, legacySystemList: true),
                      "老系统横向滚动条仍等待右滑返回")
    }

    func testScrollInteractionTapGuard() {
        XCTAssertTrue(V4ScrollInteractionPolicy.shouldSuppressTap(isDragging: true, isDecelerating: false, now: 10, suppressTapUntil: 0, lastScrollEndTime: 0))
        XCTAssertTrue(V4ScrollInteractionPolicy.shouldSuppressTap(isDragging: false, isDecelerating: true, now: 10, suppressTapUntil: 0, lastScrollEndTime: 0))
        XCTAssertTrue(V4ScrollInteractionPolicy.shouldSuppressTap(isDragging: false, isDecelerating: false, now: 10, suppressTapUntil: 10.2, lastScrollEndTime: 0), "长按弹出菜单保护窗")
        XCTAssertTrue(V4ScrollInteractionPolicy.shouldSuppressTap(isDragging: false, isDecelerating: false, now: 10.04, suppressTapUntil: 0, lastScrollEndTime: 10.0), "滚动刚结束 40ms")
        XCTAssertFalse(V4ScrollInteractionPolicy.shouldSuppressTap(isDragging: false, isDecelerating: false, now: 10.09, suppressTapUntil: 0, lastScrollEndTime: 10.0), "停稳超过 80ms 可正常点按")
        XCTAssertFalse(V4ScrollInteractionPolicy.shouldSuppressTap(isDragging: false, isDecelerating: false, now: 10, suppressTapUntil: 0, lastScrollEndTime: 0))

        // 停稳很久后的点击检测（allowRecordingScrollEnd == false）不得把当前点击时刻写入 lastScrollEndTime，避免吞掉首次点击。
        let tapCheck = V4ScrollInteractionPolicy.nextScrollState(
            wasScrolling: true,
            nowScrolling: false,
            now: 50.0,
            lastScrollEndTime: 10.0,
            allowRecordingScrollEnd: false
        )
        XCTAssertFalse(tapCheck.wasScrolling)
        XCTAssertEqual(tapCheck.lastScrollEndTime, 10.0)
        XCTAssertFalse(V4ScrollInteractionPolicy.shouldSuppressTap(isDragging: false, isDecelerating: false, now: 50.0, suppressTapUntil: 0, lastScrollEndTime: tapCheck.lastScrollEndTime))

        // 真正的滚动停止检测（allowRecordingScrollEnd == true）会写入冷却起点。
        let scrollEnd = V4ScrollInteractionPolicy.nextScrollState(
            wasScrolling: true,
            nowScrolling: false,
            now: 50.0,
            lastScrollEndTime: 10.0,
            allowRecordingScrollEnd: true
        )
        XCTAssertFalse(scrollEnd.wasScrolling)
        XCTAssertEqual(scrollEnd.lastScrollEndTime, 50.0)
        XCTAssertTrue(V4ScrollInteractionPolicy.shouldSuppressTap(isDragging: false, isDecelerating: false, now: 50.04, suppressTapUntil: 0, lastScrollEndTime: scrollEnd.lastScrollEndTime))
    }

    /// 方向按速度判：识别器开始时位移的竖直分量常为 0（竖直方向还没过迟滞阈值），只看位移会把斜滑当成水平。
    func testDirectionUsesVelocityWhenAvailable() {
        // 模拟器实测数据：33° 斜滑。
        XCTAssertTrue(begins(translation: CGPoint(x: 2, y: 0), velocity: CGPoint(x: 126, y: 58)), "33° 仍算横滑")
        XCTAssertTrue(begins(translation: CGPoint(x: 6.5, y: 2.5), velocity: CGPoint(x: 117, y: 89)), "约 37° 仍算横滑")
        // 位移看着是水平，手指实际在斜着 / 竖着走：交给列表滚动。
        XCTAssertFalse(begins(translation: CGPoint(x: 5, y: 4), velocity: CGPoint(x: 306, y: 300)), "约 44° 不算横滑")
        XCTAssertFalse(begins(translation: CGPoint(x: 3, y: 0), velocity: CGPoint(x: 80, y: -400)), "向上甩动是滚动")
        XCTAssertFalse(begins(translation: CGPoint(x: 3, y: 0), velocity: CGPoint(x: -200, y: 10)), "速度向左不返回")
        // 速度太小不可靠：回落到位移。
        XCTAssertTrue(begins(translation: CGPoint(x: 12, y: 2), velocity: CGPoint(x: 5, y: 20)))
        XCTAssertEqual(V4BackSwipe.directionVector(translation: CGPoint(x: 12, y: 2), velocity: CGPoint(x: 5, y: 20)), CGPoint(x: 12, y: 2))
        XCTAssertEqual(V4BackSwipe.directionVector(translation: CGPoint(x: 2, y: 0), velocity: CGPoint(x: 126, y: 58)), CGPoint(x: 126, y: 58))
    }

    // MARK: 接入导航控制器的方式

    /// 有 SwiftUI 代理时保留原代理对象、只补转场方法（换掉代理会让 SwiftUI 推入变成无动画）；
    /// 没有代理时驱动自己当代理；原代理已自带转场时退回系统过渡。
    func testNavigationHookKeepsExistingDelegate() {
        XCTAssertEqual(V4NavigationHookStrategy.resolve(hasDelegate: true, delegateProvidesAnimations: false), .extendDelegate)
        XCTAssertEqual(V4NavigationHookStrategy.resolve(hasDelegate: false, delegateProvidesAnimations: false), .becomeDelegate)
        XCTAssertEqual(V4NavigationHookStrategy.resolve(hasDelegate: true, delegateProvidesAnimations: true), .systemFallback)
    }

    // MARK: 底栏画在根页里

    /// `.rootPages`：底栏由 Tab 根页画，所以只在根页出现；子页（不调用 `v4ShellRootClearance`）没有底栏。
    func testRootPagesPlacementDrawsBarOnlyInRootPage() throws {
        let theme = V4Theme(isDark: false)
        let barArea = CGRect(x: 21, y: 844 - 21 - 56, width: 390 - 42, height: 56)
        let root = try V4TestPixels(XCTUnwrap(Self.render(V4TransitionScene(progress: 0, reduceMotion: false), theme: theme, scale: 1)))
        let subpage = try V4TestPixels(XCTUnwrap(Self.render(V4TransitionScene(progress: 1, reduceMotion: false), theme: theme, scale: 1)))
        let bare = try V4TestPixels(XCTUnwrap(Self.render(V4TransitionScene.lowerPage(withBar: false), theme: theme, scale: 1)))
        let rooted = try V4TestPixels(XCTUnwrap(Self.render(V4TransitionScene.lowerPage(withBar: true), theme: theme, scale: 1)))
        XCTAssertGreaterThan(rooted.differingPixels(from: bare, in: barArea), 500, "根页画出底栏")
        XCTAssertEqual(root.differingPixels(from: rooted, in: barArea), 0, "进度 0 即根页原样")
        let upper = try V4TestPixels(XCTUnwrap(Self.render(V4TransitionScene.upperPage, theme: theme, scale: 1)))
        XCTAssertEqual(subpage.differingPixels(from: upper, in: barArea), 0, "子页没有底栏")
        XCTAssertGreaterThan(subpage.differingPixels(from: root, in: barArea), 500)
    }

    // MARK: 中间帧

    func testIntermediateFramesShowParallaxDimmingAndShadow() throws {
        let theme = V4Theme(isDark: false)
        func frame(_ progress: CGFloat, reduceMotion: Bool = false) throws -> V4TestPixels {
            try V4TestPixels(XCTUnwrap(Self.render(V4TransitionScene(progress: progress, reduceMotion: reduceMotion), theme: theme, scale: 1)))
        }
        let lower = try V4TestPixels(XCTUnwrap(Self.render(V4TransitionScene.lowerPage(withBar: true), theme: theme, scale: 1)))
        let upper = try V4TestPixels(XCTUnwrap(Self.render(V4TransitionScene.upperPage, theme: theme, scale: 1)))
        let p0 = try frame(0), p3 = try frame(0.3), p6 = try frame(0.6), p10 = try frame(1)
        let full = CGRect(x: 0, y: 0, width: 390, height: 844)

        XCTAssertEqual(p0.differingPixels(from: lower, in: full), 0, "进度 0：只有下层页")
        XCTAssertEqual(p10.differingPixels(from: upper, in: full), 0, "进度 1：只有上层页")

        // 进度 0.3：上层页左缘在 x = 273；左侧仍是下层页，左移 39pt 且变暗约 6%。
        let leftEdge3 = Int(390 * 0.7)
        XCTAssertLessThan(p3.luminance(x: 150, y: 500), lower.luminance(x: 150 + 39, y: 500) - 0.03, "下层页加遮罩")
        XCTAssertGreaterThan(p3.differingPixels(from: lower, in: CGRect(x: 0, y: 100, width: 260, height: 700)), 1000, "下层页左移")
        // 左缘阴影：紧贴上层页左缘外侧比再往左 20pt 更暗。
        XCTAssertLessThan(p3.luminance(x: leftEdge3 - 2, y: 300), p3.luminance(x: leftEdge3 - 24, y: 300) - 0.02, "上层页左缘细阴影")
        // 上层页内容从左缘开始：它自己的第 0 列出现在 x = 273。
        XCTAssertEqual(p3.luminance(x: leftEdge3 + 30, y: 400), upper.luminance(x: 30, y: 400), accuracy: 0.02)

        // 进度 0.6：遮罩更深（12%），底栏随下层页左移 78pt（底栏左端已移出屏幕）。
        XCTAssertLessThan(p6.luminance(x: 60, y: 500), p3.luminance(x: 60, y: 500) - 0.01, "遮罩随进度加深")
        let barY = 844 - 21 - 28
        XCTAssertGreaterThan(p6.differingPixels(from: lower, in: CGRect(x: 0, y: CGFloat(barY - 20), width: 150, height: 40)), 300, "底栏随下层页移走")

        // 减少动态效果：不位移，只做淡入淡出。
        let fade = try frame(0.5, reduceMotion: true)
        // 两页叠在原位：与任一页单独显示都明显不同。
        XCTAssertGreaterThan(fade.differingPixels(from: lower, in: full), 5000)
        XCTAssertGreaterThan(fade.differingPixels(from: upper, in: full), 5000)
        // 不位移、不加遮罩：下层页头像所在的左侧一列不像 0.3 / 0.6 那样被推出屏幕（左缘仍有内容色块），
        // 上层页返回按钮仍在原位（左上角与进度 1 的帧同样偏离底色）。
        let avatarColumn = CGRect(x: 0, y: 120, width: 16, height: 600)
        XCTAssertGreaterThan(lower.differingPixels(from: p6, in: avatarColumn), 500, "对照：位移时左缘一列变化明显")
        XCTAssertLessThan(fade.differingPixels(from: lower, in: CGRect(x: 0, y: 0, width: 390, height: 40)), 200, "状态栏区域两页底色接近，叠化后无位移痕迹")
    }

    func testRenderTransitionSnapshots() throws {
        let directory: URL
        if let path = ProcessInfo.processInfo.environment["V4_TRANSITION_SNAPSHOT_DIR"], !path.isEmpty {
            directory = URL(fileURLWithPath: path, isDirectory: true)
        } else {
            directory = FileManager.default.temporaryDirectory.appendingPathComponent("v4-ios-transition", isDirectory: true)
        }
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let scenes: [(String, CGFloat, Bool, V4Theme)] = [
            ("push-000-light", 0, false, V4Theme(isDark: false)),
            ("push-030-light", 0.3, false, V4Theme(isDark: false)),
            ("push-060-light", 0.6, false, V4Theme(isDark: false)),
            ("push-100-light", 1, false, V4Theme(isDark: false)),
            ("push-030-dark", 0.3, false, V4Theme(isDark: true)),
            ("push-060-dark", 0.6, false, V4Theme(isDark: true)),
            ("reduce-motion-050-light", 0.5, true, V4Theme(isDark: false)),
        ]
        for (name, progress, reduceMotion, theme) in scenes {
            let image = try XCTUnwrap(Self.render(V4TransitionScene(progress: progress, reduceMotion: reduceMotion), theme: theme, scale: 2))
            XCTAssertEqual(image.width, 780)
            let url = directory.appendingPathComponent("ios-transition-\(name).png")
            let destination = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil))
            CGImageDestinationAddImage(destination, image, nil)
            XCTAssertTrue(CGImageDestinationFinalize(destination))
        }
    }

    static func render<V: View>(_ view: V, theme: V4Theme, scale: CGFloat) -> CGImage? {
        let content = view
            .v4Theme(theme)
            .environment(\.v4IconProvider, V4ComponentSnapshotTests.noAssetFallback)
            .environment(\.v4StaticRendering, true)
            .environment(\.locale, Locale(identifier: "es"))
        let renderer = ImageRenderer(content: content)
        renderer.scale = scale
        renderer.isOpaque = true
        return renderer.cgImage
    }
}

/// 过渡中间帧：按 `V4PageTransition.layout` 摆放下层页（聊天 Tab 根页，底栏由根页自己画）、遮罩、
/// 上层页左缘阴影与上层页（子页），与 iOS 转场动画的摆放方式一致。390×844，顶部 50pt 为状态栏区域。
struct V4TransitionScene: View {
    let progress: CGFloat
    let reduceMotion: Bool

    static let size = CGSize(width: 390, height: 844)

    var body: some View {
        let layout = V4PageTransition.layout(progress: progress, width: Self.size.width, reduceMotion: reduceMotion)
        ZStack(alignment: .topLeading) {
            Self.lowerPage(withBar: true)
                .offset(x: layout.lowerOffset)
            Color.black
                .opacity(layout.dimming)
                .frame(width: Self.size.width, height: Self.size.height)
                .offset(x: layout.lowerOffset)
            LinearGradient(
                colors: [.black.opacity(0), .black.opacity(V4PageTransition.shadowOpacity)],
                startPoint: .leading,
                endPoint: .trailing
            )
            .frame(width: V4PageTransition.shadowWidth, height: Self.size.height)
            .offset(x: layout.upperOffset - V4PageTransition.shadowWidth)
            .opacity(layout.shadow)
            Self.upperPage
                .offset(x: layout.upperOffset)
                .opacity(layout.upperOpacity)
        }
        .frame(width: Self.size.width, height: Self.size.height, alignment: .topLeading)
        .clipped()
    }

    /// 下层页：聊天 Tab 根页。`withBar` 为假时外壳自己画底栏但这里关掉，用来对比“根页画出了底栏”。
    static func lowerPage(withBar: Bool) -> some View {
        V4TransitionLowerPage(withBar: withBar)
    }

    /// 上层页：联系人资料类子页（v4 子页外框）。
    static var upperPage: some View {
        V4TransitionUpperPage()
    }
}

private struct V4TransitionLowerPage: View {
    let withBar: Bool
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            theme.colors.bg.frame(height: 50)
            V4ShellFrame(
                selection: .constant(.chats),
                badgeCounts: [.chats: 3],
                selfAvatar: V4Avatar(name: "Lucía Gómez", colorIndex: 6, size: 24),
                barHidden: !withBar,
                barPlacement: .rootPages,
                plusMenuPresented: .constant(false),
                plusMenuEntries: V4PlusMenuEntry.allCases,
                onPlusMenuEntry: { _ in }
            ) {
                V4TabRootPage {
                    V4TopBar(AppTab.chats.title, leading: {
                        V4BarButton(.text(RedCodeL10n.string("v4_chats_edit"))) {}
                    }, trailing: {
                        V4BarButton(.icon("plus")) {}
                    })
                } content: {
                    Color.clear.overlay(alignment: .top) {
                        VStack(spacing: 0) {
                            ForEach(Array(Self.rows.enumerated()), id: \.offset) { _, row in
                                V4ListRow(
                                    avatar: V4Avatar(name: row.0, colorIndex: row.1),
                                    title: row.0,
                                    subtitle: row.2,
                                    meta: row.3,
                                    badge: row.4
                                )
                            }
                        }
                    }
                }
            }
            .clipped()
        }
        .frame(width: V4TransitionScene.size.width, height: V4TransitionScene.size.height)
        .background(theme.colors.bg)
    }

    static let rows: [(String, Int, String, String, Int?)] = [
        ("Grupo Oficial de 67 Mall", 2, "beto: Gracias por la información", "16:15", 3),
        ("Ana López", 1, "Número de guía: MX7781203", "15:51", nil),
        ("Miguel", 4, "Ya quedó mi registro de hoy también", "15:20", nil),
        ("Equipo de operaciones", 5, "El cartel de hoy ya está actualizado", "14:02", nil),
        ("Carlos Ruiz", 7, "Perfecto, muchas gracias", "Ayer", nil),
        ("Sofía Hernández", 3, "Mensaje de voz", "Ayer", nil),
        ("VIP Clientes Monterrey", 6, "Pedro: ¿Hay envío a Saltillo?", "Lun", nil),
        ("Jorge", 2, "Ok, gracias", "11/12", nil),
        ("Lucía Torres", 1, "Te mando la factura mañana", "10/12", nil),
        ("Soporte Chatly", 5, "Tu solicitud fue atendida", "09/12", nil),
        ("Pedro Sánchez", 4, "Nos vemos el viernes", "08/12", nil),
    ]
}

private struct V4TransitionUpperPage: View {
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            theme.surfaces.grouped.frame(height: 50)
            V4ContactsSubpage(title: "Ana López", onBack: {}, trailing: { EmptyView() }) {
                VStack(spacing: 14) {
                    V4Avatar(name: "Ana López", colorIndex: 1, size: 96)
                        .padding(.top, 20)
                    Text(verbatim: "Ana López")
                        .font(theme.font(.xl, weight: .semibold))
                        .foregroundColor(theme.colors.text)
                    V4Section {
                        V4SettingsRow("Enviar mensaje", leading: .tinted("chats", .blue), trailing: .chevron)
                        V4SettingsRow("Notas", leading: .tinted("pencil", .orange), trailing: .chevron, separator: true)
                        V4SettingsRow("Silenciar", leading: .tinted("bell", .red), trailing: .toggle(.constant(false)), separator: true)
                    }
                    V4Section {
                        V4SettingsRow("Bloquear", leading: .tinted("shield", .gray), trailing: .chevron)
                    }
                }
            }
        }
        .frame(width: V4TransitionScene.size.width, height: V4TransitionScene.size.height)
        .background(theme.surfaces.grouped)
    }
}
