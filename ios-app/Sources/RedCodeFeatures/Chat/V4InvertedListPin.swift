import RedCodeCore
import SwiftUI

/// 滚动与长按期间的点击门禁纯逻辑（macOS 宿主单测可直接覆盖）。
public enum V4ScrollInteractionPolicy {
    /// 滚动结束后的短暂保护窗（避免刚抬手误触发点击预览，同时不影响停稳后的正常点按）。
    public static let postScrollCooldown: CFTimeInterval = 0.08
    /// 长按弹出菜单后的点击保护窗（防止抬手同时触发下层预览/投票）。
    public static let postLongPressCooldown: CFTimeInterval = 0.6
    /// 长按抬手 / 取消后的二次保护窗（防止用户查看菜单超过 1s 后抬手误触底层 Button）。
    public static let postLongPressEndCooldown: CFTimeInterval = 0.25

    public static func shouldSuppressTap(
        isDragging: Bool,
        isDecelerating: Bool,
        now: CFTimeInterval,
        suppressTapUntil: CFTimeInterval,
        lastScrollEndTime: CFTimeInterval,
        cooldown: CFTimeInterval = postScrollCooldown
    ) -> Bool {
        if isDragging || isDecelerating { return true }
        if now < suppressTapUntil { return true }
        if lastScrollEndTime > 0, (now - lastScrollEndTime) < cooldown { return true }
        return false
    }

    /// 根据本轮滚动状态变化决定是否记录 `lastScrollEndTime`：
    /// - 点击检测路径（`allowRecordingScrollEnd == false`）绝不把“当前点击时刻”误记为滚动结束时刻，
    ///   防止慢拖停稳后 `wasScrolling` 滞留为 `true` 导致首次点击必被吞没；
    /// - 真正的滚动停止检测路径（手势结束 / 停止定时器）才会写入冷却窗起点。
    public static func nextScrollState(
        wasScrolling: Bool,
        nowScrolling: Bool,
        now: CFTimeInterval,
        lastScrollEndTime: CFTimeInterval,
        allowRecordingScrollEnd: Bool
    ) -> (wasScrolling: Bool, lastScrollEndTime: CFTimeInterval) {
        if allowRecordingScrollEnd && wasScrolling && !nowScrolling {
            return (false, now)
        }
        return (nowScrolling, lastScrollEndTime)
    }
}

private struct V4MessageTapGuardKey: EnvironmentKey {
    static let defaultValue: @MainActor () -> Bool = { false }
}

extension EnvironmentValues {
    /// 返回 true 时表示消息列表正在滚动、刚结束滚动或刚触发长按菜单，子控件应忽略本次点击。
    var v4MessageTapGuard: @MainActor () -> Bool {
        get { self[V4MessageTapGuardKey.self] }
        set { self[V4MessageTapGuardKey.self] = newValue }
    }
}

#if canImport(UIKit)
import UIKit

/// 倒排消息列表的视口保持与底层滚动手势托管。
///
/// 消息列表上下翻转排版（最新一条在列表起点），停在底部时新消息直接出现在底边；但离开底部看历史时，
/// 新消息插在列表起点会把屏幕上的内容整体推走一行（系统列表不保持阅读位置，模拟器实测每条推一行）。
/// 这里记住屏幕上某一行的位置，行列表变化后把它放回原位：看历史时来新消息、别人撤回上面的消息，画面都不动。
///
/// 同时托管列表级点按（收起输入面板）与行级长按（弹出消息菜单），并显式保障 `UITableView` / `UICollectionView`
/// 的 `delaysContentTouches` 与 `canCancelContentTouches` 为 true，避免 iOS 15/16 上 SwiftUI `simultaneousGesture`
/// 与气泡内 `Button(.plain)` / `.onTapGesture` 抢占滚动。
///
/// 依赖 SwiftUI `List` 的内部结构（单个分区、每行一个条目，首尾各一个哨兵行）。结构对不上时什么都不做，
/// 退化成系统默认行为，不影响列表本身。
@MainActor
final class V4InvertedListPin: NSObject, UIGestureRecognizerDelegate {
    /// 行列表前后各有一个哨兵行（底部 / 顶部），不在 `rowIDs` 里。
    static let leadingExtraRows = 1
    static let extraRows = 2
    /// 偏移不超过这个值算停在底部：新内容直接露出，不做位置保持。
    static let bottomThreshold: CGFloat = 1
    /// 行列表变化后等系统列表套用新内容的最长时间，超过就放弃这次保持。
    static let restoreTimeout: CFTimeInterval = 0.25
    /// 底层 UIKit 长按触发时长（比原 SwiftUI 0.35s 略长，避免滚动前微停顿误弹菜单）。
    static let longPressDuration: TimeInterval = 0.45

