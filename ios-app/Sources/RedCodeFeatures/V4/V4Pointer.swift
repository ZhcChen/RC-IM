import SwiftUI
#if os(iOS)
import UIKit
#endif

// 021 FR-021：iPad 指针（触控板 / 鼠标）。
// - 悬停高亮：系统 `hoverEffect(.highlight)`；iPhone 没有指针，不显示。
// - 右键：弹出与长按相同的菜单。不用 SwiftUI `.contextMenu`（它也接管长按，会把现有自绘长按菜单换成系统菜单），
//   改为页面级窗口识别器 + 目标 onHover 登记（见下方注意事项）。

public extension View {
    /// 指针悬停高亮（只在 iOS / iPadOS 生效）。
    @ViewBuilder
    func v4HoverHighlight() -> some View {
        #if os(iOS)
        hoverEffect(.highlight)
        #else
        self
        #endif
    }
}

// 注意：不要在列表行、气泡这类可点击内容上叠 UIViewRepresentable 来接右键。曾经每个会话行叠一层只接右键的透明 UIView，
// 命中测试对普通触摸返回 nil，iOS 17 上能穿透，但 iOS 15 上它外面的 SwiftUI 宿主视图（PlatformViewHost）会成为命中视图，
// 把触摸吞掉，SwiftUI 的 onTapGesture 收不到，表现为“点会话行完全没反应”（406 诊断日志实证）。
// 右键一律走下面的 `v4SecondaryClickTarget`（onHover 登记）+ `v4SecondaryClickHost`（窗口级识别器）。

// MARK: - 按位置分发的右键（消息时间线）

/// 右键目标登记处：消息记录指针当前悬停在哪一条上，右键时打开那一条的菜单。
///
/// 实测走过的弯路（iPad UI 测试）：
/// - 每条气泡叠透明 UIView：气泡长按失效、界面查询显著变慢；
/// - 每条气泡用 GeometryReader 登记窗口位置：列表反复重新布局，涉及聊天页的用例从几十秒拖到数分钟。
/// 现做法只用 `onHover`（指针进出），不测几何、不叠视图；右键必然发生在指针所在的消息上。
@MainActor
public final class V4SecondaryClickRegistry {
    private var hovered: (id: String, action: () -> Void)?
    /// 为 false 时不响应（长按菜单已打开、所在 Tab 不可见）。由宿主每次刷新时写入值，不存闭包：
    /// 闭包会捕获聊天页，而聊天页的 `@State` 又持有本对象，形成引用环。
    var isEnabled = true

    public init() {}

    func hover(_ id: String, inside: Bool, action: @escaping () -> Void) {
        if inside {
            hovered = (id, action)
        } else if hovered?.id == id {
            hovered = nil
        }
    }

    var hoveredID: String? { hovered?.id }

    /// 宿主离开窗口 / 消失时清空：去掉悬停动作（它们捕获聊天页），打断引用环，也不留过期的悬停目标。
    func reset() {
        hovered = nil
    }

    /// 右键：打开指针所在目标的菜单；没有悬停目标或已禁用时返回 false。
    @discardableResult
    func fire() -> Bool {
        guard isEnabled, let hovered else { return false }
        hovered.action()
        return true
    }
}

public extension View {
    /// 页面级：本视图在窗口上时，落在本视图范围内的右键单击交给 `registry`。
    @ViewBuilder
    func v4SecondaryClickHost(_ registry: V4SecondaryClickRegistry, isActive: Bool) -> some View {
        #if os(iOS)
        background(
            V4SecondaryClickWindowHook(registry: registry, isActive: isActive)
                .allowsHitTesting(false)
                .accessibilityHidden(true)
        )
            .onDisappear { registry.reset() }
        #else
        self
        #endif
    }

    /// 目标级：指针悬停在本视图上时，右键执行 `action`。
    @ViewBuilder
    func v4SecondaryClickTarget(_ registry: V4SecondaryClickRegistry?, id: String, action: @escaping () -> Void) -> some View {
        #if os(iOS)
        if let registry {
            onHover { inside in registry.hover(id, inside: inside, action: action) }
        } else {
            self
        }
        #else
        self
        #endif
    }
}

#if os(iOS)
/// 挂到所在窗口上的右键识别器：视图离开窗口（页面被推走、关闭）时自动摘下。
private struct V4SecondaryClickWindowHook: UIViewRepresentable {
    let registry: V4SecondaryClickRegistry
    let isActive: Bool

    func makeUIView(context: Context) -> HookView {
        let view = HookView()
        view.isUserInteractionEnabled = false
        view.registry = registry
        registry.isEnabled = isActive
        return view
    }

    func updateUIView(_ uiView: HookView, context: Context) {
        uiView.registry = registry
        registry.isEnabled = isActive
    }

    final class HookView: UIView {
        weak var registry: V4SecondaryClickRegistry?
        private lazy var recognizer: UITapGestureRecognizer = {
            let tap = UITapGestureRecognizer(target: self, action: #selector(fire(_:)))
            tap.buttonMaskRequired = .secondary
            tap.cancelsTouchesInView = false
            tap.delaysTouchesBegan = false
            tap.delaysTouchesEnded = false
            return tap
        }()

        override func willMove(toWindow newWindow: UIWindow?) {
            super.willMove(toWindow: newWindow)
            recognizer.view?.removeGestureRecognizer(recognizer)
            newWindow?.addGestureRecognizer(recognizer)
            if newWindow == nil { registry?.reset() }
        }

        @objc private func fire(_ recognizer: UITapGestureRecognizer) {
            // 识别器挂在整个窗口上：只处理落在本页（聊天页）范围内的右键，别处（左栏会话行等）不响应。
            guard bounds.contains(recognizer.location(in: self)) else { return }
            registry?.fire()
        }
    }
}
#endif
