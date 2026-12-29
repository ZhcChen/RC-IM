import SwiftUI
#if canImport(UIKit)
import UIKit
#endif

/// iOS 15 兼容容器：iOS 16+ 使用 NavigationStack，低版本回退 NavigationView。
public struct AppNavigationContainer<Content: View>: View {
    @ViewBuilder let content: Content

    public init(@ViewBuilder content: () -> Content) {
        self.content = content()
    }

    public var body: some View {
        if #available(iOS 16.0, *) {
            NavigationStack {
                content
            }
        } else {
            // iOS 15 的 NavigationView 在窄屏/无刘海机型上默认可能走分栏样式，固定为 stack。
            #if canImport(UIKit)
            NavigationView {
                content
            }
            .navigationViewStyle(.stack)
            #else
            NavigationView {
                content
            }
            #endif
        }
    }
}

extension View {
    /// iOS 15 可用的昵称自动填充类型（macOS 13 无此类型，跳过）。
    @ViewBuilder
    func redcodeTextContentTypeNickname() -> some View {
        #if os(iOS)
        textContentType(.nickname)
        #else
        self
        #endif
    }

    /// iOS 15 可用的新密码自动填充类型（macOS 13 无此类型，跳过）。
    @ViewBuilder
    func redcodeTextContentTypeNewPassword() -> some View {
        #if os(iOS)
        textContentType(.newPassword)
        #else
        self
        #endif
    }

    /// iOS 16+ navigationDestination(isPresented:) 的 iOS 15 回退实现。
    @ViewBuilder
    func redcodeNavigationDestination<Destination: View>(
        isPresented: Binding<Bool>,
        @ViewBuilder destination: @escaping () -> Destination
    ) -> some View {
        #if os(iOS)
        if #available(iOS 16.0, *) {
            navigationDestination(isPresented: isPresented, destination: destination)
        } else {
            background(
                NavigationLink(isActive: isPresented, destination: destination) {
                    EmptyView()
                }
                .hidden()
            )
        }
        #else
        background(
            NavigationLink(isActive: isPresented, destination: destination) {
                EmptyView()
            }
            .hidden()
        )
        #endif
    }

    /// iOS 16+ navigationDestination(item:) 的兼容实现：
    /// - iOS 17+ 走原生 `navigationDestination(item:)`；
    /// - iOS 16 走 `navigationDestination(isPresented:)` 并缓存最近一次非空 `item`，避免在 `NavigationStack` 内混用
    ///   废弃的 `NavigationLink(isActive:)` 以及出栈动画期间内容闪空；
    /// - iOS 15 走 `NavigationLink(isActive:)` 并同样缓存快照，避免 pop 动画闪空。
    @ViewBuilder
    func redcodeNavigationDestination<Item: Identifiable & Hashable, Destination: View>(
        item: Binding<Item?>,
        @ViewBuilder destination: @escaping (Item) -> Destination
    ) -> some View {
        #if os(iOS)
        if #available(iOS 17.0, *) {
            navigationDestination(item: item, destination: destination)
        } else {
            modifier(RedCodeNavigationDestinationItemModifier(item: item, destination: destination))
        }
        #else
        modifier(RedCodeNavigationDestinationItemModifier(item: item, destination: destination))
        #endif
    }

    /// iOS 16+ scrollContentBackground(.hidden) 的 iOS 15 回退实现。
    /// iOS 15 不走全局 `UITableView.appearance()`，而是在当前列表视图层级内局部清透明背景，避免污染系统列表。
    @ViewBuilder
    func redcodeScrollContentBackgroundHidden() -> some View {
        if #available(iOS 16.0, *) {
            scrollContentBackground(.hidden)
        } else {
            #if canImport(UIKit) && os(iOS)
            background(RedCodeScrollBackgroundClearer().frame(width: 0, height: 0).accessibilityHidden(true))
            #else
            self
            #endif
        }
    }

}

private struct RedCodeNavigationDestinationItemModifier<Item: Identifiable & Hashable, Destination: View>: ViewModifier {
    let item: Binding<Item?>
    let destination: (Item) -> Destination

    @State private var snapshot: Item?
    @State private var clearWorkItem: DispatchWorkItem?

    private var isActive: Binding<Bool> {
        Binding(
            get: { item.wrappedValue != nil },
            set: { isPresented in
                if !isPresented {
                    item.wrappedValue = nil
                }
            }
        )
    }