    private struct Anchor {
        let id: String
        /// 该行顶边相对视口顶边的位置（列表自己的坐标，未翻转）。
        let y: CGFloat
    }

    var onBackgroundTap: (@MainActor () -> Void)?
    /// 返回 `true` 表示确实弹出了消息菜单（此时才开启长按后的点击压制）；日期胶囊/分隔线返回 `false`。
    var onRowLongPress: (@MainActor (String) -> Bool)?

    private weak var scrollView: UIScrollView?
    private var observations: [NSKeyValueObservation] = []
    /// 与列表当前内容对应的行 ID（不含哨兵行），顺序同列表（从新到旧）。
    private var rowIDs: [String] = []
    private var anchor: Anchor?
    private var wasAtBottom = true
    private var pending: (anchor: Anchor?, stickToBottom: Bool, deadline: CFTimeInterval)?
    private var isAdjusting = false
    private let wheelScroller = V4InvertedListWheelScroller()
    private var backgroundTap: UITapGestureRecognizer?
    private var rowLongPress: UILongPressGestureRecognizer?
    private var wasScrolling = false
    private var lastScrollEndTime: CFTimeInterval = 0
    private var suppressTapUntil: CFTimeInterval = 0
    private var longPressDidTrigger = false
    private var scrollEndWorkItem: DispatchWorkItem?
    private var layoutRestoreScheduled = false
    /// 用户在本页是否已开始手动拖动（用于在后台同步晚到时避免抢走用户正在浏览的视口）。
    private(set) var hasUserScrolled = false

    override init() {
        super.init()
    }

    func attach(_ scrollView: UIScrollView) {
        guard self.scrollView !== scrollView else { return }
        detach()
        self.scrollView = scrollView
        configureTouchCancellation(on: scrollView)
        if #unavailable(iOS 16.0) {
            // iOS 15 SwiftUI 的 scrollDismissesKeyboard(.interactively) 是空操作，这里直接补齐 UIKit 原生交互收键盘；
            // 同时清掉 UITableView 不透明默认背景，避免盖住聊天壁纸。
            scrollView.keyboardDismissMode = .interactive
            scrollView.backgroundColor = .clear
            if let table = scrollView as? UITableView {
                table.backgroundView = nil
            } else if let collection = scrollView as? UICollectionView {
                collection.backgroundView = nil
            }
        }
        wheelScroller.attach(to: scrollView)
        installRecognizers(on: scrollView)
        scrollView.panGestureRecognizer.addTarget(self, action: #selector(handleScrollPan(_:)))
        wasScrolling = scrollView.isDragging || scrollView.isDecelerating
        observations = [
            scrollView.observe(\.contentOffset) { [weak self] _, _ in
                MainActor.assumeIsolated { self?.contentOffsetChanged() }
            },
            scrollView.observe(\.contentSize) { [weak self] _, _ in
                MainActor.assumeIsolated { self?.scheduleLayoutChanged() }
            },
        ]
        layoutChanged()
    }

    func detach() {
        scrollEndWorkItem?.cancel()
        scrollEndWorkItem = nil
        layoutRestoreScheduled = false
        longPressDidTrigger = false
        observations.removeAll()
        if let scrollView {
            scrollView.panGestureRecognizer.removeTarget(self, action: #selector(handleScrollPan(_:)))
        }
        wheelScroller.detach()
        detachRecognizers()
        scrollView = nil
    }

    func shouldSuppressTap() -> Bool {
        guard let scrollView else { return false }
        let now = CACurrentMediaTime()
        let nowScrolling = scrollView.isDragging || scrollView.isDecelerating
        // 点击检测绝不能把当前点击时刻写入 lastScrollEndTime，否则停稳后的首次点击必被吞没。
        let next = V4ScrollInteractionPolicy.nextScrollState(
            wasScrolling: wasScrolling,
            nowScrolling: nowScrolling,
            now: now,
            lastScrollEndTime: lastScrollEndTime,
            allowRecordingScrollEnd: false
        )
        wasScrolling = next.wasScrolling
        lastScrollEndTime = next.lastScrollEndTime
        return V4ScrollInteractionPolicy.shouldSuppressTap(
            isDragging: scrollView.isDragging,
            isDecelerating: scrollView.isDecelerating,
            now: now,
            suppressTapUntil: suppressTapUntil,
            lastScrollEndTime: lastScrollEndTime
        )
    }

    private func configureTouchCancellation(on scrollView: UIScrollView) {
        scrollView.delaysContentTouches = true
        scrollView.canCancelContentTouches = true
        // iOS 15 的 UITableView 内部多一层 UITableViewWrapperView（UIScrollView 子类），一并兜底。
        for subview in scrollView.subviews {
            if let wrapper = subview as? UIScrollView,
               String(describing: type(of: wrapper)).contains("WrapperView") {
                wrapper.delaysContentTouches = true
                wrapper.canCancelContentTouches = true
            }
        }
    }

    private func installRecognizers(on scrollView: UIScrollView) {
        let tap = UITapGestureRecognizer(target: self, action: #selector(handleBackgroundTap))
        tap.cancelsTouchesInView = false
        tap.delaysTouchesBegan = false
        tap.delaysTouchesEnded = false
        tap.delegate = self
        tap.require(toFail: scrollView.panGestureRecognizer)
        scrollView.addGestureRecognizer(tap)
        backgroundTap = tap

        let longPress = UILongPressGestureRecognizer(target: self, action: #selector(handleLongPress(_:)))
        longPress.minimumPressDuration = Self.longPressDuration
        longPress.cancelsTouchesInView = true
        longPress.delegate = self
        scrollView.addGestureRecognizer(longPress)
        rowLongPress = longPress
    }

    private func detachRecognizers() {
        guard let scrollView else { return }
        if let backgroundTap { scrollView.removeGestureRecognizer(backgroundTap) }
        if let rowLongPress { scrollView.removeGestureRecognizer(rowLongPress) }
        backgroundTap = nil
        rowLongPress = nil
    }

    @objc private func handleBackgroundTap() {
        onBackgroundTap?()
    }

    @objc private func handleScrollPan(_ pan: UIPanGestureRecognizer) {
        guard let scrollView else { return }
        switch pan.state {
        case .began, .changed:
            hasUserScrolled = true
            scrollEndWorkItem?.cancel()
            scrollEndWorkItem = nil
            wasScrolling = true
        case .ended, .cancelled, .failed:
            scheduleScrollEndCheck(for: scrollView)
        default:
            break
        }
    }

    private func scheduleScrollEndCheck(for scrollView: UIScrollView) {
        scrollEndWorkItem?.cancel()
        let work = DispatchWorkItem { [weak self, weak scrollView] in
            MainActor.assumeIsolated {
                guard let self, let scrollView, self.scrollView === scrollView else { return }
                let nowScrolling = scrollView.isDragging || scrollView.isDecelerating
                if nowScrolling {
                    self.wasScrolling = true
                    self.scheduleScrollEndCheck(for: scrollView)
                } else {
                    let next = V4ScrollInteractionPolicy.nextScrollState(
                        wasScrolling: self.wasScrolling,
                        nowScrolling: false,
                        now: CACurrentMediaTime(),
                        lastScrollEndTime: self.lastScrollEndTime,
                        allowRecordingScrollEnd: true
                    )
                    self.wasScrolling = next.wasScrolling
                    self.lastScrollEndTime = next.lastScrollEndTime
                    self.scrollEndWorkItem = nil
                }
            }
        }
        scrollEndWorkItem = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.06, execute: work)
    }

    @objc private func handleLongPress(_ recognizer: UILongPressGestureRecognizer) {
        let now = CACurrentMediaTime()
        switch recognizer.state {
        case .began:
            longPressDidTrigger = false
            guard let onRowLongPress,
                  let scrollView,
                  let list = ListAccess(scrollView),
                  list.itemCount == rowIDs.count + Self.extraRows else { return }
            let point = recognizer.location(in: scrollView)
            guard let index = list.index(at: point) else { return }
            let row = index - Self.leadingExtraRows
            guard rowIDs.indices.contains(row) else { return }
            if onRowLongPress(rowIDs[row]) {
                longPressDidTrigger = true
                suppressTapUntil = now + V4ScrollInteractionPolicy.postLongPressCooldown
            }
        case .changed:
            if longPressDidTrigger {
                suppressTapUntil = max(suppressTapUntil, now + V4ScrollInteractionPolicy.postLongPressEndCooldown)
            }
        case .ended, .cancelled, .failed:
            if longPressDidTrigger {
                longPressDidTrigger = false
                suppressTapUntil = max(suppressTapUntil, now + V4ScrollInteractionPolicy.postLongPressEndCooldown)
            }
        default:
            break
        }
    }

    nonisolated func gestureRecognizerShouldBegin(_ gestureRecognizer: UIGestureRecognizer) -> Bool {
        MainActor.assumeIsolated {
            if gestureRecognizer === backgroundTap {
                return onBackgroundTap != nil
            }
            if gestureRecognizer === rowLongPress {
                guard onRowLongPress != nil, let scrollView else { return false }
                return !scrollView.isDragging && !scrollView.isDecelerating && gestureRecognizer.numberOfTouches <= 1
            }
            return true
        }
    }

    nonisolated func gestureRecognizer(
        _ gestureRecognizer: UIGestureRecognizer,
        shouldRecognizeSimultaneouslyWith otherGestureRecognizer: UIGestureRecognizer
    ) -> Bool {
        MainActor.assumeIsolated {
            // 点按只用来收输入面板，与子控件点击共存；已 require(toFail: pan) 确保不会在滚动时触发。
            if gestureRecognizer === backgroundTap {
                return otherGestureRecognizer !== scrollView?.panGestureRecognizer
            }
            // 长按须与单元格内 SwiftUI Button / onTapGesture 识别器并存，否则按在图片/视频/文件等
            // Button 上时其按压识别器会拦截长按（导致无法弹出引用菜单）；不与滚动/平移手势并发，
            // 避免滚动误触长按。触发时 cancelsTouchesInView=true + postLongPressCooldown / EndCooldown 阻止抬手误开预览。
            if gestureRecognizer === rowLongPress {
                return otherGestureRecognizer !== scrollView?.panGestureRecognizer
                    && !(otherGestureRecognizer is UIPanGestureRecognizer)
            }
            return false
        }
    }

    private func contentOffsetChanged() {
        guard let scrollView else { return }
        if scrollView.isDragging || scrollView.isDecelerating {
            if scrollView.isDragging { hasUserScrolled = true }
            scrollEndWorkItem?.cancel()
            scrollEndWorkItem = nil
            wasScrolling = true
        } else if wasScrolling {
            scheduleScrollEndCheck(for: scrollView)
        }
        if pending != nil {
            scheduleLayoutChanged()
        } else {
            layoutChanged()
        }
    }

    private func scheduleLayoutChanged() {
        guard !layoutRestoreScheduled else { return }
        layoutRestoreScheduled = true
        DispatchQueue.main.async { [weak self] in
            MainActor.assumeIsolated {
                guard let self else { return }
                self.layoutRestoreScheduled = false
                self.layoutChanged()
            }
        }
    }

    /// 时间线的行变了（SwiftUI 侧在 `onChange` 里调用）。`ids` 不含哨兵行，顺序同列表。
    func rowsChanged(to ids: [String]) {
        guard ids != rowIDs else { return }
        let previous = anchor
        let stick = wasAtBottom
        rowIDs = ids
        anchor = nil
        guard let scrollView, !scrollView.isTracking, !scrollView.isDragging, !scrollView.isDecelerating else {
            // 手指正按着拖动或仍在惯性滑行：改偏移会被手势盖回去或打断减速，这次不保持。
            pending = nil
            scheduleLayoutChanged()
            return
        }
        pending = (stick ? nil : previous, stick, CACurrentMediaTime() + Self.restoreTimeout)
        scheduleLayoutChanged()
    }

    /// 此刻真正在视口里的行（含只露出一部分的）。列表结构对不上或布局过渡期为空时返回 nil，避免误清空可见集。
    func visibleRowIDs() -> Set<String>? {
        guard let scrollView, !scrollView.bounds.isEmpty,
              let list = ListAccess(scrollView), list.itemCount == rowIDs.count + Self.extraRows else {
            return nil
        }
        let indexes = list.visibleIndexes()
        if indexes.isEmpty && !rowIDs.isEmpty {
            return nil
        }
        let viewport = CGRect(origin: scrollView.contentOffset, size: scrollView.bounds.size)
        var ids: Set<String> = []
        for index in indexes {
            let row = index - Self.leadingExtraRows
            guard rowIDs.indices.contains(row), let frame = list.frame(index), frame.intersects(viewport) else { continue }
            ids.insert(rowIDs[row])
        }
        if ids.isEmpty && !rowIDs.isEmpty {
            return nil
        }
        return ids
    }

    private func layoutChanged() {
        guard !isAdjusting, let scrollView else { return }
        guard let list = ListAccess(scrollView), list.itemCount == rowIDs.count + Self.extraRows else {
            // 系统列表还没套用新内容（或结构不认识）：保留之前记下的位置，等对上再说。
            if let pending, CACurrentMediaTime() > pending.deadline { self.pending = nil }
            return
        }
        if let pending {
            self.pending = nil
            if CACurrentMediaTime() <= pending.deadline {
                restore(pending.anchor, stickToBottom: pending.stickToBottom, in: scrollView, list: list)
            }
        }
        record(in: scrollView, list: list)
    }

    private func restore(_ anchor: Anchor?, stickToBottom: Bool, in scrollView: UIScrollView, list: ListAccess) {
        let top = -scrollView.adjustedContentInset.top
        var target: CGFloat?
        if stickToBottom {
            // 原来停在底部：新内容直接露出。系统在插入时可能自己挪了偏移，挪回起点。
            if scrollView.contentOffset.y > top + Self.bottomThreshold { target = top }
        } else if let anchor, let index = rowIDs.firstIndex(of: anchor.id),
                  let frame = list.frame(index + Self.leadingExtraRows) {
            let delta = (frame.minY - scrollView.contentOffset.y) - anchor.y
            if abs(delta) >= 0.5 { target = max(scrollView.contentOffset.y + delta, top) }
        }
        guard let target else { return }
        isAdjusting = true
        scrollView.setContentOffset(CGPoint(x: scrollView.contentOffset.x, y: target), animated: false)
        isAdjusting = false
    }

    private func record(in scrollView: UIScrollView, list: ListAccess) {
        let offset = scrollView.contentOffset.y
        wasAtBottom = offset <= -scrollView.adjustedContentInset.top + Self.bottomThreshold
        let viewport = CGRect(origin: scrollView.contentOffset, size: scrollView.bounds.size)
        for index in list.visibleIndexes() {
            let row = index - Self.leadingExtraRows
            guard rowIDs.indices.contains(row), let frame = list.frame(index), frame.intersects(viewport) else { continue }
            anchor = Anchor(id: rowIDs[row], y: frame.minY - offset)
            return
        }
        anchor = nil
    }

    /// SwiftUI `List` 背后的系统列表：iOS 16 起是 `UICollectionView`，iOS 15 是 `UITableView`。
    @MainActor
    private struct ListAccess {
        let itemCount: Int
        let visibleIndexes: @MainActor () -> [Int]
        let frame: @MainActor (Int) -> CGRect?
        let indexAt: @MainActor (CGPoint) -> Int?

        func index(at point: CGPoint) -> Int? { indexAt(point) }

        init?(_ scrollView: UIScrollView) {
            if let collection = scrollView as? UICollectionView {
                guard collection.numberOfSections == 1 else { return nil }
                itemCount = collection.numberOfItems(inSection: 0)
                visibleIndexes = { collection.indexPathsForVisibleItems.map(\.item).sorted() }
                frame = { collection.layoutAttributesForItem(at: IndexPath(item: $0, section: 0))?.frame }
                indexAt = { collection.indexPathForItem(at: $0)?.item }
            } else if let table = scrollView as? UITableView {
                guard table.numberOfSections == 1 else { return nil }
                let count = table.numberOfRows(inSection: 0)
                itemCount = count
                visibleIndexes = { (table.indexPathsForVisibleRows ?? []).map(\.row).sorted() }
                frame = { $0 < count ? table.rectForRow(at: IndexPath(row: $0, section: 0)) : nil }
                indexAt = { table.indexPathForRow(at: $0)?.row }
            } else {
                return nil
            }
        }
    }
}

/// 倒排列表上的触控板 / 鼠标滚轮滚动（iPad 接指针设备）。
///
/// 列表上下翻转后，手指拖动的方向是对的（触摸位置跟着视图一起翻转），但滚轮 / 触控板滚动的位移不随视图翻转，
/// 交给系统处理的话方向正好反过来（iPad 模拟器实测）。这里让系统列表不再处理滚轮类事件，改由本类按相反方向滚动，
/// 松手后按系统滚动视图的减速率滑行一段。
@MainActor
final class V4InvertedListWheelScroller: NSObject {
    /// 与 `UIScrollView.DecelerationRate.normal` 一致：每毫秒速度保留的比例。
    static let decelerationPerMillisecond: CGFloat = 0.998
    static let minimumGlideSpeed: CGFloat = 20

    private weak var scrollView: UIScrollView?
    private var recognizer: UIPanGestureRecognizer?
    private var lastTranslation: CGFloat = 0
    private var glide: CADisplayLink?
    private var glideVelocity: CGFloat = 0
    private var glideTimestamp: CFTimeInterval = 0

    func attach(to scrollView: UIScrollView) {
        detach()
        self.scrollView = scrollView
        scrollView.panGestureRecognizer.allowedScrollTypesMask = []
        let pan = UIPanGestureRecognizer(target: self, action: #selector(handle(_:)))
        pan.allowedScrollTypesMask = .all
        // 只接滚轮 / 触控板滚动；手指拖动仍由系统列表自己的手势处理。
        pan.allowedTouchTypes = []
        pan.cancelsTouchesInView = false
        scrollView.addGestureRecognizer(pan)
        recognizer = pan
    }

    func detach() {
        if let recognizer, let previous = scrollView {
            previous.removeGestureRecognizer(recognizer)
        }
        recognizer = nil
        stopGlide()
        scrollView = nil
    }

    @objc private func handle(_ pan: UIPanGestureRecognizer) {
        guard let scrollView else { return }
        let translation = pan.translation(in: scrollView).y
        switch pan.state {
        case .began:
            stopGlide()
            lastTranslation = translation
        case .changed:
            // 系统处理时偏移随位移减小；倒排列表反过来。
            move(scrollView, by: translation - lastTranslation)
            lastTranslation = translation
        case .ended:
            let velocity = pan.velocity(in: scrollView).y
            if abs(velocity) >= Self.minimumGlideSpeed { startGlide(velocity: velocity) }
        default:
            break
        }
    }

    /// 返回是否还能继续往这个方向滚（到头则停）。
    @discardableResult
    private func move(_ scrollView: UIScrollView, by delta: CGFloat) -> Bool {
        let top = -scrollView.adjustedContentInset.top
        let bottom = max(top, scrollView.contentSize.height - scrollView.bounds.height + scrollView.adjustedContentInset.bottom)
        let target = min(max(scrollView.contentOffset.y + delta, top), bottom)
        guard abs(target - scrollView.contentOffset.y) > 0.01 else { return false }
        scrollView.setContentOffset(CGPoint(x: scrollView.contentOffset.x, y: target), animated: false)
        return true
    }

    @MainActor
    private final class DisplayLinkProxy: NSObject {
        weak var owner: V4InvertedListWheelScroller?
        init(owner: V4InvertedListWheelScroller) { self.owner = owner }
        @objc func tick(_ link: CADisplayLink) {
            guard let owner else {
                link.invalidate()
                return
            }
            owner.step(link)
        }
    }

    private func startGlide(velocity: CGFloat) {
        stopGlide()
        glideVelocity = velocity
        glideTimestamp = CACurrentMediaTime()
        let link = CADisplayLink(target: DisplayLinkProxy(owner: self), selector: #selector(DisplayLinkProxy.tick(_:)))
        link.add(to: .main, forMode: .common)
        glide = link
    }

    private func step(_ link: CADisplayLink) {
        guard let scrollView, !scrollView.isTracking else {
            stopGlide()
            return
        }
        let now = CACurrentMediaTime()
        let elapsed = CGFloat(min(now - glideTimestamp, 0.1))
        glideTimestamp = now
        glideVelocity *= pow(Self.decelerationPerMillisecond, elapsed * 1000)
        let moved = move(scrollView, by: glideVelocity * elapsed)
        if !moved || abs(glideVelocity) < Self.minimumGlideSpeed { stopGlide() }
    }

    private func stopGlide() {
        glide?.invalidate()
        glide = nil
    }
}

/// 放在 `List` 的背景里，找到它背后的系统滚动视图（与本视图在窗口里同框的那个列表）。
struct V4ListScrollViewFinder: UIViewRepresentable {
    let onFound: @MainActor (UIScrollView) -> Void
    var onUpdate: (@MainActor () -> Void)? = nil
    var onDismantle: (@MainActor () -> Void)? = nil

    func makeUIView(context: Context) -> FinderView {
        let view = FinderView()
        view.onFound = onFound
        view.onDismantle = onDismantle
        view.isUserInteractionEnabled = false
        return view
    }

    func updateUIView(_ view: FinderView, context: Context) {
        view.onFound = onFound
        view.onDismantle = onDismantle
        onUpdate?()
        view.retryIfNeeded()
    }

    static func dismantleUIView(_ uiView: FinderView, coordinator: ()) {
        uiView.cancelSearch()
        uiView.onDismantle?()
    }

    final class FinderView: UIView {
        var onFound: (@MainActor (UIScrollView) -> Void)?
        var onDismantle: (@MainActor () -> Void)?
        private var isSearching = false
        private weak var attachedScrollView: UIScrollView?
        private var lastSearchStart: CFTimeInterval = 0
        private var didWarnMissing = false

        override func didMoveToWindow() {
            super.didMoveToWindow()
            if window == nil {
                cancelSearch()
                return
            }
            retryIfNeeded()
        }

        override func layoutSubviews() {
            super.layoutSubviews()
            retryIfNeeded()
        }

        func cancelSearch() {
            isSearching = false
        }

        func retryIfNeeded() {
            guard window != nil, !isSearching else { return }
            if let attachedScrollView, attachedScrollView.window === window { return }
            let now = CACurrentMediaTime()
            if lastSearchStart > 0, (now - lastSearchStart) < 0.5 { return }
            lastSearchStart = now
            isSearching = true
            search(retries: 60)
        }

        private func search(retries: Int) {
            guard window != nil, isSearching else {
                isSearching = false
                return
            }
            // 只认与本视图同框的列表，避免找到导航栈里上一页的列表。
            let mine = convert(bounds, to: nil)
            let rootLimit = nearestViewController()?.view
            var node = superview
            var depth = 0
            while let current = node, depth < 10 {
                if let hit = Self.find(in: current, matching: mine) {
                    isSearching = false
                    attachedScrollView = hit
                    onFound?(hit)
                    return
                }
                if current === rootLimit { break }
                node = current.superview
                depth += 1
            }
            if let rootLimit, let hit = Self.find(in: rootLimit, matching: mine) {
                isSearching = false
                attachedScrollView = hit
                onFound?(hit)
                return
            }
            guard retries > 0 else {
                isSearching = false
                if !didWarnMissing {
                    didWarnMissing = true
                    AppLog.warn("chat-list", "V4ListScrollViewFinder failed to attach scrollView bounds=\(mine)")
                }
                return
            }
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.016) { [weak self] in
                self?.search(retries: retries - 1)
            }
        }

        private func nearestViewController() -> UIViewController? {
            var responder: UIResponder? = self
            while let current = responder {
                if let vc = current as? UIViewController { return vc }
                responder = current.next
            }
            return nil
        }

        private static func find(in view: UIView, matching frame: CGRect) -> UIScrollView? {
            if view is UICollectionView || view is UITableView {
                let own = view.convert(view.bounds, to: nil)
                let matches = abs(own.width - frame.width) < 4 && abs(own.height - frame.height) < 4
                    && abs(own.minY - frame.minY) < 4
                return matches ? view as? UIScrollView : nil
            }
            for sub in view.subviews {
                if let hit = find(in: sub, matching: frame) { return hit }
            }
            return nil
        }
    }
}

extension View {
    /// 把 `List` 背后的系统滚动视图交给 `pin`（位置保持、真实可见行、底层点按与长按手势）。
    func v4PinsInvertedList(
        _ pin: V4InvertedListPin,
        onBackgroundTap: (@MainActor () -> Void)? = nil,
        onRowLongPress: (@MainActor (String) -> Bool)? = nil
    ) -> some View {
        background(
            V4ListScrollViewFinder(
                onFound: {
                    pin.onBackgroundTap = onBackgroundTap
                    pin.onRowLongPress = onRowLongPress
                    pin.attach($0)
                },
                onUpdate: {
                    pin.onBackgroundTap = onBackgroundTap
                    pin.onRowLongPress = onRowLongPress
                },
                onDismantle: {
                    pin.detach()
                }
            )
        )
    }
}
#else
@MainActor
final class V4InvertedListPin {
    var onBackgroundTap: (@MainActor () -> Void)?
    var onRowLongPress: (@MainActor (String) -> Bool)?
    var hasUserScrolled: Bool { false }
    init() {}
    func attach(_ scrollView: AnyObject) {}
    func detach() {}
    func rowsChanged(to ids: [String]) {}
    func visibleRowIDs() -> Set<String>? { nil }
    func shouldSuppressTap() -> Bool { false }
}

extension View {
    func v4PinsInvertedList(
        _ pin: V4InvertedListPin,
        onBackgroundTap: (@MainActor () -> Void)? = nil,
        onRowLongPress: (@MainActor (String) -> Bool)? = nil
    ) -> some View { self }
}
#endif

extension View {
    /// 上下翻转。消息列表倒排用：列表整体翻一次、每一行再翻回来，行内容方向不变，而列表的起点落在屏幕底部。
    func v4FlippedVertically() -> some View {
        scaleEffect(x: 1, y: -1, anchor: .center)
    }
}