    func body(content: Content) -> some View {
        applyNavigation(to: content)
            .onAppear {
                if let value = item.wrappedValue {
                    clearWorkItem?.cancel()
                    clearWorkItem = nil
                    snapshot = value
                }
            }
            .onChange(of: item.wrappedValue) { newValue in
                clearWorkItem?.cancel()
                clearWorkItem = nil
                if let newValue {
                    snapshot = newValue
                } else {
                    // 出栈动画期间保留旧值，动画结束后再释放避免闪空与长驻内存。
                    let work = DispatchWorkItem {
                        if item.wrappedValue == nil {
                            snapshot = nil
                        }
                    }
                    clearWorkItem = work
                    DispatchQueue.main.asyncAfter(deadline: .now() + 0.45, execute: work)
                }
            }
            .onDisappear {
                clearWorkItem?.cancel()
                clearWorkItem = nil
            }
    }

    @ViewBuilder
    private func applyNavigation(to content: Content) -> some View {
        #if os(iOS)
        if #available(iOS 16.0, *) {
            content.navigationDestination(isPresented: isActive) {
                if let current = item.wrappedValue ?? snapshot {
                    destination(current)
                }
            }
        } else {
            content.background(
                NavigationLink(
                    isActive: isActive,
                    destination: {
                        if let current = item.wrappedValue ?? snapshot {
                            destination(current)
                        }
                    }
                ) {
                    EmptyView()
                }
                .hidden()
            )
        }
        #else
        content.background(
            NavigationLink(
                isActive: isActive,
                destination: {
                    if let current = item.wrappedValue ?? snapshot {
                        destination(current)
                    }
                }
            ) {
                EmptyView()
            }
            .hidden()
        )
        #endif
    }
}


/// 子页声明“需要隐藏底部 Tab 栏”（如聊天详情：输入区占满底部，不能被导航栏盖住，Android 同样隐藏）。
/// v4 真实应用里底栏画在 Tab 根页内（`V4ShellBarPlacement.rootPages`），子页天然没有底栏，外壳不再读这个值；
/// 声明保留给外壳自己画底栏的 `.shell` 用法（离屏快照、预览）。
public struct RedCodeHidesBottomNavigationKey: PreferenceKey {
    public static let defaultValue = false
    public static func reduce(value: inout Bool, nextValue: () -> Bool) {
        value = value || nextValue()
    }
}

public extension View {
    func redCodeHidesBottomNavigation() -> some View {
        preference(key: RedCodeHidesBottomNavigationKey.self, value: true)
    }
}

// MARK: - 顶部 safe area 与列表背景兜底

#if canImport(UIKit)
/// iOS 15 局部清除当前 `List`（`UITableView` / `UICollectionView`）不透明系统底色，不影响其他系统列表。
private struct RedCodeScrollBackgroundClearer: UIViewRepresentable {
    func makeUIView(context: Context) -> ClearerView {
        let view = ClearerView()
        view.isUserInteractionEnabled = false
        view.backgroundColor = .clear
        return view
    }

    func updateUIView(_ uiView: ClearerView, context: Context) {
        uiView.clearIfNeeded()
    }

    final class ClearerView: UIView {
        private var attempts = 0

        override func didMoveToWindow() {
            super.didMoveToWindow()
            attempts = 0
            clearIfNeeded()
        }

        override func layoutSubviews() {
            super.layoutSubviews()
            clearIfNeeded()
        }

        func clearIfNeeded() {
            guard window != nil, attempts < 10 else { return }
            attempts += 1
            let mine = convert(bounds, to: nil)
            var node = superview
            var depth = 0
            while let current = node, depth < 8 {
                if let list = Self.findList(in: current, matching: mine) {
                    list.backgroundColor = .clear
                    if let table = list as? UITableView {
                        table.backgroundView = nil
                    } else if let collection = list as? UICollectionView {
                        collection.backgroundView = nil
                    }
                    return
                }
                node = current.superview
                depth += 1
            }
            DispatchQueue.main.async { [weak self] in
                self?.clearIfNeeded()
            }
        }

        private static func findList(in view: UIView, matching frame: CGRect) -> UIScrollView? {
            if view is UITableView || view is UICollectionView {
                let own = view.convert(view.bounds, to: nil)
                if abs(own.width - frame.width) < 4 || frame.width < 2 {
                    return view as? UIScrollView
                }
            }
            for sub in view.subviews {
                if let hit = findList(in: sub, matching: frame) { return hit }
            }
            return nil
        }
    }
}

/// 隐藏系统导航栏的页面自绘顶栏时，在 iOS 15 `NavigationView` 上保证内容不被状态栏压住。
/// 通过自身 `UIView` 换算到**所在 window** 坐标系测量顶部位置（避免在 `.sheet` 模态表单里把主窗口状态栏高度误算为缺失顶部间距）；
/// 延后一轮主循环检查，避免推入首帧尚未收到 safe area 时短暂下跳。
private struct RedCodeTopSafeAreaFallback: ViewModifier {
    @State private var deficit: CGFloat = 0

    func body(content: Content) -> some View {
        content
            .safeAreaInset(edge: .top, spacing: 0) {
                Color.clear.frame(height: deficit)
            }
            // 放在 safeAreaInset 外侧：测量到的是原始 safe area，不受兜底量自身影响，避免反馈抖动。
            .background(
                RedCodeTopSafeAreaProbe { missing in
                    if abs(missing - deficit) > 0.5 {
                        deficit = missing
                    }
                }
                .frame(width: 0, height: 0)
                .accessibilityHidden(true)
            )
    }
}

private struct RedCodeTopSafeAreaProbe: UIViewRepresentable {
    let onMeasure: @MainActor (CGFloat) -> Void

    func makeUIView(context: Context) -> ProbeView {
        let view = ProbeView()
        view.isUserInteractionEnabled = false
        view.backgroundColor = .clear
        view.onMeasure = onMeasure
        return view
    }

    func updateUIView(_ uiView: ProbeView, context: Context) {
        uiView.onMeasure = onMeasure
        uiView.scheduleMeasure()
    }

    final class ProbeView: UIView {
        var onMeasure: (@MainActor (CGFloat) -> Void)?
        private var scheduled = false

        override func didMoveToWindow() {
            super.didMoveToWindow()
            scheduleMeasure()
        }

        override func safeAreaInsetsDidChange() {
            super.safeAreaInsetsDidChange()
            scheduleMeasure()
        }

        override func layoutSubviews() {
            super.layoutSubviews()
            scheduleMeasure()
        }

        func scheduleMeasure() {
            guard window != nil, !scheduled else { return }
            scheduled = true
            DispatchQueue.main.async { [weak self] in
                guard let self else { return }
                self.scheduled = false
                self.measure()
            }
        }

        @MainActor private func measure() {
            guard let window else { return }
            // 若处于模态 sheet 等非全屏容器，其在 window 坐标系下的 minY 已大于状态栏高度，自然算出 0；
            // 再对 presentingViewController 的非全屏样式做一次显式跳过，避免 iOS 15 过渡中误报。
            if let vc = nearestViewController(), let presenter = vc.presentingViewController,
               presenter.presentedViewController?.modalPresentationStyle != .fullScreen,
               presenter.presentedViewController?.modalPresentationStyle != .overFullScreen {
                onMeasure?(0)
                return
            }
            let minYInWindow = max(0, convert(bounds, to: window).minY)
            let statusBar = window.windowScene?.statusBarManager?.statusBarFrame.height ?? 0
            let windowTop = max(statusBar, window.safeAreaInsets.top)
            let expected = max(0, windowTop - minYInWindow)
            let missing = max(0, expected - safeAreaInsets.top)
            onMeasure?(missing)
        }

        private func nearestViewController() -> UIViewController? {
            var responder: UIResponder? = self
            while let current = responder {
                if let vc = current as? UIViewController { return vc }
                responder = current.next
            }
            return nil
        }
    }
}
#endif

extension View {
    /// 隐藏系统导航栏（页面自绘顶栏），并在 iOS 15 上兜底保证顶部 safe area。macOS 宿主测试无此 API。
    @ViewBuilder
    func redcodeHidesNavigationBar() -> some View {
        #if canImport(UIKit)
        if #available(iOS 16.0, *) {
            navigationBarHidden(true)
        } else {
            navigationBarTitle("")
                .navigationBarTitleDisplayMode(.inline)
                .navigationBarHidden(true)
                .modifier(RedCodeTopSafeAreaFallback())
        }
        #else
        self
        #endif
    }
}
